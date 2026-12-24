#pragma once

// The engine's half of the command line: the camera, the renderer, scripted
// runs, captures and the settings. The game parses its own flags
// (Game::parseOption). docs/reference/cli.md documents them all.

#include <meridian/app/arguments.h>
#include <meridian/app/game.h>
#include <meridian/control/settings.h>
#include <meridian/core/camera.h>
#include <meridian/core/camera_route.h>
#include <meridian/debug/debug_view.h>
#include <meridian/renderer/renderer.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace meridian::app {

// --voxel-crown-light on: the leaf voxels' sun self-shadow strength, judged on whole
// frames under --look clearings (decisions.md "Voxel crown light").
constexpr float kVoxelCrownLightSelfShadow = 0.5f;

// One registered setting given on the command line: --set KEY=VALUE, or an
// old flag or --effects key that is now an alias for a registry entry.
struct CliSetting {
  std::string key;
  std::string text;
  std::string origin; // the flag, for error messages and the inspector
};

struct RunOptions {
  std::optional<Camera> camera;
  bool overlayPerf = false;
  bool overlayNr = false;
  bool overlaySettings = false;
  // --overlay NAME for a panel of the game's.
  std::string overlayGame;
  // --editor: shows the editor in a scripted run too (it always opens in an
  // interactive one).
  bool showEditor = false;
  // --editor-command LINE (repeatable): console lines run when the editor
  // opens (checks of the editor in capture runs).
  std::vector<std::string> editorCommands;
  // Timed run with real frame times and no input; the CSV goes to benchmarkPath.
  float benchmarkSeconds = 0.0f;
  std::filesystem::path benchmarkPath;
  // --route FILE: the benchmark's camera follows these keys (camera_route.h).
  std::vector<CameraKey> route;
  bool onFoot = false; // --on-foot on: it walks there, on the ground, around and over what is in the way
  // --film FROM SECONDS FILE: that part of the benchmark is kept as pictures (saveFilm).
  float filmFrom = 0.0f, filmSeconds = 0.0f;
  std::filesystem::path filmPath;
  // Scripted runs move the camera at this velocity (m/s), ending at --camera.
  std::optional<Vec3> cameraVelocity;
  std::optional<std::pair<float, float>> cameraAngularVelocity;
  // Also saves <capture stem>_NNN.png every this many frames (sequences).
  int captureSequence = 0;
  std::optional<std::filesystem::path> capturePath;
  // The linear diffuse albedo of the --capture frame (.pfm), for the albedo audit.
  std::optional<std::filesystem::path> albedoCapturePath;
  std::optional<std::string> guidesCapturePrefix;
  bool captureSurfaces = false; // with every view: how far, which way and what colour it is
  bool captureRecords = false;  // with every view: what the traced scene holds, as text
  // --reference: path traced samples per pixel after the --frames warm-up.
  uint32_t referenceSamples = 0;
  ReferenceMode referenceMode = ReferenceMode::Radiance;
  bool voxelFarShadows = true;
  GiMode gi = GiMode::Probes;
  // Fresh GI probes per frame before the periodic share waits; 0: no budget.
  uint32_t giFreshBudget = 0;
  // Trees past the mid switch as prototype voxels; off keeps their clusters (A/B).
  VoxelLod voxelLod = VoxelLod::On;
  // Instances nearer than this keep their triangles in the main view.
  float voxelNear = 0.0f;
  VoxelCoverage voxelCoverage = VoxelCoverage::AreaPixelPhase;
  Renderer::FoliageSpecularAa foliageSpecularAa = Renderer::FoliageSpecularAa::On;
  Renderer::LeafLight leafLight = Renderer::LeafLight::GiWeighted;
  Renderer::CrownFill crownFill = Renderer::CrownFill::On;
  float foliageRoughnessFloor = 0.0f;
  bool shadeLight = false;
  float voxelSelfShadow = 0.0f;
  bool cascadeLadder = false;
  float voxelFine = 0.0f;
  Renderer::VoxelLeafAmbient voxelLeafAmbient = Renderer::VoxelLeafAmbient::Cooked;
  bool occlusion = true;
  bool shadowRefresh = false;
  bool shadowScroll = false;
  // Raster cascades; rt (one TLAS ray per pixel) is an A/B.
  ShadowMode shadows = ShadowMode::Raster;
  // Builds what rays trace, so path tracing can be switched on later.
  bool rayTracing = false;
  // Largest simplification error on screen in pixels (0: full detail).
  float lodError = 1.0f;
  // DLSS where supported, else native TAA (decisions.md).
  AaMethod aa = AaMethod::Dlss;
  // Unset: DLAA (RR DLAA costs 4.7 ms at 1440p; optimised from the most
  // demanding configuration down, decisions.md).
  std::optional<DlssMode> dlssMode;
  char dlssPreset = 0; // 0: the DLSS module's per-mode default
  char denoiserPreset = 0; // Ray Reconstruction's; 0: the DLSS module's own
  // Ray Reconstruction under DLSS, an A/B option; Super Resolution DLAA
  // is the default (decisions.md).
  bool rayReconstruction = false;
  // TAA's render size over display size, in (0, 1].
  std::optional<float> renderScale;
  // Fullscreen by default: consistent size for GPU timings, and the way the
  // game is played.
  bool fullscreen = true;
  // Frames to render before exiting; 0 runs until the window closes.
  int frames = 0;
  // Game seconds per real second (time-lapse).
  float timeScale = 1.0f;
  bool clouds = true;
  // Saves the weather map after the last frame (debug).
  std::optional<std::filesystem::path> weatherMapPath;
  DebugView debugView = DebugView::None;
  // Writes a report bundle at this frame (0: never), as the report key does.
  int reportAt = 0;
  // Game seconds before the first frame (a report's repro line sets it).
  double gameTime = 0.0;
  // The game clock stands still (F7 toggles it).
  bool freezeTime = false;
  // Solo/hide step (1-4, kFilterSteps) applied to the crosshair's pick after
  // this frame (0: never), as F8 does.
  int filterStep = 0;
  int filterAt = 0;
  // --capture-views FILE DIR: one launch renders every view of FILE to
  // DIR/<name>.png (loadCaptureViews).
  std::optional<std::filesystem::path> captureViewsPath;
  std::filesystem::path captureViewsDir;
  // Registered settings from the command line, in order (later wins): --set
  // KEY=VALUE, and the old flags and --effects keys that are aliases for
  // registry entries (--cascade-blend, --sky-reflection, --visibility,
  // --forest-patches; cloud-base-light, voxel-brick-hiz).
  std::vector<CliSetting> settings;
  // --settings FILE (repeatable, later wins): preset files (control/json_io.h).
  std::vector<std::filesystem::path> settingsFiles;
  // --list-settings [text|json|markdown]: print every setting and exit.
  std::optional<std::string> listSettings;
  // --set-at FRAME KEY=VALUE: a live edit after that frame, as the
  // inspector makes one (tests of live and rebuild changes in capture runs).
  std::vector<std::pair<int, CliSetting>> setAt;
  // --run-at SECONDS COMMAND: a command of the console, so long into the run (a benchmark's, or 60
  // frames a second).
  std::vector<std::pair<float, std::string>> runAt;
};

