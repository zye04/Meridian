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
    if (one.id.empty() || one.shapes.size() > 256) {
      throw wrong("a tree needs an \"id\" and at most 256 \"shapes\"");
    }
    if (one.model.empty() != one.shapes.empty()) {
      throw wrong("a \"model\" and \"shapes\" go together");
    }
    for (const TreeShape &shape : one.shapes) {
      const auto upwards = [](const std::array<float, 2> &range) { return range[0] < range[1]; };
      if (shape.name.empty() || !upwards(shape.heights) || !upwards(shape.crowded) || !upwards(shape.cold) || !(shape.often > 0.0f)) {
        throw wrong("each of its shapes needs a \"name\", ranges from low to high, and \"often\" over 0");
      }
    }
    if (!(one.stretch[0] > 0.0f && one.stretch[0] <= one.stretch[1])) {
      throw wrong("\"stretch\" goes from low to high");
    }
    if (one.life) {
      const TreeLife &life = *one.life;
      if (life.tall.empty() || life.sizes.size() < 2 || !(life.crown[0] > 0.0f) || !(life.strength > 0.0f) || !(life.closed >= 0.0f && life.closed <= 0.97f) || !(life.alike >= 0.0f && life.alike <= 1.0f) || !(life.thins[0] < life.thins[1])) {
        throw wrong("its \"life\" needs \"tall\", two \"sizes\" or more, a \"crown\" and a \"strength\" over 0, \"closed\" up to 0.97, \"alike\" up to 1 and \"thins\" from low to high");
      }
      if (!std::ranges::is_sorted(life.tall, {}, [](const auto &at) { return at[0]; }) || !std::ranges::is_sorted(life.sizes)) {
        throw wrong("\"tall\" and \"sizes\" go upwards");
      }
      if (std::ranges::any_of(life.likes, [](const auto &like) { return !(like.second[1] > 0.0f); })) {
        throw wrong("how far from its best a tree still does well is more than 0");
      }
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
