#include <meridian/sky/cloud_cover.h>

#include <glaze/glaze.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace meridian {

// Named (not anonymous) namespace: clang refuses glaze's reflection of types
// without linkage.
namespace cloud_detail {

struct SkyEntry {
  std::string sky;
  float cover = 0.0f;
};

struct FamiliesFile {
  std::string folder;
  std::vector<SkyEntry> low, middle, high, storm; // as CloudHeight
};

} // namespace cloud_detail

std::vector<CloudFamily> loadCloudFamilies(const std::filesystem::path &path) {
  std::ifstream in(path);
  if (!in) {
    throw std::runtime_error("cannot open " + path.string());
  }
  std::ostringstream text;
  text << in.rdbuf();
  const std::string json = text.str();
  cloud_detail::FamiliesFile file;
  if (const auto error = glz::read_json(file, json)) {
    throw std::runtime_error(path.string() + ": " + glz::format_error(error, json));
  }
  const std::filesystem::path folder = path.parent_path() / file.folder;
  std::vector<CloudFamily> families;
  const std::vector<cloud_detail::SkyEntry> *heights[] = {&file.low, &file.middle, &file.high, &file.storm};
  for (uint32_t h = 0; h < kCloudHeights; ++h) {
    if (heights[h]->empty()) {
      continue;
    }
    CloudFamily family{static_cast<CloudHeight>(h), {}, false};
    for (const cloud_detail::SkyEntry &entry : *heights[h]) {
      if (entry.sky.empty() || !(entry.cover > 0.0f && entry.cover <= 1.0f)) {
        throw std::runtime_error(path.string() + ": each sky needs a name and a cover above 0, up to 1");
      }
      family.skies.push_back({folder / entry.sky, entry.cover});
    }
    std::sort(family.skies.begin(), family.skies.end(),
              [](const GrownSky &a, const GrownSky &b) { return a.cover < b.cover; });
    families.push_back(std::move(family));
  }
  if (families.empty()) {
    throw std::runtime_error(path.string() + ": names no skies");
  }
  return families;
}

} // namespace meridian
