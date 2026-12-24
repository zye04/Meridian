#include <meridian/app/run_options.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace meridian::app {

namespace {

constexpr std::string_view kOptionHelp =
    "--camera x y z yaw pitch, --camera-velocity x y z, "
    "--camera-angular-velocity yaw pitch, --camera-yaw-rate rad/s, "
    "--set key=value, --settings file.json, --list-settings [text|json|markdown], "
    "--set-at frame key=value, --run-at seconds command, --reference spp, "
    "--reference-mode radiance|albedo|white|leaf|sun, --no-occlusion, "
    "--far-shadows tlas|voxel, --forest-patches off|on, --gi off|probes|hybrid, "
    "--gi-fresh-budget n, --voxel-lod on|off|near, --visibility off|on, --voxel-near m, "
    "--voxel-coverage hash|area-pixel-phase, --foliage-specular-aa off|on|neighbours, "
    "--crown-fill off|on, --sky-reflection mix|filtered|horizon|filtered-horizon, "
    "--foliage-roughness-floor R, --voxel-crown-light off|on, --voxel-self-shadow K, "
    "--shade-light off|on, --leaf-light off|on|gi-weighted, --shadows raster|rt, "
    "--shadow-refresh, --shadow-scroll off|on, --cascade-blend f, --cascade-ladder on|off, "
    "--voxel-fine m, --voxel-leaf-ambient cooked|crown, --overlay name, "
    "--benchmark seconds file.csv, --route file.route, --on-foot on|off, --film from seconds file, --lod-error px, --render-scale s, "
    "--aa dlss|taa, --dlss-mode dlaa|quality|balanced|performance, "
    "--dlss-preset E|F|J|K|L|M, --rr on|off, --rr-preset D|E|F, --windowed, "
    "--debug-view none|base-color|lod|stretch|sun|ambient|specular|luminance, "
    "--report-at frame, --game-time s, --freeze-time, "
    "--debug-filter solo-instance|solo-material|hide-instance|hide-material frame, "
    "--time-scale x, --clouds on|off, --dump-weather-map file.png, "
    "--capture file.png|file.pfm, --capture-albedo file.pfm, --capture-guides prefix, --capture-surfaces, --capture-records, "
    "--capture-sequence n, --capture-views file dir, --frames n";

// The options a --capture-views line may set besides the game's
// (Game::viewOptions): everything that changes between frames without a
// reload.
constexpr std::string_view kViewOptions[] = {
    "--camera",         "--game-time",    "--freeze-time",
    "--time-scale",     "--debug-view",   "--debug-filter",
    "--frames",         "--set",          "--sky-reflection",
    "--foliage-roughness-floor",          "--foliage-specular-aa",
    "--voxel-self-shadow",                "--camera-velocity",
    "--camera-angular-velocity",          "--camera-yaw-rate"};

CliSetting splitSetting(const std::string &text, const std::string &flag) {
  const size_t eq = text.find('=');
  if (eq == std::string::npos || eq == 0) {
    throw std::runtime_error(flag + " takes KEY=VALUE (got " + text + ")");
  }
  return {text.substr(0, eq), text.substr(eq + 1), flag};
}

float numberIn(Arguments &args, float min, float max, const char *takes) {
  const float value = args.number();
  if (!(value >= min && value <= max)) {
    throw std::runtime_error(args.flag() + " takes " + takes);
  }
  return value;
}

// One of the engine's flags; false if it is not one.
bool parseRunOption(Arguments &args, const Game &game, bool hasEditor, RunOptions &options) {
  const std::string &arg = args.flag();
  if (arg == "--set") {
    options.settings.push_back(splitSetting(args.text(), "--set"));
  } else if (arg == "--settings") {
    options.settingsFiles.emplace_back(args.text());
  } else if (arg == "--list-settings") {
    options.listSettings = "text";
    if (!args.peek().empty() && !args.peek().starts_with("--")) {
      constexpr const char *kFormats[] = {"text", "json", "markdown"};
      options.listSettings = kFormats[args.choice({"text", "json", "markdown"})];
    }
  } else if (arg == "--run-at") {
    const float seconds = args.number();
    options.runAt.emplace_back(seconds, args.text());
  } else if (arg == "--set-at") {
    const int frame = args.integer();
    if (frame < 1) {
      throw std::runtime_error("--set-at takes a frame >= 1 and KEY=VALUE");
    }
    options.setAt.emplace_back(frame, splitSetting(args.text(), "--set-at"));
  } else if (arg == "--camera") {
    Camera camera;
    camera.position = {args.number(), args.number(), args.number()};
    camera.yaw = args.number();
    camera.pitch = args.number();
    options.camera = camera;
  } else if (arg == "--camera-velocity") {
    options.cameraVelocity = {args.number(), args.number(), args.number()};
  } else if (arg == "--camera-angular-velocity") {
    const float yawRate = args.number();
    options.cameraAngularVelocity = {yawRate, args.number()};
  } else if (arg == "--camera-yaw-rate") {
    options.cameraAngularVelocity = {args.number(), 0.0f};
  } else if (arg == "--overlay") {
    const std::string panel = args.text();
    if (panel == "perf") {
      options.overlayPerf = true;
    } else if (panel == "nr") {
      options.overlayNr = true;
    } else if (panel == "settings") {
      options.overlaySettings = true;
    } else if (game.hasPanel(panel)) {
      options.overlayGame = panel;
    } else {
      throw std::runtime_error("--overlay takes perf, nr, settings or a panel of the game's "
                               "(got " + panel + ")");
    }
  } else if (arg == "--benchmark") {
    options.benchmarkSeconds = args.number();
    if (!(options.benchmarkSeconds > 0.0f)) {
      throw std::runtime_error("--benchmark takes seconds > 0 and a file.csv");
    }
    options.benchmarkPath = args.text();
  } else if (arg == "--film") {
    options.filmFrom = args.number();
    options.filmSeconds = args.number();
    if (!(options.filmSeconds > 0.0f)) {
      throw std::runtime_error("--film takes from, seconds > 0 and a file");
    }
    options.filmPath = args.text();
  } else if (arg == "--route") {
    const std::string path = args.text();
    std::ifstream file(path);
    if (!file) {
      throw std::runtime_error("Can't read route " + path);
    }
    options.route = parseRoute(file);
  } else if (arg == "--on-foot") {
    options.onFoot = args.onOff();
  } else if (arg == "--capture-sequence") {
    options.captureSequence = args.integer();
  } else if (arg == "--capture-albedo") {
    options.albedoCapturePath = args.text();
  } else if (arg == "--capture-guides") {
    options.guidesCapturePrefix = args.text();
  } else if (arg == "--capture-surfaces") {
    options.captureSurfaces = true;
  } else if (arg == "--capture-records") {
    options.captureRecords = true;
  } else if (arg == "--capture") {
    options.capturePath = args.text();
  } else if (arg == "--capture-views") {
    options.captureViewsPath = args.text();
    options.captureViewsDir = args.text();
  } else if (arg == "--editor" || arg == "--editor-command") {
    if (!hasEditor) {
      throw std::runtime_error(arg + ": the editor is a program of its own, meridian-editor "
                                     "(./play.sh --editor starts it)");
    }
    if (arg == "--editor") {
      options.showEditor = true;
    } else {
      options.editorCommands.push_back(args.text());
    }
  } else if (arg == "--windowed") {
    options.fullscreen = false;
  } else if (arg == "--shadows") {
    options.shadows = args.choice({"raster", "rt"}) == 1 ? ShadowMode::Rt : ShadowMode::Raster;
  } else if (arg == "--ray-tracing") {
    options.rayTracing = args.onOff();
  } else if (arg == "--shadow-refresh") {
    options.shadowRefresh = true;
  } else if (arg == "--shadow-scroll") {
    options.shadowScroll = args.onOff();
  } else if (arg == "--no-occlusion") {
    options.occlusion = false;
  } else if (arg == "--lod-error") {
    options.lodError = args.number();
  } else if (arg == "--render-scale") {
    const float scale = args.number();
    if (!(scale > 0.0f && scale <= 1.0f)) {
      throw std::runtime_error("--render-scale takes a value in (0, 1]");
    }
    options.renderScale = scale;
  } else if (arg == "--aa") {
    options.aa = args.choice({"dlss", "taa"}) == 0 ? AaMethod::Dlss : AaMethod::Taa;
  } else if (arg == "--dlss-mode") {
    constexpr DlssMode kModes[] = {DlssMode::Dlaa, DlssMode::Quality, DlssMode::Balanced,
                                   DlssMode::Performance};
    options.dlssMode = kModes[args.choice({"dlaa", "quality", "balanced", "performance"})];
  } else if (arg == "--dlss-preset") {
    // The presets NGX 310.9.16 names (nvsdk_ngx_defs.h); the other
    // letters are removed or reserved.
    options.dlssPreset = "EFJKLM"[args.choice({"E", "F", "J", "K", "L", "M"})];
  } else if (arg == "--rr-preset") {
    options.denoiserPreset = "DEF"[args.choice({"D", "E", "F"})];
  } else if (arg == "--rr") {
    options.rayReconstruction = args.onOff();
  } else if (arg == "--reference") {
    const float samples = args.number();
    if (!(samples >= 1.0f)) {
      throw std::runtime_error("--reference takes a sample count >= 1");
    }
    options.referenceSamples = static_cast<uint32_t>(samples);
  } else if (arg == "--reference-mode") {
    constexpr ReferenceMode kModes[] = {ReferenceMode::Radiance, ReferenceMode::Albedo,
                                        ReferenceMode::FurnaceWhite, ReferenceMode::FurnaceLeaf,
                                        ReferenceMode::FurnaceSun};
    options.referenceMode = kModes[args.choice({"radiance", "albedo", "white", "leaf", "sun"})];
  } else if (arg == "--far-shadows") {
    options.voxelFarShadows = args.choice({"tlas", "voxel"}) == 1;
  } else if (arg == "--gi") {
    constexpr GiMode kModes[] = {GiMode::Off, GiMode::Probes, GiMode::Hybrid};
    options.gi = kModes[args.choice({"off", "probes", "hybrid"})];
  } else if (arg == "--gi-fresh-budget") {
    const int probes = args.integer();
    if (probes < 0) {
      throw std::runtime_error("--gi-fresh-budget takes a probe count >= 0");
    }
    options.giFreshBudget = static_cast<uint32_t>(probes);
  } else if (arg == "--voxel-lod") {
    const size_t mode = args.choice({"off", "on", "near"});
    options.voxelLod = mode == 0 ? VoxelLod::Off : VoxelLod::On;
    if (mode == 2) {
      options.voxelNear = 150.0f;
    }
  } else if (arg == "--voxel-near") {
    options.voxelNear = args.number();
    if (!(options.voxelNear >= 0.0f)) {
      throw std::runtime_error("--voxel-near takes meters >= 0");
    }
  } else if (arg == "--voxel-coverage") {
    options.voxelCoverage = static_cast<VoxelCoverage>(args.choice({"hash", "area-pixel-phase"}));
  } else if (arg == "--foliage-specular-aa") {
    options.foliageSpecularAa =
        static_cast<Renderer::FoliageSpecularAa>(args.choice({"off", "on", "neighbours"}));
  } else if (arg == "--shade-light") {
    options.shadeLight = args.onOff();
  } else if (arg == "--crown-fill") {
    options.crownFill = static_cast<Renderer::CrownFill>(args.choice({"off", "on"}));
  } else if (arg == "--foliage-roughness-floor") {
    options.foliageRoughnessFloor =
        numberIn(args, 0.0f, 1.0f, "a perceptual roughness in 0..1");
  } else if (arg == "--voxel-crown-light") {
    const bool on = args.onOff();
    if (on) {
      options.crownFill = Renderer::CrownFill::On;
    }
    options.voxelSelfShadow = on ? kVoxelCrownLightSelfShadow : 0.0f;
  } else if (arg == "--voxel-self-shadow") {
    options.voxelSelfShadow = numberIn(args, 0.0f, 4.0f, "a strength in 0..4");
  } else if (arg == "--voxel-leaf-ambient") {
    options.voxelLeafAmbient = args.choice({"cooked", "crown"}) == 1
                                   ? Renderer::VoxelLeafAmbient::Crown
                                   : Renderer::VoxelLeafAmbient::Cooked;
  } else if (arg == "--voxel-fine") {
    options.voxelFine = numberIn(args, 0.0f, 1000.0f, "meters in 0..1000");
  } else if (arg == "--cascade-ladder") {
    options.cascadeLadder = args.onOff();
  } else if (arg == "--leaf-light") {
    options.leafLight =
        static_cast<Renderer::LeafLight>(args.choice({"off", "on", "gi-weighted"}));
  } else if (arg == "--frames") {
    options.frames = args.integer();
  } else if (arg == "--time-scale") {
    options.timeScale = args.number();
  } else if (arg == "--clouds") {
    options.clouds = args.onOff();
  } else if (arg == "--dump-weather-map") {
    options.weatherMapPath = args.text();
  } else if (arg == "--debug-view") {
    const auto view = parseDebugView(args.text());
    if (!view) {
      std::string names;
      for (uint32_t v = 0; v < uint32_t(DebugView::Count); ++v) {
        names += std::string(v ? ", " : "") + debugViewName(DebugView(v));
      }
      throw std::runtime_error("--debug-view takes " + names);
    }
    options.debugView = *view;
  } else if (arg == "--report-at") {
    options.reportAt = args.integer();
  } else if (arg == "--game-time") {
    options.gameTime = args.number();
  } else if (arg == "--freeze-time") {
    options.freezeTime = true;
  } else if (arg == "--debug-filter") {
    options.filterStep = 1 + int(args.choice({kFilterSteps[1].name, kFilterSteps[2].name,
                                              kFilterSteps[3].name, kFilterSteps[4].name}));
    options.filterAt = args.integer();
  } else {
    return false;
  }
  return true;
}

void checkCombinations(RunOptions &options) {
  // Enough frames for temporal accumulation and exposure to settle.
  if ((options.capturePath || options.weatherMapPath || options.captureViewsPath) &&
      options.frames == 0 && options.benchmarkSeconds == 0.0f) {
    options.frames = 120;
  }
  const bool moving = options.cameraVelocity || options.cameraAngularVelocity;
  if (options.captureViewsPath && (options.capturePath || options.benchmarkSeconds > 0.0f ||
                                   options.referenceSamples > 0 || moving)) {
    throw std::runtime_error("--capture-views can't be combined with --capture, --benchmark, "
                             "--reference or camera velocities");
  }
  if (moving && options.frames == 0) {
    throw std::runtime_error("--camera-velocity and --camera-angular-velocity need --capture or "
                             "--frames");
  }
  if (options.benchmarkSeconds > 0.0f && (options.capturePath || moving)) {
    throw std::runtime_error("--benchmark can't be combined with --capture, --camera-velocity or "
                             "--camera-angular-velocity");
  }
  if (!options.route.empty() && options.benchmarkSeconds == 0.0f) {
    throw std::runtime_error("--route needs --benchmark");
  }
  if (!options.filmPath.empty() && options.benchmarkSeconds == 0.0f) {
    throw std::runtime_error("--film needs --benchmark");
  }
  if (options.captureSequence > 0 && !options.capturePath) {
    throw std::runtime_error("--capture-sequence needs --capture");
  }
  if (options.albedoCapturePath && !options.capturePath) {
    throw std::runtime_error("--capture-albedo needs --capture");
  }
  if (options.guidesCapturePrefix && !options.capturePath) {
    throw std::runtime_error("--capture-guides needs --capture");
  }
  if (options.referenceSamples > 0 &&
      (!options.capturePath || options.benchmarkSeconds > 0.0f || options.captureSequence > 0 ||
       moving || options.albedoCapturePath || options.guidesCapturePrefix)) {
    throw std::runtime_error("--reference needs --capture, without --benchmark, "
                             "--capture-sequence, --capture-albedo, --capture-guides or camera "
                             "velocities (the reference's albedo: --reference-mode albedo)");
  }
  // The reference traces display pixels, while the haze froxels it reads are
  // indexed in render pixels.
  if (options.referenceSamples > 0 &&
      ((options.dlssMode && *options.dlssMode != DlssMode::Dlaa) ||
       (options.renderScale && *options.renderScale < 1.0f))) {
    throw std::runtime_error("--reference needs native rendering (DLAA or --render-scale 1)");
  }
}

} // namespace

