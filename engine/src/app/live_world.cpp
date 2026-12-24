#include "live_world.h"

#include <meridian/geometry/kind_shape.h>

#include <chrono>
#include <cmath>
#include <vector>

namespace meridian::app {

LiveWorld::LiveWorld(std::shared_ptr<const Land> land) : land_(std::move(land)) {
  if (land_->described()) {
    coming_ = std::async(std::launch::async, [land = land_] {
      return std::make_unique<World>(land, std::make_shared<const SolidGround>(land, measureKinds(land->recipe(), land->assets(), land->cooked())));
    });
  }
}

void LiveWorld::update(Camera &camera, float seconds, float realSeconds, const std::optional<World::Walking> &walking) {
  if (coming_.valid() && coming_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    world_ = coming_.get(); // throws what went wrong there
  }
  if (world_) {
    if (walking && std::hypot(camera.position.x - left_.x, camera.position.z - left_.z) > 0.01f) {
      world_->walk().put(camera.position.x, camera.position.z);
    }
    // Whoever flies slowly over the ground may want to push something.
    const Vec3 at = camera.position;
    const bool near = !walking && at.y - land_->heights().heightAt(at.x, at.z) < 20.0f && length(at - before_) < 8.0f * std::max(realSeconds, 1e-3f);
    world_->attend(near ? std::optional(at) : std::nullopt);
    before_ = at;
    world_->update(seconds, realSeconds, walking);
    seconds_ = seconds;
    onFoot_ = walking.has_value();
  }
  if (!walking) {
    left_ = {1e9f, 0, 1e9f};
    return;
  }
  if (world_ && world_->walk().ready()) {
    camera.position = world_->walk().eye();
  } else {
    if (!world_) {
      camera.position = camera.position + walking->want * realSeconds;
    }
    camera.position.y = land_->heights().heightAt(camera.position.x, camera.position.z) + Walk::kEye;
  }
  left_ = camera.position;
}

void LiveWorld::show(Renderer &renderer, const Camera &camera) {
  static_assert(World::kMostThings <= Renderer::kMostLoose);
  if (!world_) {
    return;
  }
  // Feet, and stones that lie or roll on what grows.
  constexpr float kNear = 16.0f, kFeet = 0.33f; // m
  std::vector<Renderer::Presser> pressers;
  if (onFoot_ && world_->walk().ready()) {
    const Vec3 feet = world_->walk().feet();
    if (world_->walk().onGround()) {
      pressers.push_back({feet, kFeet, length(feet - feet_) < 1.0f && seconds_ > 0.0f ? (feet - feet_) * (1.0f / seconds_) : Vec3{}});
    }
    feet_ = feet;
  }
  world_->eachNear(camera.position, kNear, [&](Vec3 middle, float radius, Vec3 velocity) {
    if (middle.y - land_->heights().heightAt(middle.x, middle.z) < 1.2f * radius + 0.1f) {
      pressers.push_back({middle, radius, velocity});
    }
  });
  renderer.setPressers(pressers, seconds_);
  const World::Changes changes = world_->takeChanges();
  if (changes.shown.empty() && changes.left.empty()) {
    return;
  }
  const std::vector<GroundStand> &kinds = land_->recipe().stands;
  std::vector<Renderer::LooseThing> things;
  for (const World::Shown &one : changes.shown) {
    things.push_back({one.slot, kinds[one.stone.shape.kind].layer, one.stone.shape.shape, one.stone.key, one.stone.shape.scale, toVec3(one.at), one.turn});
  }
  std::vector<Renderer::StandSquare> left;
  for (const LandSquare &square : changes.left) {
    left.push_back({square.layer, square.i, square.j});
  }
  renderer.setLoose(things, left);
}

} // namespace meridian::app
