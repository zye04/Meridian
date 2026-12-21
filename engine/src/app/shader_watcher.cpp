#include "shader_watcher.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <sstream>
#include <sys/wait.h>
#include <utility>

namespace meridian::app {

namespace {

using namespace std::chrono_literals;

// Changes whenever a shader is saved, added or removed.
size_t fingerprint() {
  size_t sum = 0;
  std::error_code error; // an editor may be replacing a file right now
  for (auto it = std::filesystem::recursive_directory_iterator(MERIDIAN_SHADER_SOURCE_DIR, error);
       !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
    const std::string extension = it->path().extension().string();
    if (extension != ".glsl" && extension != ".comp" && extension != ".frag" &&
        extension != ".vert" && extension != ".mesh") {
      continue; // swap and backup files
    }
    std::error_code gone;
    const auto time = it->last_write_time(gone).time_since_epoch().count();
    sum += std::hash<std::string>{}(it->path().string()) ^ (size_t(time) * 0x9e3779b97f4a7c15ull);
  }
  return sum;
}

// The command's exit code and everything it printed.
std::pair<int, std::string> runCommand(const std::string &command) {
  FILE *pipe = popen((command + " 2>&1").c_str(), "r");
  if (!pipe) {
    return {-1, "cannot run " + command};
  }
  std::string output;
  char buffer[4096];
  while (const size_t count = std::fread(buffer, 1, sizeof(buffer), pipe)) {
    output.append(buffer, count);
  }
  const int status = pclose(pipe);
  return {WIFEXITED(status) ? WEXITSTATUS(status) : -1, output};
}

} // namespace

std::vector<std::string> compilerErrors(const std::string &output) {
  std::vector<std::string> errors;
  std::istringstream lines(output);
  for (std::string line; std::getline(lines, line);) {
    const size_t at = line.find(": error:");
    if (at == std::string::npos) {
      continue;
    }
    const std::string root = std::string(MERIDIAN_SHADER_SOURCE_DIR) + "/";
    if (line.starts_with(root)) {
      line.erase(0, root.size());
    }
    if (std::find(errors.begin(), errors.end(), line) == errors.end()) {
      errors.push_back(line); // one per variant that uses the file otherwise
    }
  }
  return errors;
}

void ShaderWatcher::start(bool watch) {
  {
    const std::lock_guard lock(mutex_);
    watching_ = watching_ || watch;
  }
  if (!thread_.joinable()) {
    thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
  }
}

void ShaderWatcher::request() {
  {
    const std::lock_guard lock(mutex_);
    requested_ = true;
  }
  start(false);
  wake_.notify_all();
}

std::optional<ShaderWatcher::Result> ShaderWatcher::poll() {
  const std::unique_lock lock(mutex_, std::try_to_lock);
  return lock ? std::exchange(result_, std::nullopt) : std::nullopt;
}

void ShaderWatcher::run(std::stop_token stop) {
  size_t built = fingerprint();
  size_t last = built;
  while (!stop.stop_requested()) {
    bool requested;
    {
      std::unique_lock lock(mutex_);
      wake_.wait_for(lock, stop, 200ms, [this] { return requested_; });
      // The last reload's pipelines are not swapped in yet: building again
      // would drop them.
      if (stop.stop_requested() || result_) {
        continue;
      }
      requested = std::exchange(requested_, false);
      if (!requested && !watching_) {
        continue;
      }
    }
    const size_t now = fingerprint();
    // Reload once a save has settled for a tick (editors write in steps,
    // agents save several files at once).
    if (!requested && (now == built || now != last)) {
      last = now;
      continue;
    }
    built = last = now;
    Result result = reload();
    const std::lock_guard lock(mutex_);
    result_ = std::move(result);
  }
}

ShaderWatcher::Result ShaderWatcher::reload() {
  const auto start = std::chrono::steady_clock::now();
  const auto [code, output] = runCommand("'" MERIDIAN_CMAKE "' --build '" MERIDIAN_BUILD_DIR
                                         "' --target shaders --parallel 8");
  Result result;
  if (code != 0) {
    result.log = compilerErrors(output);
    if (result.log.empty()) {
      result.log.push_back(output);
    }
    result.log.insert(result.log.begin(), "shaders: compile failed, the old ones keep running");
    return result;
  }
  const ShaderReload built = build_();
  if (!built.error.empty()) {
    result.log = {"shaders: " + built.error + "; the old ones keep running"};
    return result;
  }
  result.ready = built.pipelines > 0;
  char text[96];
  std::snprintf(text, sizeof(text), "shaders: %u pipeline(s) reloaded in %.1f s", built.pipelines,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  if (result.ready || built.loadOnly.empty()) {
    result.log.push_back(result.ready ? text : "shaders: nothing changed");
  }
  for (const std::string &shader : built.loadOnly) {
    result.log.push_back("shaders: " + shader + " only runs while the world loads: restart to see it");
  }
  return result;
}

} // namespace meridian::app
