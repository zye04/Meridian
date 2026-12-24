#pragma once

// Where the program finds what belongs to it. Beside the program first, so that a copy of its
// folder runs on another machine; then where this machine built it.

#include <filesystem>

namespace meridian {

// The running program, or what was built over it since.
std::filesystem::path programPath();
std::filesystem::path programDirectory();

// The compiled shaders (*.spv): MERIDIAN_SHADERS, `shaders` beside the program or one folder up,
// else the build's own.
const std::filesystem::path &shaderDirectory();

// A folder of the game's: what `environment` is set to, `name` beside the program, else `built`.
std::filesystem::path dataDirectory(const char *environment, const std::filesystem::path &name, const std::filesystem::path &built);

// Where the program may keep what it writes for itself (log, crash records):
// $XDG_STATE_HOME/meridian, else ~/.local/state/meridian, else the temporary folder.
std::filesystem::path stateDirectory();

} // namespace meridian
