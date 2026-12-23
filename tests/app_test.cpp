#include <doctest/doctest.h>

#include <meridian/app/run_options.h>
#include <meridian/control/renderer_settings.h>
#include <meridian/debug/debug_view.h>

#include "app/shader_watcher.h"

#include <filesystem>
#include <fstream>

using namespace meridian;
using namespace meridian::app;

namespace {

struct StubOptions : GameOptions {
  std::string mood;
  bool world = false;
};

// A game with a view option (--mood), a load option (--world) and a flag
// that stands for a run option (--dark).
class StubGame : public Game {
public:
  std::unique_ptr<GameOptions> makeOptions() const override {
    return std::make_unique<StubOptions>();
  }
  bool parseOption(Arguments &args, const control::Registry &, GameOptions &options,
                   RunOptions &run) const override {
    auto &stub = static_cast<StubOptions &>(options);
    if (args.flag() == "--mood") {
      stub.mood = args.text();
    } else if (args.flag() == "--world") {
      stub.world = args.onOff();
    } else if (args.flag() == "--dark") {
      run.voxelSelfShadow = 2.0f;
    } else {
      return false;
    }
    return true;
  }
  std::span<const ViewOption> viewOptions() const override {
    static constexpr ViewOption kOptions[] = {{"--mood", 1}};
    return kOptions;
  }
  bool hasPanel(std::string_view name) const override { return name == "mood"; }
  Camera load(App &, const GameOptions &) override { return {}; }
  void startView(App &, const GameOptions &) override {}
  void update(App &) override {}
  const Lighting &lighting() const override { return lighting_; }

private:
  Lighting lighting_;
};

struct Fixture {
  control::Registry registry;
  StubGame game;
  Fixture() { control::registerRendererSettings(registry); }

  ParsedOptions parse(std::vector<std::string> words, bool hasEditor = false) const {
    return parseOptions(words, registry, game, hasEditor);
  }
  static const StubOptions &stub(const ParsedOptions &options) {
    return static_cast<const StubOptions &>(*options.game);
  }
};

} // namespace

TEST_CASE_FIXTURE(Fixture, "engine and game flags parse from one command line") {
  const ParsedOptions options =
      parse({"--camera", "1", "2", "3", "0.5", "-0.25", "--mood", "calm", "--voxel-fine", "500",
             "--world", "on", "--cascade-ladder", "on", "--overlay", "mood"});
  REQUIRE(options.run.camera);
  CHECK(options.run.camera->position.y == 2.0f);
  CHECK(options.run.camera->pitch == -0.25f);
  CHECK(options.run.voxelFine == 500.0f);
  CHECK(options.run.cascadeLadder);
  CHECK(options.run.overlayGame == "mood");
  CHECK(stub(options).mood == "calm");
  CHECK(stub(options).world);
}

TEST_CASE_FIXTURE(Fixture, "later flags win over a game flag that sets a run option") {
  CHECK(parse({"--dark", "--voxel-self-shadow", "0"}).run.voxelSelfShadow == 0.0f);
  CHECK(parse({"--voxel-self-shadow", "0", "--dark"}).run.voxelSelfShadow == 2.0f);
}

TEST_CASE_FIXTURE(Fixture, "old flags become settings") {
  const ParsedOptions options = parse({"--visibility", "on", "--set", "shadows.cascade-blend=0.3"});
  REQUIRE(options.run.settings.size() == 2);
  CHECK(options.run.settings[0].key == "geometry.visibility-buffer");
  CHECK(options.run.settings[0].origin == "--visibility");
  CHECK(options.run.settings[1].text == "0.3");
}

TEST_CASE_FIXTURE(Fixture, "bad command lines are refused") {
  CHECK_THROWS_AS(parse({"--nonsense"}), std::runtime_error);
  CHECK_THROWS_WITH(parse({"--frames"}), "missing value for --frames");
  CHECK_THROWS_WITH(parse({"--lod-error", "big"}), "--lod-error needs a number (got big)");
  CHECK_THROWS_WITH(parse({"--gi", "some"}), "--gi takes off, probes or hybrid (got some)");
  CHECK_THROWS_AS(parse({"--overlay", "other"}), std::runtime_error);
  CHECK_THROWS_AS(parse({"--voxel-self-shadow", "5"}), std::runtime_error);
  CHECK_THROWS_AS(parse({"--capture-sequence", "4"}), std::runtime_error);
  CHECK_THROWS_AS(parse({"--benchmark", "5", "a.csv", "--capture", "a.png"}), std::runtime_error);
  CHECK_THROWS_WITH(parse({"--film", "0", "5", "a.film"}), "--film needs --benchmark");
}

