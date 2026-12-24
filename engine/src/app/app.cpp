#include <meridian/app/app.h>

#include "app_commands.h"
#include "live_world.h"
#include "nr_panel.h"
#include "perf_overlay.h"
#include "report.h"
#include "shader_watcher.h"

#include <meridian/control/inspector.h>
#include <meridian/control/json_io.h>
#include <meridian/control/renderer_settings.h>
#include <meridian/core/files.h>
#include <meridian/core/log.h>
#include <meridian/lighting/shadow_cascades.h>
#include <meridian/post/upscaler_vk.h>
#include <meridian/terrain/terrain.h>

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <deque>
#include <fstream>
#include <map>
#include <numbers>
#include <stdexcept>
#include <unistd.h>
#include <utility>

namespace meridian::app {

namespace {

using WallClock = std::chrono::steady_clock;

constexpr float kMoveSpeed = 30.0f;
constexpr float kSprintMultiplier = 5.0f;
constexpr float kMouseSensitivity = 0.002f;
constexpr float kMaxPitch = 1.55f;
constexpr float kWalkSpeed = 1.4f;
constexpr float kWalkSprintSpeed = 5.0f;
constexpr float kJump = 3.2f; // m/s upwards: half a metre high

// Scripted runs (motion and exposure) use a fixed step so they repeat exactly.
constexpr float kScriptedStep = 1.0f / 60.0f;
constexpr int kBenchmarkWarmupFrames = 60;

// Turns the camera, and flies it. On foot WASD stays horizontal and the camera where it is: returns
// where whoever walks wants to go.
std::optional<World::Walking> steerCamera(Camera &camera, const Window &window, float deltaSeconds, bool onFoot, float speedScale) {
  const MouseDelta mouse = window.mouseDelta();
  camera.yaw += mouse.x * kMouseSensitivity;
  camera.pitch = std::clamp(camera.pitch - mouse.y * kMouseSensitivity, -kMaxPitch, kMaxPitch);

  // Walking uses the yaw-only heading so pitch never shrinks the vector.
  const Vec3 forward =
      onFoot ? Vec3{std::sin(camera.yaw), 0.0f, -std::cos(camera.yaw)} : camera.forward();
  Vec3 move;
  if (window.isKeyDown(Key::W)) {
    move = move + forward;
  }
  if (window.isKeyDown(Key::S)) {
    move = move - forward;
  }
  if (window.isKeyDown(Key::D)) {
    move = move + camera.right();
  }
  if (window.isKeyDown(Key::A)) {
    move = move - camera.right();
  }
  if (!onFoot) {
    if (window.isKeyDown(Key::Space)) {
      move.y += 1.0f;
    }
    if (window.isKeyDown(Key::LeftControl)) {
      move.y -= 1.0f;
    }
  }
  const bool sprint = window.isKeyDown(Key::LeftShift);
  const float speed = speedScale * (onFoot ? (sprint ? kWalkSprintSpeed : kWalkSpeed) : (sprint ? kMoveSpeed * kSprintMultiplier : kMoveSpeed));
  const Vec3 velocity = length(move) > 0.0f ? normalize(move) * speed : Vec3{};
  if (onFoot) {
    return World::Walking{velocity, window.isKeyDown(Key::Space) ? kJump : 0.0f};
  }
  camera.position = camera.position + velocity * deltaSeconds;
  return std::nullopt;
}

// Applies a filter step to a pick (nothing to apply: off, with a message).
void applyFilter(Renderer &renderer, int step, const std::optional<PixelPick> &pick) {
  const FilterStep &f = kFilterSteps[step];
  DebugFilter filter;
  if (step != 0 && pick) {
    if (f.material && pick->material) {
      filter = {f.mode, true, *pick->material};
    } else if (!f.material &&
               (pick->kind == PickKind::Triangles || pick->kind == PickKind::Voxels)) {
      filter = {f.mode, false, pick->instance};
    }
  }
  renderer.setDebugFilter(filter);
  if (step == 0) {
    std::printf("Filter: off\n");
  } else if (filter.mode == DebugFilterMode::None) {
    std::printf("Filter: %s: no %s at the crosshair\n", f.name,
                f.material ? "material" : "instance");
  } else if (f.material) {
    std::printf("Filter: %s %u (%s)\n", f.name, filter.target, pick->materialName.c_str());
  } else {
    std::printf("Filter: %s %u (%s)\n", f.name, filter.target, pick->meshName.c_str());
  }
  std::fflush(stdout);
}

// A run's (or a --capture-views view's) command-line settings.
void putCommandLine(control::Stack &settings, const RunOptions &options) {
  settings.clear(control::Layer::CommandLine);
  for (const CliSetting &entry : options.settings) {
    try {
      settings.putText(control::Layer::CommandLine, entry.key, entry.text, entry.origin);
    } catch (const std::invalid_argument &error) {
      throw std::runtime_error(entry.origin + ": " + error.what());
    }
  }
}

// Refuses a --set-at the run could not carry out, before the long load.
void checkSetAt(const control::Registry &registry, const RunOptions &options) {
  for (const auto &[frame, entry] : options.setAt) {
    const control::Setting *setting = registry.find(entry.key);
    if (!setting) {
      throw std::runtime_error("--set-at: unknown setting " + entry.key +
                               " (--list-settings lists them)");
    }
    if (setting->spec.phase == control::Phase::Load) {
      throw std::runtime_error("--set-at: " + entry.key +
                               " is a load-phase setting and can't change while running; give it "
                               "at launch (--set)");
    }
    try {
      registry.parse(*setting, entry.text);
    } catch (const std::invalid_argument &error) {
      throw std::runtime_error(std::string("--set-at: ") + error.what());
    }
  }
}

// Everything runApp loads before the window opens.
struct Launch {
  std::span<const std::string> words;
  const ParsedOptions &options;
  const std::vector<CaptureView> &views;
  RendererSettings &rendererSettings; // the settings stack writes into it
};

constexpr size_t kMeanPasses = 48; // frames printStats averages their times over

class Runner final : public App {
public:
  Runner(const Launch &launch, Window &w, Renderer &r, control::Stack &s, control::Commands &c,
         Game &g, Shell *shell, const AppConfig &config, std::vector<std::string> &restart)
      : App(w, r, s, c, g, launch.options.run, config.presetDirectory,
            launch.options.run.frames == 0 && launch.options.run.benchmarkSeconds == 0.0f),
        launch_(launch), shell_(shell), restart_(restart), title_(config.title),
        report_(launch.words, g.viewOptions()), run_(&launch.options.run),
        runGame_(launch.options.game.get()), viewPending_(!launch.views.empty()) {}

