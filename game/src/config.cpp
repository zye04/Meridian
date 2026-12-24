#include "config.h"

#include <meridian/core/files.h>
#include <meridian/post/upscaler_vk.h>
#ifdef MERIDIAN_HAS_DLSS
#include <meridian/dlss.h>
#endif

#include <cstdio>

const std::filesystem::path &assets() {
  static const std::filesystem::path found = meridian::dataDirectory("MERIDIAN_ASSETS", "assets", MERIDIAN_ASSET_DIR);
  return found;
}

const std::filesystem::path &content() {
  static const std::filesystem::path found = meridian::dataDirectory("MERIDIAN_CONTENT", "content", MERIDIAN_CONTENT_DIR);
  return found;
}

meridian::app::AppConfig appConfig() {
  meridian::app::AppConfig config;
  // The source tree's presets/, lexically beside assets/ (as --look finds
  // tools/grades).
  config.presetDirectory = assets().parent_path() / "presets";
#ifdef MERIDIAN_HAS_DLSS
  config.upscaler = [] {
    std::printf("%s\n", meridian::dlss::attribution());
    // NGX finds its snippets next to the binary (copied there by the build).
    return meridian::dlss::createProvider(meridian::programDirectory());
  };
#endif
  return config;
}