ParsedOptions parseOptions(std::span<const std::string> words, const control::Registry &registry,
                           const Game &game, bool hasEditor) {
  ParsedOptions options{{}, game.makeOptions()};
  for (Arguments args(words); !args.done(); args.next()) {
    const std::string arg = args.flag();
    // Old flags that are now aliases for registered settings.
    if (const control::Setting *setting = registry.findLegacyFlag(arg)) {
      options.run.settings.push_back({std::string(setting->spec.key), args.text(), arg});
      continue;
    }
    if (!parseRunOption(args, game, hasEditor, options.run) &&
        !game.parseOption(args, registry, *options.game, options.run)) {
      throw std::runtime_error("unknown option " + arg + " (use " + std::string(kOptionHelp) +
                               (game.optionHelp().empty() ? "" : ", ") +
                               std::string(game.optionHelp()) +
                               (hasEditor ? ", --editor, --editor-command line)" : ")"));
    }
  }
  checkCombinations(options.run);
  return options;
}

std::vector<CaptureView> loadCaptureViews(const RunOptions &launch,
                                          std::span<const std::string> words,
                                          const control::Registry &registry, const Game &game,
                                          bool hasEditor) {
  std::ifstream file(*launch.captureViewsPath);
  if (!file) {
    throw std::runtime_error("can't read " + launch.captureViewsPath->string());
  }
  const auto isViewOption = [&](std::string_view name) {
    const auto options = game.viewOptions();
    return std::find(std::begin(kViewOptions), std::end(kViewOptions), name) !=
               std::end(kViewOptions) ||
           std::any_of(options.begin(), options.end(),
                       [&](const ViewOption &option) { return option.name == name; });
  };
  std::vector<std::string> base;
  for (size_t i = 0; i < words.size(); ++i) {
    if (words[i] == "--capture-views") {
      i += 2;
    } else {
      base.push_back(words[i]);
    }
  }
  std::vector<CaptureView> views;
  std::string line;
  for (int number = 1; std::getline(file, line); ++number) {
    std::istringstream fields(line);
    std::string name;
    if (!(fields >> name) || name[0] == '#' || name == "flock") {
      continue;
    }
    const std::string where =
        launch.captureViewsPath->string() + ":" + std::to_string(number) + ": ";
    if (name.find('/') != std::string::npos || name.starts_with("-")) {
      throw std::runtime_error(where + "a line starts with the view's name (no '/')");
    }
    for (const CaptureView &view : views) {
      if (view.name == name) {
        throw std::runtime_error(where + "view " + name + " is listed twice");
      }
    }
    std::vector<std::string> args = base;
    for (std::string word; fields >> word;) {
      if (word.starts_with("--") && !isViewOption(word)) {
        throw std::runtime_error(where + word +
                                 " needs a reload: give it to the launch, not to a view");
      }
      args.push_back(word);
    }
    try {
      views.push_back({name, parseOptions(args, registry, game, hasEditor)});
      RunOptions &run = views.back().options.run;
      run.frames = run.frames > 0 ? run.frames : launch.frames;
    } catch (const std::exception &error) {
      throw std::runtime_error(where + error.what());
    }
  }
  if (views.empty()) {
    throw std::runtime_error(launch.captureViewsPath->string() + " lists no views");
  }
  return views;
}

