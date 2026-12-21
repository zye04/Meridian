#include "config.h"

#include <meridian/post/upscaler_vk.h>
#ifdef MERIDIAN_HAS_DLSS
#include <meridian/dlss.h>
#endif

#include <cstdio>

meridian::app::AppConfig appConfig() {
  meridian::app::AppConfig config;
  // The source tree's presets/, lexically beside assets/ (as --look finds
  // tools/grades).
  config.presetDirectory = std::filesystem::path(MERIDIAN_ASSET_DIR).parent_path() / "presets";
#ifdef MERIDIAN_HAS_DLSS
  config.upscaler = [] {
    std::printf("%s\n", meridian::dlss::attribution());
    // NGX finds its snippets next to the binary (copied there by the build).
    return meridian::dlss::createProvider(
        std::filesystem::read_symlink("/proc/self/exe").parent_path());
  };
#endif
  return config;
}