TEST_CASE_FIXTURE(Fixture, "only the editor takes the editor's flags") {
  CHECK_THROWS_AS(parse({"--editor"}), std::runtime_error);
  const ParsedOptions options =
      parse({"--editor", "--editor-command", "help", "--editor-command", "select"}, true);
  CHECK(options.run.showEditor);
  CHECK(options.run.editorCommands == std::vector<std::string>{"help", "select"});
}

TEST_CASE_FIXTURE(Fixture, "captures settle for 120 frames unless told otherwise") {
  CHECK(parse({"--capture", "a.png"}).run.frames == 120);
  CHECK(parse({"--capture", "a.png", "--frames", "7"}).run.frames == 7);
  CHECK(parse({}).run.frames == 0);
}

TEST_CASE_FIXTURE(Fixture, "capture views inherit the launch and refuse load options") {
  const auto path = std::filesystem::temp_directory_path() / "meridian-app-test-views.txt";
  const std::vector<std::string> words{"--world", "on",         "--mood", "calm", "--capture-views",
                                       path,      "out",        "--frames", "9"};
  const ParsedOptions launch = parse(words);
  std::ofstream(path) << "# a comment\nfirst --mood wild\n\nflock ./game --camera\n"
                         "second --frames 3 --camera 1 2 3 0 0\n";
  const auto views = loadCaptureViews(launch.run, words, registry, game, false);
  REQUIRE(views.size() == 2);
  CHECK(stub(views[0].options).mood == "wild");
  CHECK(stub(views[0].options).world);
  CHECK(views[0].options.run.frames == 9);
  CHECK(stub(views[1].options).mood == "calm");
  CHECK(views[1].options.run.frames == 3);

  std::ofstream(path) << "first --world off\n";
  CHECK_THROWS_AS(loadCaptureViews(launch.run, words, registry, game, false), std::runtime_error);
  std::ofstream(path) << "same\nsame\n";
  CHECK_THROWS_AS(loadCaptureViews(launch.run, words, registry, game, false), std::runtime_error);
  std::filesystem::remove(path);
}

TEST_CASE_FIXTURE(Fixture, "a restart keeps the launch, the edits and the camera") {
  RendererSettings values;
  registry.bind(values);
  control::Stack stack(registry);
  stack.putText(control::Layer::Live, "shadows.cascade-blend", "0.5", "test");
  stack.stage("forest.patches", true);
  Camera camera;
  camera.position = {1.0f, 2.5f, -3.0f};
  camera.yaw = 0.25f;
  const std::vector<std::string> words{"--editor",  "--editor-command",         "help", "--mood",
                                       "calm",      "--set-at", "4",
                                       "shadows.cascade-blend=0.2"};
  const std::vector<std::string> args = restartArguments(words, stack, camera);
  CHECK(args == std::vector<std::string>{"--editor", "--mood", "calm", "--set",
                                         "shadows.cascade-blend=0.5", "--set", "forest.patches=on",
                                         "--camera", "1.000", "2.500", "-3.000", "0.2500",
                                         "0.0000"});
  // What it writes parses again.
  CHECK(parse(args, true).run.camera->position.z == -3.0f);
}

TEST_CASE("compilerErrors keeps each compiler message once, without the build tool's lines") {
  const std::string file = std::string(MERIDIAN_SHADER_DIR) + "/lighting/lighting.glsl";
  const std::string output = "[ 12%] Building shaders/mesh.frag.spv\n" + file +
                             ":40: error: 'x' : undeclared identifier\n" + file +
                             ":40: error: '' : compilation terminated\n2 errors generated.\n" +
                             "gmake: *** [shaders] Error 1\n" + file +
                             ":40: error: 'x' : undeclared identifier\n";
  CHECK(compilerErrors(output) ==
        std::vector<std::string>{"lighting/lighting.glsl:40: error: 'x' : undeclared identifier",
                                 "lighting/lighting.glsl:40: error: '' : compilation terminated"});
  CHECK(compilerErrors("[100%] Built target shaders\n").empty());
}

TEST_CASE("every debug view has a name that parses back to it") {
  for (uint32_t v = 0; v < uint32_t(DebugView::Count); ++v) {
    CHECK(parseDebugView(debugViewName(DebugView(v))) == DebugView(v));
  }
  CHECK(!parseDebugView("no-such-view"));
}
