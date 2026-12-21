#pragma once

#include <meridian/app/game.h>
#include <meridian/core/camera.h>
#include <meridian/renderer/renderer.h>

#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace meridian::app {

// The report key (F6, or --report-at N in a capture run): freezes the
// moment into ~/meridian-reports/<local date-time>/ (cli.md "Report").
struct ReportState {
  Camera camera;
  double gameSeconds = 0.0;
  // What a --capture run of the repro line steps before its capture, so its
  // game time can be matched.
  int reproFrames = 0;
  float timeScale = 1.0f;
  // F7's freeze: the repro line keeps the clock at gameSeconds.
  bool timeFrozen = false;
  // F8's solo/hide in effect (in the shot; repro.txt doesn't redo it).
  DebugFilter filter;
  // The live settings edits (the inspector, the console) as --set pairs:
  // repro.txt's launch line carries them.
  std::vector<std::string> liveSettings;
};

class Report {
public:
  // The launch's words, without the program's name; repro.txt keeps every
  // flag that affects the image.
  Report(std::span<const std::string> words, std::span<const ViewOption> gameViewOptions);

  // Before the frame's draw: makes the bundle directory, keeps the id
  // targets, turns any debug view off for the shot and requests it.
  void begin(Renderer &renderer);
  // After that draw: pixel.json at the crosshair, every view, repro.txt;
  // restores the debug view. Prints the bundle's path.
  void finish(Renderer &renderer, const Game &game, const ReportState &state);
  bool pending() const { return !directory_.empty(); }

private:
  std::filesystem::path executable_;
  std::vector<std::string> keptArgs_;
  // The kept options a --capture-views line can carry.
  std::vector<std::string> viewArgs_;
  std::filesystem::path directory_;
  DebugView restoreView_ = DebugView::None;
};

} // namespace meridian::app
