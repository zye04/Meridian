#include <meridian/control/commands.h>
#include <meridian/control/json_io.h>
#include <meridian/control/renderer_settings.h>
#include <meridian/control/settings.h>

#include <doctest/doctest.h>
#include <glaze/glaze.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <unistd.h>

using namespace meridian::control;
using meridian::Vec3;

namespace {

enum class Mode { A, B, C };
constexpr EnumName kModes[] = {{"a", 0}, {"b", 1}, {"c", 2}};

struct Inner {
  float f = 0.5f;
};

struct TestSettings {
  bool b = false;
  int i = 3;
  float f = 1.0f;
  Mode m = Mode::B;
  std::string s = "x";
  Vec3 v{1.0f, 2.0f, 3.0f};
  Inner inner;
};

void registerTest(Registry &r) {
  add(r, {.key = "t.bool", .doc = "a bool"}, &TestSettings::b);
  add(r, {.key = "t.int", .doc = "an int", .range = Range{0.0f, 10.0f}}, &TestSettings::i);
  add(r, {.key = "t.float", .doc = "a float", .range = Range{0.5f, 2.0f}, .legacyFlag = "--float"},
      &TestSettings::f);
  add(r, {.key = "t.mode", .doc = "an enum", .names = kModes}, &TestSettings::m);
  add(r, {.key = "t.text", .doc = "a string"}, &TestSettings::s);
  add(r, {.key = "t.vec", .doc = "a vec3"}, &TestSettings::v);
  add(r,
      {.key = "t.inner",
       .doc = "a nested float",
       .phase = Phase::Load,
       .why = "test",
       .legacyEffect = "inner"},
      &TestSettings::inner, &Inner::f);
}

// Every member of an aggregate with its name and address, by glaze's
// reflection.
template <class T> std::vector<std::pair<std::string, const void *>> members(T &t) {
  std::vector<std::pair<std::string, const void *>> out;
  auto tie = glz::to_tie(t);
  constexpr auto keys = glz::reflect<T>::keys;
  [&]<size_t... I>(std::index_sequence<I...>) {
    (out.emplace_back(std::string(keys[I]), static_cast<const void *>(&glz::get<I>(tie))), ...);
  }(std::make_index_sequence<glz::reflect<T>::size>{});
  return out;
}

} // namespace

TEST_CASE("settings: every type parses, formats and parses back") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  const std::pair<const char *, const char *> cases[] = {
      {"t.bool", "on"},   {"t.int", "7"},    {"t.float", "1.25"},
      {"t.mode", "c"},    {"t.text", "hello"}, {"t.vec", "0.5,-1,2.25"},
      {"t.inner", "0.75"}};
  for (const auto &[key, text] : cases) {
    const Setting *s = r.find(key);
    REQUIRE(s);
    const Value v = r.parse(*s, text);
    CHECK(r.format(*s, v) == text);
    CHECK(r.parse(*s, r.format(*s, v)) == v);
    r.set(*s, v);
    CHECK(r.get(*s) == v);
  }
  CHECK(t.b);
  CHECK(t.i == 7);
  CHECK(t.f == 1.25f);
  CHECK(t.m == Mode::C);
  CHECK(t.s == "hello");
  CHECK(t.v == Vec3{0.5f, -1.0f, 2.25f});
  CHECK(t.inner.f == 0.75f);
  // Bools take every spelling the old flags used.
  for (const char *yes : {"on", "true", "1"}) {
    CHECK(r.parse(*r.find("t.bool"), yes) == Value(true));
  }
  for (const char *no : {"off", "false", "0"}) {
    CHECK(r.parse(*r.find("t.bool"), no) == Value(false));
  }
  // Floats format as their shortest text.
  CHECK(r.format(*r.find("t.float"), Value(0.15f * 10.0f)) == "1.5");
}

