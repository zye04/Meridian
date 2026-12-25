#pragma once

// The land as one thing that everybody reads and nobody changes: its heights, and if it is a place
// that is written down, what lies on it, what it is made of and what stands on it. The game
// holds it, the renderer draws it, whoever walks asks it. It knows neither the renderer nor
// Vulkan, and neither do the libraries it is made with (meridian_land, engine/CMakeLists.txt).

#include <meridian/core/cook_store.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/place.h>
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
  // A place (content/places/X.json, terrain/place.h). `assets`: the folder heavy files are named
  // from. `cooked`: the folder that keeps what takes long to work out; empty: none is kept. Throws
  // if a file is missing or broken, but for what cover() finds: that is thrown there.
  static std::shared_ptr<const Land> open(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &cooked = {});

  Land(const Land &) = delete;
  Land &operator=(const Land &) = delete;

  const Heightfield &heights() const { return heights_; }
  const HeightLevels &levels() const { return levels_; }

  // Whether there is a description; the rest is only for land that has one.
  bool described() const { return description_.has_value(); }
  const Place &place() const;
  const GroundRecipe &recipe() const; // the place and its kinds together
  const RockRecipe &rock() const;
  const std::filesystem::path &assets() const { return assets_; }
  // What lies where. It is worked out beside everything else that loads: this waits for it.
  const GroundCover &cover() const;
  // The one thing that is learnt later: where trees stand, and what lives under them. Their forest says so, once, when it
  // has grown (Forest::open()) and before anybody else asks for the cover.
  void growUnder(std::span<const UnderTrees> under) const;
  const CookStore *cooked() const { return cooked_ ? &*cooked_ : nullptr; }

private:
  Heightfield heights_;
  HeightLevels levels_;
  struct Description {
    Place place;
    GroundRecipe recipe;
    RockRecipe rock;
  };
  std::optional<Description> description_;
  std::filesystem::path assets_;
  std::optional<CookStore> cooked_;
  std::shared_future<std::shared_ptr<GroundCover>> cover_; // last: it reads the others until it is done
};

} // namespace meridian
