#pragma once

#include <meridian/renderer/shader_reload.h>

#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace meridian::app {

// Live shader reload: when a file under engine/shaders is saved, compiles the
// shaders that use it (the build's own `shaders` target) and builds their
// pipelines, all on its own thread, while the old ones keep drawing. The app
// swaps them in between two frames when poll says they are ready.
class ShaderWatcher {
public:
  struct Result {
    bool ready = false; // new pipelines wait for Renderer::applyShaders
    std::vector<std::string> log;
  };

  // `build` runs on the watcher's thread after a successful compile.
  explicit ShaderWatcher(std::function<ShaderReload()> build) : build_(std::move(build)) {}

  // Reloads on every save from now on. Without it, only on request().
  void watch() { start(true); }
  void request();
  // The reload that finished since the last call. Never waits.
  std::optional<Result> poll();

private:
  void start(bool watch);
  void run(std::stop_token stop);
  Result reload();

  std::function<ShaderReload()> build_;
  std::mutex mutex_;
  std::condition_variable_any wake_;
  bool watching_ = false;
  bool requested_ = false;
  std::optional<Result> result_;
  std::jthread thread_; // last: stops before the rest goes
};

// What the compiler said, one entry per line, without the build tool's own
// lines and with paths relative to the shader folder.
std::vector<std::string> compilerErrors(const std::string &output);

} // namespace meridian::app