TEST_CASE("settings: out-of-range, wrong-type and unknown values are refused") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  CHECK_THROWS_AS(r.parse(*r.find("t.float"), "2.5"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.float"), "0.4"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.float"), "nan"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.float"), "1.0x"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.int"), "11"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.int"), "1.5"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.mode"), "d"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.bool"), "yes"), std::invalid_argument);
  CHECK_THROWS_AS(r.parse(*r.find("t.vec"), "1,2"), std::invalid_argument);
  CHECK_THROWS_AS(r.set(*r.find("t.float"), Value(true)), std::invalid_argument);
  CHECK(t.f == 1.0f); // a refused value never reaches the struct
  Stack stack(r);
  CHECK_THROWS_AS(stack.putText(Layer::CommandLine, "t.nope", "1", "test"), std::invalid_argument);
  // The error names the key.
  try {
    r.parse(*r.find("t.float"), "9");
    FAIL("no throw");
  } catch (const std::invalid_argument &e) {
    CHECK(std::string(e.what()).starts_with("t.float: takes 0.5..2"));
  }
}

TEST_CASE("settings: the registry refuses bad declarations") {
  Registry r;
  registerTest(r);
  CHECK_THROWS_AS(add(r, {.key = "t.bool", .doc = "again"}, &TestSettings::b), std::logic_error);
  CHECK_THROWS_AS(add(r, {.key = "t.b2", .doc = "x", .phase = Phase::Rebuild}, &TestSettings::b),
                  std::logic_error); // not live and no why
  CHECK_THROWS_AS(add(r, {.key = "t.b3", .doc = ""}, &TestSettings::b), std::logic_error);
  CHECK_THROWS_AS(add(r, {.key = "nodomain", .doc = "x"}, &TestSettings::b), std::logic_error);
  CHECK_THROWS_AS(add(r, {.key = "t.m2", .doc = "x"}, &TestSettings::m), std::logic_error);
  CHECK_THROWS_AS(add(r, {.key = "t.f2", .doc = "x", .range = Range{2.0f, 3.0f}}, &TestSettings::f),
                  std::logic_error); // default outside its range
  CHECK_THROWS_AS(add(r, {.key = "t.f3", .doc = "x", .legacyFlag = "--float"}, &TestSettings::f),
                  std::logic_error);
  CHECK(r.findLegacyFlag("--float") == r.find("t.float"));
  CHECK(r.findLegacyEffect("inner") == r.find("t.inner"));
}

TEST_CASE("settings: layers resolve in order, the last one wins") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  Stack stack(r);
  stack.resolve();
  CHECK(t.f == 1.0f);
  CHECK(stack.source("t.float") == Layer::Default);
  CHECK(stack.origin("t.float") == "code");

  stack.putText(Layer::CommandLine, "t.float", "1.5", "--float");
  stack.putText(Layer::Baseline, "t.float", "0.75", "baseline.json");
  stack.putText(Layer::User, "t.float", "1.75", "user.json");
  stack.resolve();
  CHECK(t.f == 1.5f);
  CHECK(stack.source("t.float") == Layer::CommandLine);
  CHECK(stack.origin("t.float") == "--float");
  CHECK(stack.valueBelow(*r.find("t.float"), Layer::CommandLine) == Value(1.75f));

  stack.putText(Layer::Live, "t.float", "2", "inspector");
  stack.resolve();
  CHECK(t.f == 2.0f);
  CHECK(stack.source("t.float") == Layer::Live);

  // Removing a layer's value falls back to the next one down, never to a
  // stale value.
  stack.erase(Layer::Live, "t.float");
  stack.clear(Layer::CommandLine);
  stack.resolve();
  CHECK(t.f == 1.75f);
  stack.clear(Layer::User);
  stack.clear(Layer::Baseline);
  stack.resolve();
  CHECK(t.f == 1.0f);

  // Unregistered fields are left alone by resolve.
  t.inner.f = 0.5f;
  stack.resolve();
  CHECK(t.inner.f == 0.5f);

  // Load-phase edits are staged, not resolved.
  stack.stage("t.inner", Value(0.9f));
  stack.resolve();
  CHECK(t.inner.f == 0.5f);
  CHECK(stack.staged().size() == 1);
  stack.unstage("t.inner");
  CHECK(stack.staged().empty());
}

