#include <meridian/forest/species.h>

#include "../terrain/land_json.h"

#include <algorithm>

namespace meridian {

std::map<std::string, TreeSpecies> readSpecies(const std::filesystem::path &folder) {
  std::map<std::string, TreeSpecies> all;
  std::vector<std::filesystem::path> files;
  for (const auto &entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() == ".json") {
      files.push_back(entry.path());
    }
  }
  std::ranges::sort(files);
  for (const std::filesystem::path &file : files) {
    TreeSpecies one = readJson<TreeSpecies>(file);
    const auto wrong = [&](const std::string &what) { return std::runtime_error(file.string() + ": " + what); };
    if (one.id.empty() || one.shapes.empty() || one.shapes.size() > 256) {
      throw wrong("a tree needs an \"id\" and 1 to 256 \"shapes\"");
    }
    for (const TreeShape &shape : one.shapes) {
      if (shape.model.empty() || !(shape.heights[0] < shape.heights[1])) {
        throw wrong("each of its shapes needs a \"model\", and \"heights\" from low to high");
      }
    }
    if (one.levels < 1 || !(one.stretch[0] > 0.0f && one.stretch[0] <= one.stretch[1])) {
      throw wrong("\"levels\" is 1 or more, and \"stretch\" from low to high");
    }
    checkOrigin(one.origin, file.string());
    const std::string id = one.id;
    if (!all.emplace(id, std::move(one)).second) {
      throw wrong("there is another tree called " + id);
    }
  }
  return all;
}

} // namespace meridian