std::vector<std::string> restartArguments(std::span<const std::string> words,
                                          const control::Stack &settings, const Camera &camera) {
  const control::Registry &registry = settings.registry();
  std::vector<std::string> args;
  for (size_t i = 0; i < words.size(); ++i) {
    if (words[i] == "--editor-command" && i + 1 < words.size()) {
      i += 1;
    } else if (words[i] == "--set-at" && i + 2 < words.size()) {
      i += 2;
    } else {
      args.push_back(words[i]);
    }
  }
  const auto set = [&](const std::string &key, const control::Value &value) {
    args.emplace_back("--set");
    args.push_back(key + "=" + registry.format(*registry.find(key), value));
  };
  for (const auto &[key, entry] : settings.entries(control::Layer::Live)) {
    set(key, entry.value);
  }
  for (const auto &[key, value] : settings.staged()) {
    set(key, value);
  }
  args.emplace_back("--camera");
  const auto add = [&](const char *format, float value) {
    char text[48];
    std::snprintf(text, sizeof(text), format, value);
    args.emplace_back(text);
  };
  add("%.3f", camera.position.x);
  add("%.3f", camera.position.y);
  add("%.3f", camera.position.z);
  add("%.4f", camera.yaw);
  add("%.4f", camera.pitch);
  return args;
}

} // namespace meridian::app