TEST_CASE("settings: a preset file round-trips through JSON") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  const std::map<std::string, Value> values = {{"t.bool", true},          {"t.int", 4},
                                               {"t.float", 0.15f * 10.0f}, {"t.mode", 2},
                                               {"t.text", std::string("a b")},
                                               {"t.vec", Vec3{0.1f, 0.2f, 0.3f}}};
  const std::string text = presetJson(r, values);
  CHECK(text.find("\"t.float\": 1.5") != std::string::npos); // shortest float text
  CHECK(text.find("\"t.mode\": \"c\"") != std::string::npos);  // enums by name
  CHECK(text.find("0.1,") != std::string::npos);               // vec3 parts, shortest

  const auto path = std::filesystem::temp_directory_path() /
                    ("meridian-settings-test-" + std::to_string(::getpid()) + ".json");
  writePreset(r, values, path);
  Stack stack(r);
  readPreset(stack, Layer::Preset, path);
  std::filesystem::remove(path);
  for (const auto &[key, value] : values) {
    REQUIRE(stack.entries(Layer::Preset).contains(key));
    CHECK(stack.entries(Layer::Preset).at(key).value == value);
    CHECK(stack.entries(Layer::Preset).at(key).origin == path.string());
  }
}

TEST_CASE("settings: preset files with unknown keys or bad values are refused") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  Stack stack(r);
  const auto path = std::filesystem::temp_directory_path() /
                    ("meridian-settings-bad-" + std::to_string(::getpid()) + ".json");
  const auto refuses = [&](const char *text, const char *message) {
    {
      std::ofstream(path) << text;
    }
    try {
      readPreset(stack, Layer::Preset, path);
      FAIL("no throw for " << text);
    } catch (const std::runtime_error &e) {
      CHECK_MESSAGE(std::string(e.what()).find(message) != std::string::npos, e.what());
    }
  };
  refuses(R"({"settings": {"t.nope": 1}})", "unknown setting t.nope");
  refuses(R"({"settings": {"t.float": 9}})", "t.float: takes 0.5..2");
  refuses(R"({"settings": {"t.bool": 1}})", "t.bool: takes true or false");
  refuses(R"({"settings": {"t.mode": "d"}})", "t.mode: takes a, b, c");
  refuses(R"({"settings": {"t.vec": [1, 2]}})", "t.vec: takes [x, y, z]");
  refuses(R"({"setting": {}})", "setting");
  refuses(R"({"settings": {"t.int": 1e20}})", "t.int: takes an integer"); // no UB cast
  refuses(R"({"settings": {"t.int": 2.5}})", "t.int: takes an integer");
  std::filesystem::remove(path);
  CHECK(stack.entries(Layer::Preset).empty());
}

// The drift check: every RendererSettings field has a registry entry, and
// every Effects field either has one or is on the list still to migrate.
// A new field added without an entry fails here; a migrated field must
// leave the list.
TEST_CASE("settings: every RendererSettings field is registered") {
  Registry r;
  registerRendererSettings(r);
  meridian::RendererSettings s;
  r.bind(s);
  std::set<const void *> registered;
  for (const Setting &setting : r.all()) {
    if (setting.owner == typeid(meridian::RendererSettings)) {
      registered.insert(setting.address(&s));
    }
  }

  for (const auto &[name, address] : members(s)) {
    if (name == "effects") {
      continue;
    }
    CHECK_MESSAGE(registered.contains(address), "RendererSettings::" << name << " has no entry");
  }

  const std::set<std::string> notMigrated = {
      "parallax",         "parallaxDepth",       "parallaxSelfShadow", "terrainDetail",
      "sward",            "swardCanopy",         "microShadows",       "microShadowStrength",
      "contactShadows",   "contactLength",       "bloom",              "cloudOutline",
      "cloudFootprint",   "cloudCirrusBreakup",  "cloudFlatBase",      "cloudCirrusVeil",
      "cloudSunMarch",    "cloudForwardDiffuse", "cloudCells",         "cloudShadowStrength",
      "aerialDistanceScale", "cutoutMipBias",    "giCanopyClumping",   "forestPatches",
      "stableTaa",        "shadeLight",          "farMatte",           "groundCanopy",
      "exposureShade",    "grass"};
  std::set<std::string> unregistered;
  for (const auto &[name, address] : members(s.effects)) {
    if (!registered.contains(address)) {
      unregistered.insert(name);
    }
  }
  CHECK(unregistered == notMigrated);
}

