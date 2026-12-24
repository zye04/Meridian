#include <meridian/terrain/land.h>

#include <meridian/core/log.h>

#include <utility>

namespace meridian {

Land::Land(Heightfield heights) : heights_(std::move(heights)), levels_(heights_) {}

std::shared_ptr<const Land> Land::load(const std::filesystem::path &path, const std::filesystem::path &cooked) {
  auto land = std::make_shared<Land>(loadHeightfield(path));
  const std::filesystem::path description = std::filesystem::path(path).replace_extension(".ground.json");
  if (!std::filesystem::exists(description)) {
    return land;
  }
  land->recipe_ = loadGroundRecipe(description);
  land->folder_ = description.parent_path();
  if (!cooked.empty()) {
    land->cooked_.emplace(cooked);
  }
  const Land *self = land.get(); // it outlives the thread: cover_ is let go first, and waits
  land->cover_ = std::async(std::launch::async, [self] { return std::make_shared<const GroundCover>(self->heights_, *self->recipe_, self->folder_, self->cooked()); }).share();
  return land;
}

const GroundRecipe &Land::recipe() const {
  MERIDIAN_ASSERT(recipe_.has_value(), "asked for the description of land that has none");
  return *recipe_;
}

const GroundCover &Land::cover() const {
  MERIDIAN_ASSERT(cover_.valid(), "asked what lies on land that has no description");
  return *cover_.get();
}

} // namespace meridian
