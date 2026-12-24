#pragma once

// The land as one thing that everybody reads and nobody changes: its heights, and where there is a
// description beside them, what lies on it, what it is made of and what stands on it. The game
// holds it, the renderer draws it, whoever walks asks it. It knows neither the renderer nor
// Vulkan, and neither do the libraries it is made with (meridian_land, engine/CMakeLists.txt).

#include <meridian/core/cook_store.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/terrain.h>

#include <filesystem>
#include <future>
#include <memory>
#include <optional>

namespace meridian {

class Land {
public:
  // Heights alone.
  explicit Land(Heightfield heights);
  // The heights in `path` (X.height), and X.ground.json beside them if there is one. `cooked`: the
  // folder that keeps what takes long to work out; empty: none is kept. Throws if a file is
  // missing or broken, but for what cover() finds: that is thrown there.
  static std::shared_ptr<const Land> load(const std::filesystem::path &path, const std::filesystem::path &cooked = {});

  Land(const Land &) = delete;
  Land &operator=(const Land &) = delete;

  const Heightfield &heights() const { return heights_; }
  const HeightLevels &levels() const { return levels_; }

  // Whether there is a description; the rest is only for land that has one.
  bool described() const { return recipe_.has_value(); }
  const GroundRecipe &recipe() const;
  // Files the description names are beside it.
  const std::filesystem::path &folder() const { return folder_; }
  // What lies where. It is worked out beside everything else that loads: this waits for it.
  const GroundCover &cover() const;
  const CookStore *cooked() const { return cooked_ ? &*cooked_ : nullptr; }

private:
  Heightfield heights_;
  HeightLevels levels_;
  std::optional<GroundRecipe> recipe_;
  std::filesystem::path folder_;
  std::optional<CookStore> cooked_;
  std::shared_future<std::shared_ptr<const GroundCover>> cover_; // last: it reads the others until it is done
};

} // namespace meridian
