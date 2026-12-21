#pragma once

// The engine's editor panels. Each draws its contents into a window the
// editor shell owns (editor.h).

#include <meridian/control/commands.h>
#include <meridian/debug/debug_view.h>
#include <meridian/renderer/renderer.h>

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace meridian::editor {

// A log and a command line over control::Commands: the same commands a
// script or an agent sends. Up/Down walk the history; every line run and its
// result also go to stdout, so a session can be replayed from the terminal.
class Console {
public:
  explicit Console(control::Commands &commands) : commands_(commands) {}
  void log(std::string_view text, bool error = false);
  // Runs a command line as if typed, and logs it with its result.
  control::Result run(std::string_view line);
  void draw();

private:
  struct Line {
    std::string text;
    int kind; // 0 command, 1 result, 2 error
  };
  void add(std::string_view text, int kind);

  control::Commands &commands_;
  std::vector<Line> lines_;
  std::vector<std::string> history_;
  int historyPos_ = -1;
  char input_[512] = {};
  bool scrollToBottom_ = false;
  bool focusInput_ = false;
};

// Frame and GPU timing with the per-pass split, and what the frame drew.
class StatsPanel {
public:
  // Once per frame with the previous frame's wall time.
  void addFrame(float frameMs);
  void draw(const Renderer &renderer);

private:
  std::array<float, 240> frames_{};
  size_t next_ = 0;
  size_t count_ = 0;
};

// Debug views, and the selection: the mesh, material and lighting at a
// clicked pixel (Renderer::pick), with solo/hide of its instance or
// material.
class DebugPanel {
public:
  // Runs the panel's actions as command lines ("debug-view lod", "filter
  // solo instance 12", "filter clear"), so they log and replay like typed
  // ones. Without it the panel calls the renderer directly.
  void setRun(std::function<void(const std::string &)> run) { run_ = std::move(run); }
  void draw(Renderer &renderer);
  void select(std::optional<PixelPick> pick) { selection_ = std::move(pick); }
  const std::optional<PixelPick> &selection() const { return selection_; }

private:
  std::optional<PixelPick> selection_;
  std::function<void(const std::string &)> run_;
};

} // namespace meridian::editor
