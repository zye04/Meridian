#pragma once

#include <meridian/core/camera.h>
#include <meridian/renderer/renderer.h>
#include <meridian/terrain/land.h>
#include <meridian/world/world.h>

#include <future>
#include <memory>
#include <optional>

namespace meridian::app {

// The world of what moves, beside the frames: it is made on a thread of its own when the place has
// loaded. A place that is described is walked on as it is, ledges and stones; land that is heights
// alone, and any place until its ground is there, on its heights.
class LiveWorld {
public:
  explicit LiveWorld(std::shared_ptr<const Land> land);
  // Once a frame. `walking`: the camera is on foot; whoever has moved it since is walked from there.
  void update(Camera &camera, float seconds, float realSeconds, const std::optional<World::Walking> &walking);
  // Tells the renderer what has moved since the last frame, and what lies on the plants.
  void show(Renderer &renderer, const Camera &camera);
  World *world() { return world_.get(); } // none until it is made, or where there is nothing to move

private:
  std::shared_ptr<const Land> land_;
  std::future<std::unique_ptr<World>> coming_;
  std::unique_ptr<World> world_;
  Vec3 left_{1e9f, 0, 1e9f}; // where the camera was put last
  Vec3 before_{1e9f, 0, 1e9f}; // where it was a frame ago
  Vec3 feet_;                  // and the feet
  bool onFoot_ = false;
  float seconds_ = 0; // of the world's time in this frame
};

} // namespace meridian::app
