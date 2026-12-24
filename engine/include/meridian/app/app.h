#pragma once

// The engine's app: one window, one renderer, one game, and the frame loop
// around them. A program is a main() that calls runApp with its Game; the
// editor's also passes a Shell, the interface drawn around the game.

#include <meridian/app/game.h>
#include <meridian/app/run_options.h>
#include <meridian/control/commands.h>
#include <meridian/control/settings.h>
#include <meridian/core/window.h>
#include <meridian/renderer/renderer.h>
#include <meridian/world/world.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

namespace meridian {
class UpscalerProvider; // post/upscaler_vk.h
}

namespace meridian::app {

// The running app as the game and the shell see it.
class App {
public:
  App(const App &) = delete;
  App &operator=(const App &) = delete;

  Window &window;
  Renderer &renderer;
  control::Stack &settings;
  control::Commands &commands;
  Game &game;
  const RunOptions &options; // the launch's
  const std::filesystem::path presetDirectory;
  // False in scripted runs (captures, benchmarks): the mouse and keyboard
  // are ignored so results repeat.
  const bool interactive;

  Camera camera;
  Camera startCamera;
  struct Clock {
    double seconds = 0.0; // game time: wind, clouds, weather
    bool frozen = false;
    float scale = 1.0f; // game seconds per second
  } clock;
  bool walking = false; // the camera follows the ground

  // The settings stack or the game's effects changed: applied before the
  // next frame, because a rebuild must not happen inside an ImGui frame.
  void settingsChanged() { settingsDirty_ = true; }
  // Picks what a render pixel shows after the next draw; the shell gets it.
  void select(uint32_t x, uint32_t y);
  void requestReport() { reportRequested_ = true; }
  // Shuts down and starts again with every live edit and staged setting.
  virtual void requestRestart() = 0;
  // What moves in the place; none where nothing can, or until it is made.
  virtual World *world() = 0;
  // Compiles and swaps in every changed shader (interactive runs do it on
  // each save); the result goes to the log a moment later.
  virtual void reloadShaders() = 0;

protected:
  App(Window &w, Renderer &r, control::Stack &s, control::Commands &c, Game &g,
      const RunOptions &o, std::filesystem::path presets, bool isInteractive)
      : window(w), renderer(r), settings(s), commands(c), game(g), options(o),
        presetDirectory(std::move(presets)), interactive(isInteractive) {}
  ~App() = default;

  struct Selection {
    uint32_t x = 0, y = 0;
  };
  std::optional<Selection> selection_;
  bool settingsDirty_ = false;
  bool reportRequested_ = false;
};

// An interface around the game (the editor, editor/editor_shell.h).
class Shell {
public:
  virtual ~Shell() = default;
  // After the world has loaded and every command is registered.
  virtual void attach(App &app) = 0;
  // Shown, or hidden so that the game plays as in its own program (F1).
  virtual bool active() const = 0;
  virtual void setActive(App &app, bool active) = 0;
  // Once per frame while active in interactive runs: whether the mouse flies
  // the camera, and how fast.
  virtual void updateInput(App &app) = 0;
  virtual bool flying() const = 0;
  virtual float flySpeed() const = 0;
  virtual void toggleSettings() = 0;
  virtual void addFrame(float frameMs) = 0;
  // Shows a line of the app's own (a shader reload), and prints it.
  virtual void log(const std::string &line) = 0;
  // Between Renderer::beginOverlay and Renderer::draw.
  virtual void draw(App &app) = 0;
  // What App::select picked.
  virtual void selected(const std::optional<PixelPick> &pick, uint32_t x, uint32_t y) = 0;
};

struct AppConfig {
  const char *title = "Meridian";
  // Holds baseline.json, the project's settings; saved presets go here.
  std::filesystem::path presetDirectory;
  // Makes the DLSS backend once the window exists; empty in builds without it.
  std::function<std::unique_ptr<UpscalerProvider>()> upscaler;
};

// Runs the game until its window closes or its scripted run ends, and
// returns the program's exit code. A restart replaces the process.
int runApp(int argc, char **argv, Game &game, const AppConfig &config, Shell *shell = nullptr);

} // namespace meridian::app
