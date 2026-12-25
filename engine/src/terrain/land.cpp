#include <meridian/terrain/land.h>

#include <meridian/core/log.h>

#include <utility>

namespace meridian {

Land::Land(Heightfield heights) : heights_(std::move(heights)), levels_(heights_) {}

std::shared_ptr<const Land> Land::open(const std::filesystem::path &file, const std::filesystem::path &assets, const std::filesystem::path &cooked) {
  Place place = readPlace(file);
  const std::filesystem::path content = file.parent_path().parent_path();
  auto land = std::make_shared<Land>(loadHeightfield(assets / place.heights));
  GroundRecipe recipe = groundOf(place, readKinds(content / "kinds"));
  RockRecipe rock = loadRockRecipe(content / "rocks" / place.rock);
  land->description_ = Description{std::move(place), std::move(recipe), std::move(rock)};
  land->assets_ = assets;
  if (!cooked.empty()) {
    land->cooked_.emplace(cooked);
  }
  const Land *self = land.get(); // it outlives the thread: cover_ is let go first, and waits
  land->cover_ = std::async(std::launch::async, [self] { return std::make_shared<GroundCover>(self->heights_, self->recipe(), self->rock(), self->assets_, self->cooked()); }).share();
  return land;
}

const Place &Land::place() const {
  MERIDIAN_ASSERT(description_.has_value(), "asked for the description of land that has none");
  return description_->place;
}

const GroundRecipe &Land::recipe() const {
  MERIDIAN_ASSERT(description_.has_value(), "asked for the recipe of land that has none");
  return description_->recipe;
}

const RockRecipe &Land::rock() const {
  MERIDIAN_ASSERT(description_.has_value(), "asked for the rock of land that has no description");
  return description_->rock;
}

const GroundCover &Land::cover() const {
  MERIDIAN_ASSERT(cover_.valid(), "asked what lies on land that has no description");
  return *cover_.get();
}

void Land::growUnder(std::span<const UnderTrees> under) const {
  if (!under.empty()) {
    MERIDIAN_ASSERT(cover_.valid(), "trees on land that has no description");
    cover_.get()->growUnder(heights_, under, cooked());
  }
}

} // namespace meridian
