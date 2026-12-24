#pragma once

// What moves in a place, or has been moved. The land's stones lie where its rule has them until
// something pushes one: from then on it is a thing here, with the key it always had, and its square
// of the land is empty. Whoever draws, saves or hears asks for what has changed. No renderer here.

#include <meridian/physics/kept_ground.h>
#include <meridian/physics/walk.h>
#include <meridian/world/store.h>

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>

namespace meridian {

// ---- Components ----
struct StoneOf { // which stone of the land's this is
  Physics::Shape shape;
  uint32_t key = 0; // Standing::key: what it looks like hangs on it
};
struct Pose { // of its shape's own zero
  Point at;
  Quat turn;
};
struct PoseBefore { // a step ago: what is awake has one, and is drawn between the two
  Point at;
  Quat turn;
};
struct InPhysics {
  Physics::Body body = 0;
};
struct WaitsForGround { // on its way to where there is none yet
  Vec3 velocity, spin;
};
struct Drawn {
  uint32_t slot = 0; // its place in the renderer's list
};

class World {
public:
  static constexpr uint32_t kMostThings = 4096; // at once: what has been moved, too
  using Things = Store<StoneOf, Pose, PoseBefore, InPhysics, WaitsForGround, Drawn>;

  World(std::shared_ptr<const Land> land, std::shared_ptr<const SolidGround> ground);

  struct Walking { // somebody is on foot
    Vec3 want;      // m/s, level
    float jump = 0; // m/s upwards
  };
  // One frame. `seconds`: of the world's time, which may stand still; `realSeconds`: of whoever walks.
  void update(float seconds, float realSeconds, const std::optional<Walking> &walking);
  // As update(), but waits for the ground: for tests and tools.
  void updateAndWait(float seconds, const std::optional<Walking> &walking);
  // Keeps the ground solid around a place where somebody looks on: what is there can be pushed.
  void attend(std::optional<Vec3> at) { attended_ = at; }

  Walk &walk() { return walk_; }
  // Pushes what is seen from `from`, as far as `along` is long; false if that is nothing that can move.
  bool push(Point from, Vec3 along, float impulse); // kg m/s
  // A stone of the land's becomes a thing; the thing, if it is one already.
  Entity wake(ThingKey stone);

  Things &things() { return things_; }
  const Things &things() const { return things_; }
  size_t moving() const { return things_.count<PoseBefore>() + things_.count<WaitsForGround>(); }

  // For whoever draws: each thing's place now, once a frame; and squares of the land whose stone has left.
  struct Shown {
    uint32_t slot = 0;
    StoneOf stone;
    Point at;
    Quat turn;
  };
  struct Changes {
    std::vector<Shown> shown;
    std::vector<LandSquare> left;
  };
  Changes takeChanges();
  // Every thing whose middle is within `reach` metres, as large as it is: f(middle, radius, velocity).
  template <typename F>
  void eachNear(Vec3 at, float reach, F &&f) {
    things_.each<Pose, StoneOf>([&](Entity thing, const Pose &pose, const StoneOf &stone) {
      const float radius = ground_.ground().shapes()[stone.shape.kind].shapes[stone.shape.shape].radius * stone.shape.scale;
      const Vec3 middle = toVec3(pose.at) + rotate(pose.turn, middleOf(stone.shape));
      if (length(middle - at) < reach + radius) {
        const PoseBefore *before = things_.tryGet<PoseBefore>(thing);
        f(middle, radius, before ? (pose.at - before->at) * (1.0f / Physics::kStep) : Vec3{});
      }
    });
  }

private:
  Vec3 middleOf(const Physics::Shape &shape) const; // from its own zero, as large as it is

  void frame(float seconds, float realSeconds, const std::optional<Walking> &walking, bool wait);
  void step();
  void begins(Entity thing); // it is awake
  void ends(Entity thing);
  void waitOrGo();

  std::shared_ptr<const Land> land_;
  KeptGround ground_;
  Walk walk_;
  Things things_;
  std::unordered_map<int32_t, size_t> kindOf_; // by layer
  std::vector<LandSquare> left_;               // since takeChanges()
  uint32_t slots_ = 0;
  std::optional<Vec3> attended_;
  bool full_ = false; // and has said so
  float owed_ = 0; // s of the world's time not stepped yet
};

} // namespace meridian