// F8's cycle after off; --debug-filter's names.
struct FilterStep {
  const char *name;
  DebugFilterMode mode;
  bool material;
};
inline constexpr FilterStep kFilterSteps[] = {
    {"off", DebugFilterMode::None, false},
    {"solo-instance", DebugFilterMode::Solo, false},
    {"solo-material", DebugFilterMode::Solo, true},
    {"hide-instance", DebugFilterMode::Hide, false},
    {"hide-material", DebugFilterMode::Hide, true}};

struct ParsedOptions {
  RunOptions run;
  std::unique_ptr<GameOptions> game;
};

// `words` is the command line without the program's name. Throws
// std::runtime_error on an unknown flag, a bad value or flags that exclude
// each other. hasEditor: whether this program takes the editor's flags.
ParsedOptions parseOptions(std::span<const std::string> words, const control::Registry &registry,
                           const Game &game, bool hasEditor);

struct CaptureView {
  std::string name;
  ParsedOptions options;
};

// --capture-views: one view per line, a name, then view options; the
// launch's own flags are every view's defaults. Blank lines, # comments and
// the command lines of report bundles' repro.txt (flock ...) are skipped, so
// bundles concatenate straight into a list.
std::vector<CaptureView> loadCaptureViews(const RunOptions &launch,
                                          std::span<const std::string> words,
                                          const control::Registry &registry, const Game &game,
                                          bool hasEditor);

// The command line of a restart ("Restart with these settings", the restart
// command): the launch's, without the one-shot --editor-command and --set-at
// (they would redo themselves over the edits), then every live edit and
// staged load-phase change as --set (later flags win), and the camera.
std::vector<std::string> restartArguments(std::span<const std::string> words,
                                          const control::Stack &settings, const Camera &camera);

} // namespace meridian::app
