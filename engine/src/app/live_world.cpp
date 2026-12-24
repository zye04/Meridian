#include "live_world.h"

#include <meridian/geometry/kind_shape.h>

#include <chrono>
#include <cmath>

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
    world_->update(seconds, realSeconds, walking);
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

} // namespace meridian::app