  int run();

  World *world() override { return live_ ? live_->world() : nullptr; }
  void requestRestart() override {
    restart_ = restartArguments(launch_.words, settings, camera);
    window.close(); // the loop ends, everything shuts down, runApp restarts
  }
  void reloadShaders() override { shaders_.request(); }

private:
  bool shellActive() const { return shell_ && shell_->active(); }
  bool benchmark() const { return options.benchmarkSeconds > 0.0f; }
  bool keepRunning() const;
  bool pressed(Key key);

  void load();
  void applySettings();
  void swapShaders();
  void startView();
  void scriptMotion(const RunOptions &script, int framesLeft);
  void startFilter(int step);
  void measureFrame(WallClock::time_point now, float frameMs);
  void handleInput(float deltaSeconds);
  void requestCaptures(int runFrame);
  void drawOverlay();
  void drawCrosshair();
  void drawInspector();
  void afterDraw(int runFrame);
  void printStats(int frameCount, uint32_t validationErrors);
  void updateTitle(WallClock::time_point now);
  int finish();

  const Launch &launch_;
  Shell *shell_;
  std::vector<std::string> &restart_;
  std::string title_;

  Report report_;
  PerfOverlay perf_;
  NrPanel nrPanel_;
  // F2: the settings inspector (control/inspector.h), built from the registry.
  control::Inspector inspector_;
  bool inspectorOpen_ = false;
  bool panelOpen_ = false; // any panel: cursor free, camera still
  std::map<Key, bool> keyWasDown_;
  std::unique_ptr<LiveWorld> live_;               // none where there is no land
  std::optional<World::Walking> onFoot_; // this frame
  size_t ranAt_ = 0;                     // of RunOptions::runAt
  // The latest frames' passes, for printStats: some take turns over the frames.
  std::deque<std::vector<PassTime>> latestPasses_;

  // The run's per-view options: the launch's, or the --capture-views view
  // being rendered (which started after frame viewStart_).
  const RunOptions *run_;
  const GameOptions *runGame_;
  size_t viewIndex_ = 0;
  bool viewPending_;
  int viewStart_ = 0;
  uint32_t viewValidationStart_ = 0;
  // The values a view may not change (rebuild and load phases).
  RendererSettings launchSettings_;

  // A --capture-views view scripts its own motion, ending at its camera.
  Vec3 scriptedEnd_;
  float scriptedYaw_ = 0.0f, scriptedPitch_ = 0.0f;

  // The solo/hide step (kFilterSteps) and its pick, made after the draw
  // that F8 (or --debug-filter) kept the id target for.
  int filterStep_ = 0;
  bool filterPickPending_ = false;
  std::optional<PixelPick> filterPick_;

  int totalFrames_ = 0;
  bool benchmarkDone_ = false;
  bool benchmarkWritten_ = true;
  WallClock::time_point benchmarkStart_;
  WallClock::time_point referenceStart_;
  // The window title's average.
  WallClock::time_point titleStart_;
  int titleFrames_ = 0;
  float titleGpuMs_ = 0.0f;