TEST_CASE("settings: the renderer's entries are sane") {
  Registry r;
  registerRendererSettings(r);
  meridian::RendererSettings s;
  r.bind(s);
  Stack stack(r);
  stack.resolve();
  // The registry's defaults are the struct's, and resolve keeps them.
  CHECK(s == meridian::RendererSettings{});
  // Old spellings reach the same entries.
  CHECK(r.findLegacyFlag("--cascade-blend") == r.find("shadows.cascade-blend"));
  CHECK(r.findLegacyEffect("voxel-brick-hiz") == r.find("voxels.brick-hiz"));
  // The old flag's range: 0 would make the blend's smoothstep degenerate.
  CHECK_THROWS_AS(stack.putText(Layer::CommandLine, "shadows.cascade-blend", "0", "test"),
                  std::invalid_argument);
  stack.putText(Layer::CommandLine, "lighting.sky-reflection", "filtered-horizon", "test");
  stack.resolve();
  CHECK(s.skyReflection == meridian::Renderer::SkyReflection::FilteredHorizon);
  // Every listing writes.
  CHECK(listJson(stack).find("\"key\": \"forest.patches\"") != std::string::npos);
  CHECK(listMarkdown(stack).find("`geometry.visibility-buffer`") != std::string::npos);
  CHECK(listText(stack).find("lighting.sky-reflection = filtered-horizon") != std::string::npos);
}

TEST_CASE("commands: set, get, reset and list over the live layer") {
  Registry r;
  registerTest(r);
  TestSettings t;
  r.bind(t);
  Stack stack(r);
  stack.resolve();
  int changes = 0;
  Commands commands;
  addSettingsCommands(commands, stack, [&] { ++changes; });

  CHECK(commands.run("").ok);
  CHECK(commands.run("   # only a comment").ok);
  Result result = commands.run("set t.float=1.5 t.bool=on");
  CHECK(result.ok);
  CHECK(t.f == 1.5f);
  CHECK(t.b);
  CHECK(changes == 1); // one batch, one apply
  CHECK(stack.source("t.float") == Layer::Live);
  CHECK(commands.run("get t.float").message == "t.float=1.5  (live: console)");

  // All or nothing: one bad pair leaves every value as it was.
  result = commands.run("set t.float=1.75 t.int=99");
  CHECK_FALSE(result.ok);
  CHECK(result.message.find("t.int") != std::string::npos);
  CHECK(t.f == 1.5f);
  CHECK(changes == 1);

  // Load-phase keys are staged for a restart, not applied.
  result = commands.run("set t.inner=0.9");
  CHECK(result.ok);
  CHECK(result.message.find("staged") != std::string::npos);
  CHECK(t.inner.f == 0.5f);
  CHECK(stack.staged().contains("t.inner"));
  CHECK(changes == 1);

  CHECK(commands.run("list t.f").message.find("t.float=1.5  [live, live]") != std::string::npos);
  CHECK(commands.run("reset all").ok);
  CHECK(t.f == 1.0f);
  CHECK_FALSE(t.b);
  CHECK(stack.staged().empty());
  CHECK(changes == 2);

  CHECK_FALSE(commands.run("frobnicate").ok);
  CHECK_FALSE(commands.run("set").ok);
  CHECK_FALSE(commands.run("set t.nope=1").ok);
  CHECK(commands.run("help set").message.starts_with("set KEY=VALUE"));
  CHECK_THROWS_AS(commands.add({"set", "", "again", nullptr}), std::logic_error);
}

TEST_CASE("commands: words split on spaces, quotes keep them, # starts a comment") {
  using V = std::vector<std::string>;
  CHECK(splitWords("set a=1  b=2") == V{"set", "a=1", "b=2"});
  CHECK(splitWords("capture \"my shot #2.png\"") == V{"capture", "my shot #2.png"});
  CHECK(splitWords("set a=1 # a note") == V{"set", "a=1"});
  CHECK(splitWords("set t.text=a#b") == V{"set", "t.text=a#b"}); // '#' inside a word stays
  CHECK(splitWords("   ").empty());
  CHECK_THROWS_AS(splitWords("capture \"open"), std::invalid_argument);
  Commands commands;
  CHECK_FALSE(commands.run("help \"open").ok);
}
