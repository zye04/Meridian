#include "on_foot.h"

#include <meridian/geometry/kind_shape.h>

#include <chrono>
#include <cmath>

namespace meridian::app {

OnFoot::OnFoot(std::shared_ptr<const Land> land) : land_(std::move(land)) {
  if (land_->described()) {
    coming_ = std::async(std::launch::async, [land = land_] {
      return std::make_unique<Walk>(std::make_shared<const SolidGround>(land, measureKinds(land->recipe(), land->assets(), land->cooked())));
    });
  }
}

void OnFoot::move(Camera &camera, Vec3 want, float jump, float seconds) {
  if (coming_.valid() && coming_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    walk_ = coming_.get(); // throws what went wrong there
    left_ = {1e9f, 0, 1e9f};
  }
  if (walk_) {
    if (std::hypot(camera.position.x - left_.x, camera.position.z - left_.z) > 0.01f) {
      walk_->put(camera.position.x, camera.position.z);
    }
    walk_->move(want, jump, seconds);
    if (walk_->ready()) {
      camera.position = walk_->eye();
    } else {
      camera.position.y = land_->heights().heightAt(camera.position.x, camera.position.z) + Walk::kEye;
    }
    left_ = camera.position;
    return;
  }
  camera.position = camera.position + want * seconds;
  camera.position.y = land_->heights().heightAt(camera.position.x, camera.position.z) + Walk::kEye;
}

} // namespace meridian::app
