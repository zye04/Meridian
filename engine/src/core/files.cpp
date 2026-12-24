#include <meridian/core/files.h>

#include <cstdlib>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace meridian {
namespace {

std::optional<std::filesystem::path> fromEnvironment(const char *name) {
  const char *value = std::getenv(name);
  return value != nullptr && value[0] != '\0' ? std::optional<std::filesystem::path>(value) : std::nullopt;
}

bool isFolder(const std::filesystem::path &path) {
  std::error_code error;
  return std::filesystem::is_directory(path, error);
}

} // namespace

std::filesystem::path programPath() {
  std::error_code error;
  std::string program = std::filesystem::read_symlink("/proc/self/exe", error).string();
  // After a rebuild the running one is "(deleted)".
  if (constexpr std::string_view deleted = " (deleted)"; program.ends_with(deleted)) {
    program.resize(program.size() - deleted.size());
  }
  return program;
}

std::filesystem::path programDirectory() { return programPath().parent_path(); }

const std::filesystem::path &shaderDirectory() {
  static const std::filesystem::path found = [] {
    if (const auto set = fromEnvironment("MERIDIAN_SHADERS")) {
      return *set;
    }
    const std::filesystem::path program = programDirectory();
    for (const std::filesystem::path &folder : {program / "shaders", program.parent_path() / "shaders"}) {
      if (isFolder(folder)) {
        return folder;
      }
    }
    return std::filesystem::path(MERIDIAN_SHADER_DIR);
  }();
  return found;
}

std::filesystem::path dataDirectory(const char *environment, const std::filesystem::path &name, const std::filesystem::path &built) {
  if (const auto set = fromEnvironment(environment)) {
    return *set;
  }
  const std::filesystem::path beside = programDirectory() / name;
  return isFolder(beside) ? beside : built;
}

std::filesystem::path stateDirectory() {
  if (const auto state = fromEnvironment("XDG_STATE_HOME")) {
    return *state / "meridian";
  }
  if (const auto home = fromEnvironment("HOME")) {
    return *home / ".local/state/meridian";
  }
  return std::filesystem::temp_directory_path() / "meridian";
}

} // namespace meridian
