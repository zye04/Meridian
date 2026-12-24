#pragma once

#include <meridian/core/camera.h>
#include <meridian/physics/walk.h>
#include <meridian/terrain/land.h>

#include <future>
#include <memory>

namespace meridian::app {

// The camera on foot. A place that is described is walked on as it is, ledges and stones; land that
// is heights alone, and any place until its ground is there, on its heights.
class OnFoot {
public:
  explicit OnFoot(std::shared_ptr<const Land> land);
  // `want`: m/s, level. `jump`: m/s upwards. Whoever has moved the camera since is walked from there.
  void move(Camera &camera, Vec3 want, float jump, float seconds);

private:
  std::shared_ptr<const Land> land_;
  std::future<std::unique_ptr<Walk>> coming_; // made beside the frames
  std::unique_ptr<Walk> walk_;
  Vec3 left_; // where the camera was put last
};

} // namespace meridian::app
