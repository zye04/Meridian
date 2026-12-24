#pragma once

// What a game gives the engine. The engine's app (app.h) owns the window,
// the renderer, the settings, the camera, the clock and the frame loop; the
// game builds its world, says how it is lit and steps it. The same Game runs
// in the game's own program and inside the editor.

#include <meridian/app/arguments.h>
#include <meridian/control/settings.h>
#include <meridian/core/camera.h>
#include <meridian/renderer/renderer.h>

#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace meridian::app {

class App;
struct RunOptions;

// The game's own command-line options: a game derives its struct from this.
struct GameOptions {
  virtual ~GameOptions() = default;
};

// A game option that a --capture-views line may set too: it changes what is
// drawn without a reload.
struct ViewOption {
  std::string_view name;
  int values = 1;
  // writeLook gives it, so a report's repro line drops the launch's.
  bool fromLook = false;
};

class Game {
public:
  virtual ~Game() = default;

  // ---- Command line and settings, before anything loads ----
  virtual void registerSettings(control::Registry &) {}
  virtual std::unique_ptr<GameOptions> makeOptions() const = 0;
  // Takes args.flag() and its values when it is one of the game's. A flag
  // that stands for several (a named look) may set run options too.
  virtual bool parseOption(Arguments &args, const control::Registry &registry,
                           GameOptions &options, RunOptions &run) const = 0;
  // The game's flags, for the "unknown option" message.
  virtual std::string_view optionHelp() const { return {}; }
  virtual std::span<const ViewOption> viewOptions() const { return {}; }
  // A run that only computes something and draws nothing: its exit code.
  virtual std::optional<int> runTool(const GameOptions &) { return std::nullopt; }

  // ---- The world ----
  // Builds the world into app.renderer. Returns where the camera starts.
  virtual Camera load(App &app, const GameOptions &options) = 0;
  // Puts the look and the weather at the start of a run, or of one
  // --capture-views view. After load.
  virtual void startView(App &app, const GameOptions &options) = 0;
  // Once per frame before the draw, with app.clock already stepped.
  virtual void update(App &app) = 0;
  virtual const Lighting &lighting() const = 0;
  virtual float horizontalFovDegrees() const { return 70.0f; }
  // The effects under the settings registry's, for those not in it yet.
  virtual Effects effects() const { return {}; }
  // The land a walking camera follows, or none.
  virtual std::shared_ptr<const Land> land() const { return nullptr; }

  // ---- Around the frame ----
  virtual void registerCommands(App &) {}
  // The game's own panels (--overlay NAME and its keys), drawn over the view
  // in the game and in the editor alike.
  virtual bool hasPanel(std::string_view) const { return false; }
  virtual void openPanel(std::string_view) {}
  virtual bool panelOpen() const { return false; }
  virtual void handleKeys(App &) {}
  virtual void drawPanels(App &) {}
  // Lines a capture run prints with its statistics.
  virtual void printStats(const App &) const {}
  // Writes the current look into a report's directory; returns the flags
  // that load it back.
  virtual std::vector<std::string> writeLook(const std::filesystem::path &) const { return {}; }
};

} // namespace meridian::app