  ShaderWatcher shaders_{[this] { return renderer.buildChangedShaders(); }};
};

bool Runner::keepRunning() const {
  if (window.shouldClose()) {
    return false;
  }
  if (interactive) {
    return true;
  }
  if (benchmark()) {
    return !benchmarkDone_;
  }
  if (!launch_.views.empty()) {
    return viewIndex_ < launch_.views.size();
  }
  return totalFrames_ < options.frames + static_cast<int>(options.referenceSamples);
}

// Whether the key went down since the last call for it (once per frame).
bool Runner::pressed(Key key) {
  const bool down = window.isKeyDown(key);
  const bool wasDown = std::exchange(keyWasDown_[key], down);
  return down && !wasDown;
}

void Runner::applySettings() {
  // The effects not in the registry yet are the game's; the stack writes the
  // registered fields over them.
  launch_.rendererSettings.effects = game.effects();
  settings.resolve();
  renderer.setSettings(launch_.rendererSettings);
}

void Runner::swapShaders() {
  const auto result = shaders_.poll();
  if (!result) {
    return;
  }
  if (result->ready) {
    renderer.applyShaders();
  }
  for (const std::string &line : result->log) {
    if (shell_) {
      shell_->log(line);
    } else {
      std::printf("%s\n", line.c_str());
    }
  }
  std::fflush(stdout);
}

void Runner::load() {
  window.setCursorCaptured(interactive);
  renderer.setOcclusionCulling(options.occlusion);
  renderer.setShadowMode(options.shadows);
  settings.resolve();
  renderer.setRayTracing(options.shadows == ShadowMode::Rt || options.referenceSamples > 0 ||
                         options.rayTracing || launch_.rendererSettings.pathTracing);
  renderer.setShadowRefresh(options.shadowRefresh);
  renderer.setShadowScroll(options.shadowScroll);
  renderer.setCascadeLadder(options.cascadeLadder);
  renderer.setVoxelFarShadows(options.voxelFarShadows);
  renderer.setDebugView(options.debugView);
  renderer.setGiMode(options.gi);
  renderer.setGiFreshBudget(options.giFreshBudget);
  if (options.albedoCapturePath || options.guidesCapturePrefix || options.captureSurfaces) {
    renderer.enableAlbedoCapture();
  }
  renderer.setVoxelLod(options.voxelLod);
  renderer.setVoxelNear(options.voxelNear);
  renderer.setVoxelCoverage(options.voxelCoverage);
  renderer.setFoliageSpecularAa(options.foliageSpecularAa);
  renderer.setCrownFill(options.crownFill);
  renderer.setFoliageRoughnessFloor(options.foliageRoughnessFloor);
  renderer.setVoxelSelfShadow(options.voxelSelfShadow);
  renderer.setVoxelFine(options.voxelFine);
  renderer.setVoxelLeafAmbient(options.voxelLeafAmbient);
  renderer.setShadeLight(options.shadeLight);
  renderer.setLeafLight(options.leafLight);
  renderer.setLodErrorPixels(options.lodError);
  renderer.setCloudsEnabled(options.clouds);
  applySettings();
  launchSettings_ = launch_.rendererSettings;

  startCamera = game.load(*this, *runGame_);
  if (game.land()) {
    live_ = std::make_unique<LiveWorld>(game.land());
  }

  clock = {options.gameTime, options.freezeTime, options.timeScale};
  game.startView(*this, *runGame_);
  applySettings();

  perf_.setVisible(options.overlayPerf);
  nrPanel_.setVisible(options.overlayNr);
  inspectorOpen_ = options.overlaySettings;
  if (!options.overlayGame.empty()) {
    game.openPanel(options.overlayGame);
  }
  panelOpen_ = game.panelOpen() || nrPanel_.visible() || inspectorOpen_;
  if (panelOpen_) {
    window.setCursorCaptured(false);
  }

  camera = options.camera.value_or(startCamera);
  startCamera = camera;
  scriptedEnd_ = camera.position;
  scriptedYaw_ = camera.yaw;
  scriptedPitch_ = camera.pitch;
  scriptMotion(options, options.frames);

  if (interactive) {
    shaders_.watch();
  }
  addAppCommands(*this);
  game.registerCommands(*this);
  if (shell_) {
    shell_->attach(*this);
    // Capture runs may show it too (their input is off): checks of the UI itself.
    if (interactive || options.showEditor) {
      shell_->setActive(*this, true);
    }
  }
}

void Runner::scriptMotion(const RunOptions &script, int framesLeft) {
  if (script.cameraAngularVelocity) {
    camera.yaw = scriptedAngle(scriptedYaw_, script.cameraAngularVelocity->first, kScriptedStep,
                               framesLeft);
    camera.pitch = scriptedAngle(scriptedPitch_, script.cameraAngularVelocity->second,
                                 kScriptedStep, framesLeft);
  }
  if (script.cameraVelocity) {
    camera.position =
        scriptedPosition(scriptedEnd_, *script.cameraVelocity, kScriptedStep, framesLeft);
  }
}

// Each view starts the way a fresh launch's first frame does.
void Runner::startView() {
  const CaptureView &view = launch_.views[viewIndex_];
  run_ = &view.options.run;
  runGame_ = view.options.game.get();
  renderer.cut();
  latestPasses_.clear();
  putCommandLine(settings, *run_);
  settings.resolve();
  const control::Registry &registry = settings.registry();
  for (const control::Setting &setting : registry.all()) {
    // launchSettings_ is a RendererSettings: compare only its own fields.
    if (setting.spec.phase != control::Phase::Live &&
        setting.owner == typeid(RendererSettings) &&
        setting.get(&launchSettings_) != registry.get(setting)) {
      throw std::runtime_error("view " + view.name + ": " + std::string(setting.spec.key) +
                               " needs a reload: give it to the launch, not to a view");
    }
  }
  clock = {run_->gameTime, run_->freezeTime, run_->timeScale};
  game.startView(*this, *runGame_);
  applySettings();
  camera = run_->camera.value_or(startCamera);
  scriptedEnd_ = camera.position;
  scriptedYaw_ = camera.yaw;
  scriptedPitch_ = camera.pitch;
  scriptMotion(*run_, run_->frames);
  renderer.setDebugView(run_->debugView);
  renderer.setFoliageRoughnessFloor(run_->foliageRoughnessFloor);
  renderer.setFoliageSpecularAa(run_->foliageSpecularAa);
  renderer.setVoxelSelfShadow(run_->voxelSelfShadow);
  if (filterPickPending_) {
    renderer.keepDebugTargets(false);
  }
  filterStep_ = 0;
  filterPickPending_ = false;
  filterPick_.reset();
  renderer.setDebugFilter({});
  viewStart_ = totalFrames_;
  renderer.resetVisibilityResolveStats();
  std::printf("View %zu/%zu: %s\n", viewIndex_ + 1, launch_.views.size(), view.name.c_str());
  std::fflush(stdout);
}

void Runner::startFilter(int step) {
  filterStep_ = step;
  if (step == 1 || !filterPick_) {
    renderer.keepDebugTargets(true);
    filterPickPending_ = true;
  } else {
    applyFilter(renderer, step, filterPick_);
  }
}

void Runner::measureFrame(WallClock::time_point now, float frameMs) {
  if (totalFrames_ == 0) { // the first frame's time is loading
    return;
  }
  perf_.addFrame(frameMs, renderer);
  if (shell_) {
    shell_->addFrame(frameMs);
  }
  // Measure after pipelines and exposure have settled.
  constexpr float kMostFilmFps = 130.0f;
  if (!options.filmPath.empty()) {
    if (totalFrames_ == 1) {
      renderer.prepareFilm(static_cast<size_t>(options.filmSeconds * kMostFilmFps));
    }
    const float t = std::chrono::duration<float>(now - benchmarkStart_).count();
    renderer.setFilming(perf_.recording() && t >= options.filmFrom && t < options.filmFrom + options.filmSeconds);
  }
  if (benchmark() && !perf_.recording() && totalFrames_ == kBenchmarkWarmupFrames) {
    perf_.startRecording();
    benchmarkStart_ = now;
  } else if (benchmark() && perf_.recording() &&
             std::chrono::duration<float>(now - benchmarkStart_).count() >=
                 options.benchmarkSeconds) {
    benchmarkWritten_ = perf_.stopRecording(options.benchmarkPath);
    benchmarkDone_ = true;
  }
}

void Runner::handleInput(float deltaSeconds) {
  const bool typing = ImGui::GetIO().WantTextInput;
  const auto hotkey = [&](Key key) { return pressed(key) && !typing; };

  if (hotkey(Key::F1) && shell_) {
    shell_->setActive(*this, !shell_->active());
    if (shell_->active()) {
      inspectorOpen_ = false; // the editor's Settings panel takes over
      window.setCursorCaptured(false);
    } else {
      panelOpen_ = game.panelOpen() || nrPanel_.visible();
      window.setCursorCaptured(!panelOpen_);
    }
  }
  if (!typing) {
    game.handleKeys(*this);
    nrPanel_.handleToggle(window);
  }
  if (hotkey(Key::F2)) {
    if (shellActive()) {
      shell_->toggleSettings();
    } else {
      inspectorOpen_ = !inspectorOpen_;
    }
  }
  if (shellActive()) {
    shell_->updateInput(*this);
    panelOpen_ = true;
  } else if (const bool open = game.panelOpen() || nrPanel_.visible() || inspectorOpen_;
             open != panelOpen_) {
    panelOpen_ = open;
    window.setCursorCaptured(!open);
  }
  const bool flying = shellActive() ? shell_->flying() : !panelOpen_;
  perf_.handleKeys(window);
  if (pressed(Key::F) && flying) {
    walking = !walking;
  }
  if (pressed(Key::E) && flying) {
    commands.run("push");
  }
  if (hotkey(Key::F5)) {
    const DebugView next =
        DebugView((uint32_t(renderer.debugView()) + 1) % uint32_t(DebugView::Count));
    renderer.setDebugView(next);
    std::printf("Debug view: %s\n", debugViewName(next));
  }
  if (hotkey(Key::F6)) {
    reportRequested_ = true;
  }
  if (hotkey(Key::F7)) {
    clock.frozen = !clock.frozen;
    std::printf("Time: %s\n", clock.frozen ? "frozen" : "running");
  }
  if (hotkey(Key::F8)) {
    startFilter((filterStep_ + 1) % int(std::size(kFilterSteps)));
  }
  if (hotkey(Key::F9)) {
    commands.run(renderer.settings().pathTracing ? "set renderer.path-tracing=off"
                                                 : "set renderer.path-tracing=on");
  }
  if (flying) {
    onFoot_ = steerCamera(camera, window, deltaSeconds, walking && live_, shellActive() ? shell_->flySpeed() : 1.0f);
  } else if (walking && live_) {
    onFoot_ = World::Walking{}; // stands
  }
}

void Runner::requestCaptures(int runFrame) {
  if (options.capturePath &&
      totalFrames_ == options.frames + static_cast<int>(options.referenceSamples)) {
    renderer.requestCapture(*options.capturePath);
    if (options.albedoCapturePath) {
      renderer.requestCapture(*options.albedoCapturePath, CaptureSource::DiffuseAlbedo);
    }
    if (options.guidesCapturePrefix) {
      const std::string &prefix = *options.guidesCapturePrefix;
      renderer.requestCapture(prefix + "-diffuse.pfm", CaptureSource::DiffuseAlbedo);
      renderer.requestCapture(prefix + "-motion.pfm", CaptureSource::Motion);
      renderer.requestCapture(prefix + "-specular.pfm", CaptureSource::SpecularAlbedo);
      renderer.requestCapture(prefix + "-normal.pfm", CaptureSource::NormalRoughness);
      renderer.requestCapture(prefix + "-sun.pfm", CaptureSource::SunLight);
    }
  } else if (options.captureSequence > 0 && totalFrames_ % options.captureSequence == 0) {
    char suffix[24];
    std::snprintf(suffix, sizeof(suffix), "_%03d.png",
                  totalFrames_ / options.captureSequence - 1);
    std::filesystem::path path = *options.capturePath;
    renderer.requestCapture(path.replace_filename(path.stem().string() + suffix));
  } else if (!launch_.views.empty() && runFrame == run_->frames) {
    const std::string &name = launch_.views[viewIndex_].name;
    renderer.requestCapture(options.captureViewsDir /
                            (name.ends_with(".pfm") ? name : name + ".png"));
    if (options.captureSurfaces) {
      renderer.requestCapture(options.captureViewsDir / (name + "-depth.pfm"), CaptureSource::Depth);
      renderer.requestCapture(options.captureViewsDir / (name + "-normal.pfm"), CaptureSource::NormalRoughness);
      renderer.requestCapture(options.captureViewsDir / (name + "-diffuse.pfm"), CaptureSource::DiffuseAlbedo);
    }
    if (options.captureRecords) {
      renderer.requestRecords(options.captureViewsDir / (name + "-records.txt"));
    }
  }
}

// The pixel the report picks: the render's centre.
void Runner::drawCrosshair() {
  const ImVec2 size = ImGui::GetIO().DisplaySize;
  const ImVec2 c(std::floor(size.x * 0.5f) + 0.5f, std::floor(size.y * 0.5f) + 0.5f);
  ImDrawList *draw = ImGui::GetForegroundDrawList();
  for (const auto &[dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
    draw->AddLine(ImVec2(c.x + dx * 4.0f, c.y + dy * 4.0f),
                  ImVec2(c.x + dx * 14.0f, c.y + dy * 14.0f), IM_COL32(255, 0, 255, 255), 1.0f);
  }
}

void Runner::drawInspector() {
  const control::InspectorResult edit = inspector_.draw(settings, &inspectorOpen_);
  settingsDirty_ = settingsDirty_ || edit.changed;
  for (const std::string &command : edit.commands) {
    std::printf("%s\n", command.c_str());
  }
  if (!edit.commands.empty()) {
    std::fflush(stdout);
  }
  if (edit.restart) {
    requestRestart();
  }
}

void Runner::drawOverlay() {
  const bool crosshair = renderer.debugView() != DebugView::None;
  if (!panelOpen_ && !perf_.visible() && !crosshair && !shellActive()) {
    return;
  }
  renderer.beginOverlay();
  if (shellActive()) {
    shell_->draw(*this);
  }
  if (crosshair) {
    drawCrosshair();
  }
  if (game.panelOpen()) {
    game.drawPanels(*this);
  }
  if (nrPanel_.visible()) {
    nrPanel_.draw();
  }
  if (inspectorOpen_ && !shellActive()) {
    drawInspector();
  }
  if (perf_.visible()) {
    perf_.draw(panelOpen_);
  }
}

// What waits for the frame's draw: the report, a selection, a filter's pick
// and the end of a capture view.
void Runner::afterDraw(int runFrame) {
  if (report_.pending()) {
    std::vector<std::string> live; // so the repro line shows the same settings
    const control::Registry &registry = settings.registry();
    for (const auto &[key, entry] : settings.entries(control::Layer::Live)) {
      live.push_back("--set");
      live.push_back(key + "=" + registry.format(*registry.find(key), entry.value));
    }
    report_.finish(renderer, game,
                   {camera, clock.seconds, interactive ? 120 : runFrame, clock.scale,
                    clock.frozen, renderer.debugFilter(), std::move(live)});
  }
  if (selection_) {
    const auto [x, y] = *selection_;
    selection_.reset();
    const std::optional<PixelPick> pick = renderer.pick(x, y);
    if (!filterPickPending_) {
      renderer.keepDebugTargets(false);
    }
    if (shell_) {
      shell_->selected(pick, x, y);
    }
  }
  if (filterPickPending_) {
    filterPick_ = renderer.pick(renderer.renderWidth() / 2, renderer.renderHeight() / 2);
    renderer.keepDebugTargets(false);
    filterPickPending_ = false;
    applyFilter(renderer, filterStep_, filterPick_);
  }
  if (!launch_.views.empty() && runFrame == run_->frames) {
    printStats(runFrame, renderer.validationErrorCount() - viewValidationStart_);
    renderer.resetStatistics();
    viewValidationStart_ = renderer.validationErrorCount();
    viewPending_ = ++viewIndex_ < launch_.views.size();
  }
}

void Runner::updateTitle(WallClock::time_point now) {
  ++titleFrames_;
  titleGpuMs_ += renderer.gpuFrameMs();
  if (now - titleStart_ >= std::chrono::seconds(1)) {
    char gpuMs[16];
    std::snprintf(gpuMs, sizeof(gpuMs), "%.2f", titleGpuMs_ / titleFrames_);
    const std::string title =
        title_ + " - " + std::to_string(titleFrames_) + " FPS, GPU " + gpuMs + " ms";
    window.setTitle(title.c_str());
    titleFrames_ = 0;
    titleGpuMs_ = 0.0f;
    titleStart_ = now;
  }
}

int Runner::run() {
  load();
  auto lastFrame = WallClock::now();
  titleStart_ = lastFrame;
  while (keepRunning()) {
    if (viewPending_) {
      startView();
      viewPending_ = false;
    }
    for (const auto &[frame, entry] : options.setAt) {
      if (frame == totalFrames_) {
        settings.putText(control::Layer::Live, entry.key, entry.text, "--set-at");
        settingsDirty_ = true;
        std::printf("set %s=%s (after frame %d)\n", entry.key.c_str(), entry.text.c_str(), frame);
      }
    }
    if (settingsDirty_) {
      applySettings();
      settingsDirty_ = false;
    }
    swapShaders();
    const auto now = WallClock::now();
    const float frameMs = std::chrono::duration<float, std::milli>(now - lastFrame).count();
    // Clamped so a long stall (loading, dragging the window) doesn't
    // teleport the camera.
    const float deltaSeconds =
        std::min(std::chrono::duration<float>(now - lastFrame).count(), 0.1f);
    lastFrame = now;

    window.pollEvents();
    // Never while a text field or popup has the keys: Esc there only leaves
    // the field.
    if (pressed(Key::Escape) && !ImGui::GetIO().WantTextInput &&
        !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
      window.close();
    }
    measureFrame(now, frameMs);
    onFoot_.reset();
    if (interactive) {
      handleInput(deltaSeconds);
    }
    if (benchmark() && !options.route.empty()) {
      const float t = perf_.recording()
                          ? std::chrono::duration<float>(now - benchmarkStart_).count()
                          : 0.0f;
      const CameraPose pose = routePose(options.route, t);
      if (options.onFoot && live_ && perf_.recording()) {
        // Towards where the route is, no faster than one runs: what stands in the way is walked around or climbed, not passed.
        const Vec3 off{pose.position.x - camera.position.x, 0.0f, pose.position.z - camera.position.z};
        const float far = length(off);
        onFoot_ = World::Walking{far > 1e-4f ? off * (std::min(far / std::max(deltaSeconds, 1e-3f), kWalkSprintSpeed * 1.2f) / far) : Vec3{}};
      } else {
        camera.position = pose.position;
        if (options.onFoot && live_) {
          onFoot_ = World::Walking{};
        }
      }
      camera.yaw = pose.yaw;
      camera.pitch = pose.pitch;
    }
    const float runSeconds = !benchmark() ? static_cast<float>(totalFrames_) * kScriptedStep : perf_.recording() ? std::chrono::duration<float>(now - benchmarkStart_).count() : -1.0f;
    for (; ranAt_ < options.runAt.size() && runSeconds >= options.runAt[ranAt_].first; ++ranAt_) {
      const auto result = commands.run(options.runAt[ranAt_].second);
      std::printf("%.2f s: %s: %s\n", static_cast<double>(runSeconds), options.runAt[ranAt_].second.c_str(), result.message.c_str());
    }
    ++totalFrames_;
    const int runFrame = totalFrames_ - viewStart_;
    scriptMotion(*run_,
                 launch_.views.empty() ? options.frames - totalFrames_ : run_->frames - runFrame);
    if (options.referenceSamples > 0 && totalFrames_ == options.frames + 1) {
      renderer.beginReference(options.referenceMode);
      referenceStart_ = WallClock::now();
    }
    requestCaptures(runFrame);
    if (run_->filterAt > 0 && runFrame == run_->filterAt) {
      startFilter(run_->filterStep);
    }
    if (reportRequested_ || (options.reportAt > 0 && totalFrames_ == options.reportAt)) {
      report_.begin(renderer);
      reportRequested_ = false;
    }
    drawOverlay();
    // Game time (wind, clouds, weather) stands still while the reference accumulates.
    const float frameSeconds = interactive || benchmark() ? deltaSeconds
                               : runFrame > run_->frames  ? 0.0f
                                                          : kScriptedStep;
    if (!clock.frozen) {
      clock.seconds += static_cast<double>(frameSeconds) * clock.scale;
    }
    if (live_) {
      live_->update(camera, clock.frozen ? 0.0f : frameSeconds * clock.scale, interactive || benchmark() ? deltaSeconds : frameSeconds, onFoot_);
      live_->show(renderer, camera);
    }
    game.update(*this);
    int width = 0, height = 0;
    window.framebufferSize(width, height);
    camera.fovY = verticalFov(game.horizontalFovDegrees() * (std::numbers::pi_v<float> / 180.0f),
                              static_cast<float>(width) / static_cast<float>(height));
    noteForCrash(CrashNote::Frame, "%d, %.1f s into the world", totalFrames_, clock.seconds);
    noteForCrash(CrashNote::View, "--camera %.3f %.3f %.3f %.4f %.4f", static_cast<double>(camera.position.x), static_cast<double>(camera.position.y),
                 static_cast<double>(camera.position.z), static_cast<double>(camera.yaw), static_cast<double>(camera.pitch));
    renderer.draw(camera, game.lighting(), frameSeconds);
    if (!interactive) {
      const std::span<const PassTime> passes = renderer.gpuPassTimes();
      latestPasses_.emplace_back(passes.begin(), passes.end());
      if (latestPasses_.size() > kMeanPasses) {
        latestPasses_.pop_front();
      }
    }
    afterDraw(runFrame);
    updateTitle(now);
  }
  return finish();
}

int Runner::finish() {
  if (perf_.recording()) { // Esc or window close mid-recording
    benchmarkWritten_ =
        perf_.stopRecording(benchmark() ? options.benchmarkPath : std::filesystem::path{});
  }
  if (!options.filmPath.empty() && !renderer.saveFilm(options.filmPath)) {
    std::fprintf(stderr, "Can't write %s\n", options.filmPath.c_str());
  }
  if (options.weatherMapPath) {
    renderer.dumpWeatherMap(*options.weatherMapPath);
  }
  if (options.referenceSamples > 0) {
    std::printf("Reference: %u spp, total %.1f s, noise %.2f%%\n", renderer.referenceSamples(),
                std::chrono::duration<double>(WallClock::now() - referenceStart_).count(),
                100.0 * renderer.referenceNoise());
  }
  if (!interactive && launch_.views.empty()) {
    printStats(totalFrames_, renderer.validationErrorCount());
  }
  return renderer.validationErrorCount() == 0 && benchmarkWritten_ ? 0 : 1;
}

// What a capture run prints at its end (and a --capture-views run per view).
void Runner::printStats(int frameCount, uint32_t validationErrors) {
  renderer.drainStatistics();
  renderer.printAmbient();
  std::printf("sun shadows: %u cascade renders, max %.2f ms, %u strips\n",
              renderer.sunShadowRenderCount(), renderer.sunShadowMaxMs(),
              renderer.sunShadowStripCount());
  const CullDrops drops = renderer.droppedCullEntries();
  std::printf("Rendered %d frames, GPU %.2f ms, %u drawn instances, %u clusters, "
              "%u triangles, %u terrain nodes, cells %u, far cells %u, voxel trees %u (bricks %u, voxels %u), bvh nodes %u, "
              "%u dropped by full "
              "cull lists (most in a frame, cascades included: chunks %u, work items %u, "
              "clusters %u, terrain nodes %u, bvh nodes %u), placed %u, %u validation errors\n",
              frameCount, renderer.gpuFrameMs(), renderer.drawnInstanceCount(),
              renderer.drawnClusterCount(), renderer.drawnTriangleCount(),
              renderer.drawnTerrainNodeCount(), renderer.drawnCellCount(),
              renderer.drawnFarCellCount(), renderer.drawnVoxelTreeCount(),
              renderer.drawnVoxelBrickCount(), renderer.drawnVoxelQuadCount(),
              renderer.visitedBvhNodeCount(), renderer.droppedCullEntryCount(), drops.chunks,
              drops.workItems, drops.clusters, drops.terrainNodes, drops.traversalNodes,
              renderer.placedInstanceCount(),
              validationErrors);
  if (options.giFreshBudget > 0) {
    std::printf("GI fresh budget %u: %u frames over it, %u of them on the half-ray pipeline\n",
                options.giFreshBudget, renderer.giOverBudgetFrames(), renderer.giHalfRayFrames());
  }
  if (renderer.drawnVoxelQuadCount() > 0) {
    std::printf("voxel quads %u: area %.0f px = %.2f x the render's pixels, %.1f%% under 1 px\n",
                renderer.drawnVoxelQuadCount(), renderer.drawnVoxelQuadArea(),
                renderer.drawnVoxelQuadComplexity(),
                100.0 * renderer.drawnSubpixelVoxelQuads() / renderer.drawnVoxelQuadCount());
  }
  if (renderer.retestedBrickBatchCount() > 0 || renderer.droppedBrickRetestCount() > 0) {
    std::printf("voxel brick retests: %u batches in the last frame, most dropped in a frame %u\n",
                renderer.retestedBrickBatchCount(), renderer.droppedBrickRetestCount());
  }
  const Renderer::StreamStats stream = renderer.streamStats();
  std::printf("streamed: %u layers, window %ux%u, ring %u slots, %u live\n", stream.layers,
              stream.window, stream.window, stream.ringInstances, stream.live);
  const Renderer::VisibilityResolveStats resolve = renderer.visibilityResolveStats();
  if (resolve.resolvedPixels > 0) {
    std::printf("resolve: %u pixels, %u clamped > 1e-3 (%.2e; every 16th frame)\n",
                resolve.resolvedPixels, resolve.clampedPixels,
                double(resolve.clampedPixels) / resolve.resolvedPixels);
  }
  // The mean of the latest frames that ran the same passes as the last.
  std::vector<PassTime> means;
  float frames = 0.0f;
  for (const std::vector<PassTime> &passes : latestPasses_) {
    const bool alike = std::equal(passes.begin(), passes.end(), latestPasses_.back().begin(),
                                  latestPasses_.back().end(), [](const PassTime &a, const PassTime &b) {
                                    return std::string_view(a.name) == b.name;
                                  });
    if (!alike) {
      continue;
    }
    means.resize(passes.size(), {"", 0.0f});
    for (size_t i = 0; i < passes.size(); ++i) {
      means[i] = {passes[i].name, means[i].ms + passes[i].ms};
    }
    ++frames;
  }
  std::printf("GPU passes:");
  const char *separator = " ";
  for (const PassTime &pass : means) {
    std::printf("%s%s %.2f", separator, pass.name, pass.ms / frames);
    separator = ", ";
  }
  std::printf("\n");
  if (const LandStats land = renderer.landStats(); land.tiles > 0) {
    std::printf("Land: %u tiles, %.1f M triangles, %.0f MiB (texels %.0f %%, triangles %.0f %%, structures %.0f %% full), %.2f times too coarse at most, all %.2f times coarser\n", land.tiles, static_cast<double>(land.triangles) * 1e-6, land.usedMb, 100 * land.filled[0], 100 * land.filled[1], 100 * land.filled[2], land.worst, land.coarser);
  }
  game.printStats(*this);
  for (const bool cascades : {false, true}) {
    const CullNeed need = renderer.cullNeed(cascades);
    std::printf("cull list need, %s, most in a frame: chunks %u, work items %u, bvh nodes %u, "
                "drawn clusters %u, voxel clusters %u, voxel quads %u, terrain nodes %u, "
                "retest clusters %u; %u dropped\n",
                cascades ? "sun shadow cascades" : "main view", need.chunks, need.workItems,
                need.traversalNodes, need.drawnClusters, need.voxelClusters, need.voxelQuads,
                need.terrainNodes, need.retestClusters, need.dropped);
  }
  const uint32_t cascades =
      (options.cascadeLadder ? kLadderCascades : kQuadCascades).count;
  for (uint32_t i = 0; i < cascades; ++i) {
    const CullNeed need = renderer.cascadeCullNeed(i);
    std::printf("cull list need, cascade %u: chunks %u, work items %u, bvh nodes %u, drawn "
                "clusters %u, voxel clusters %u, voxel quads %u; %u dropped\n",
                i, need.chunks, need.workItems, need.traversalNodes, need.drawnClusters,
                need.voxelClusters, need.voxelQuads, need.dropped);
  }
  std::fflush(stdout);
  if (renderer.droppedCullEntryCount() > 0) {
    std::fprintf(stderr,
                 "WARNING: up to %u entries dropped by full cull lists in a frame (main view "
                 "and sun shadow cascades): the image is incomplete\n",
                 renderer.droppedCullEntryCount());
  }
}

int runOnce(std::span<const std::string> words, Game &game, const AppConfig &config, Shell *shell,
            std::vector<std::string> &restart) {
  // The settings registry (control/settings.h): every setting the migration
  // has reached, so the old flags and --effects keys can find their entries.
  control::Registry registry;
  control::registerRendererSettings(registry);
  game.registerSettings(registry);

  ParsedOptions options;
  try {
    options = parseOptions(words, registry, game, shell != nullptr);
  } catch (const std::runtime_error &error) { // a mistyped flag is not a crash
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
  }
  if (const std::optional<int> code = game.runTool(*options.game)) {
    return *code;
  }

  // The settings stack: the code's defaults, then the project baseline,
  // presets (--settings), the command line (--set and the old flags that are
  // aliases) and live edits (the inspector, --set-at), the last one holding
  // a key winning. It writes into rendererSettings, which reaches the
  // renderer through Runner::applySettings.
  RendererSettings rendererSettings;
  registry.bind(rendererSettings);
  control::Stack settings(registry);
  control::readPreset(settings, control::Layer::Baseline,
                      config.presetDirectory / "baseline.json");
  for (const std::filesystem::path &file : options.run.settingsFiles) {
    control::readPreset(settings, control::Layer::Preset, file);
  }
  putCommandLine(settings, options.run);
  checkSetAt(registry, options.run);
  settings.resolve();
  if (options.run.listSettings) {
    const std::string &format = *options.run.listSettings;
    std::fputs((format == "json"       ? control::listJson(settings)
                : format == "markdown" ? control::listMarkdown(settings)
                                       : control::listText(settings))
                   .c_str(),
               stdout);
    return 0;
  }
  const std::vector<CaptureView> views =
      options.run.captureViewsPath
          ? loadCaptureViews(options.run, words, registry, game, shell != nullptr)
          : std::vector<CaptureView>{};
  if (!views.empty()) {
    std::filesystem::create_directories(options.run.captureViewsDir);
  }
  if (options.run.benchmarkSeconds > 0.0f &&
      !std::ofstream(options.run.benchmarkPath, std::ios::app)) {
    std::fprintf(stderr, "Can't write %s\n", options.run.benchmarkPath.c_str());
    return 1;
  }

  Window window(1280, 720, config.title, options.run.fullscreen);
  const std::unique_ptr<UpscalerProvider> upscaler =
      config.upscaler ? config.upscaler() : nullptr;
  const AaSettings aa{.method = options.run.aa,
                      .mode = options.run.dlssMode.value_or(DlssMode::Dlaa),
                      .preset = options.run.dlssPreset,
                      .denoiserPreset = options.run.denoiserPreset,
                      .rayReconstruction =
                          options.run.aa == AaMethod::Dlss && options.run.rayReconstruction,
                      .renderScale = options.run.renderScale.value_or(1.0f)};
  if (!upscaler && aa.method == AaMethod::Dlss) {
    std::printf("DLSS unavailable: built with MERIDIAN_DLSS=OFF; using TAA\n");
  }
  Renderer renderer(window, upscaler.get(), aa);
  control::Commands commands;
  const Launch launch{words, options, views, rendererSettings};
  Runner runner(launch, window, renderer, settings, commands, game, shell, config, restart);
  return runner.run();
}

} // namespace

void App::select(uint32_t x, uint32_t y) {
  // The id target is kept for the next frame, and picked after its draw.
  renderer.keepDebugTargets(true);
  selection_ = Selection{x, y};
}

int runApp(int argc, char **argv, Game &game, const AppConfig &config, Shell *shell) {
  const std::vector<std::string> words(argv + 1, argv + argc);
  keepLog(stateDirectory());
  std::string said;
  for (const std::string &word : words) {
    said += word + ' ';
  }
  noteForCrash(CrashNote::Program, "%s", said.c_str());
  std::vector<std::string> restart;
  const int code = runOnce(words, game, config, shell, restart);
  if (restart.empty()) {
    return code;
  }
  std::string exe = programPath().string();
  std::printf("Restarting: %s", exe.c_str());
  std::vector<char *> pointers{exe.data()};
  for (std::string &word : restart) {
    std::printf(" %s", word.c_str());
    pointers.push_back(word.data());
  }
  std::printf("\n");
  std::fflush(stdout);
  pointers.push_back(nullptr);
  execv(exe.c_str(), pointers.data());
  std::perror("restart: execv");
  return 1;
}

} // namespace meridian::app
