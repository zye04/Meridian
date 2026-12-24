#include <meridian/world/world.h>

#include <meridian/core/log.h>

#include <algorithm>
#include <cmath>

namespace meridian {

namespace {

constexpr float kStoneReach = 3.0f;    // of the ground around a moving stone, beyond its own size, m
constexpr float kAttended = 30.0f;     // and where somebody looks on, m
constexpr float kAhead = 0.6f;         // and as far as it gets in so many seconds
constexpr float kWakes = 0.35f;        // a blow that would give a stone at rest so many m/s sets it loose
constexpr float kPassedOn = 0.8f;      // so much of the blow goes on with it
constexpr float kFastestPush = 6.0f;   // m/s: what one push gives at most
constexpr float kFriction = 0.7f;      // between a stone and the ground: who is stronger pushes it on
constexpr size_t kMostWoken = 16;      // a step: a rockfall spreads over some frames instead of stopping one
constexpr float kMostSeconds = 0.1f;   // of the world's time in a frame; after a long one it is late, not violent
constexpr float kLost = 15.0f;         // under the land: it fell through, m

uint64_t nameOf(Entity thing) { return static_cast<uint64_t>(thing.generation & 0x7FFFFFFFu) << 32 | thing.index; }

} // namespace

World::World(std::shared_ptr<const Land> land, std::shared_ptr<const SolidGround> ground) : land_(std::move(land)), ground_(std::move(ground)), walk_(ground_) {
  const std::vector<GroundStand> &kinds = land_->recipe().stands;
  for (size_t kind = 0; kind < kinds.size(); ++kind) {
    kindOf_[kinds[kind].layer] = kind;
  }
}

Entity World::wake(ThingKey stone) {
  if (const Entity thing = things_.find(stone); things_.alive(thing)) {
    return thing;
  }
  const std::optional<LandSquare> square = squareOf(stone);
  const auto kind = square ? kindOf_.find(square->layer) : kindOf_.end();
  if (kind == kindOf_.end()) {
    return {};
  }
  const std::optional<GroundPiece::Stone> of = ground_.ground().stone(kind->second, square->i, square->j);
  if (!of) {
    return {};
  }
  if (slots_ >= kMostThings) {
    if (!std::exchange(full_, true)) {
      log(LogLevel::Warning, "world", "%u stones have been moved: no more can be", kMostThings);
    }
    return {};
  }
  const Entity thing = things_.create(stone);
  things_.add(thing, StoneOf{{static_cast<uint32_t>(kind->second), of->shape, of->pose.scale}, of->one.key});
  const Pose &pose = things_.add(thing, Pose{Point(of->pose.foot), of->pose.turn()});
  things_.add(thing, Drawn{slots_++});
  ground_.physics().removeStone(stone);
  things_.add(thing, InPhysics{ground_.physics().addBody(things_.get<StoneOf>(thing).shape, {.at = pose.at, .turn = pose.turn, .velocity = {}, .spin = {}, .awake = true}, nameOf(thing))});
  begins(thing);
  things_.changed(thing);
  left_.push_back(*square);
  return thing;
}

void World::begins(Entity thing) {
  if (!things_.has<PoseBefore>(thing)) {
    const Pose &pose = things_.get<Pose>(thing);
    things_.add(thing, PoseBefore{pose.at, pose.turn});
  }
}

void World::ends(Entity thing) {
  things_.remove<PoseBefore>(thing);
  things_.changed(thing); // it is drawn where it lies, once more
}

bool World::push(Point from, Vec3 along, float impulse) {
  const std::optional<Physics::Hit> hit = ground_.physics().look(from, along);
  if (!hit || (!hit->stone && !hit->name)) {
    return false;
  }
  Entity thing = things_.find(hit->stone);
  if (hit->stone) {
    thing = wake(hit->stone);
  } else if (hit->name) {
    thing = {static_cast<uint32_t>(*hit->name), static_cast<uint32_t>(*hit->name >> 32)};
  }
  if (!things_.has<InPhysics>(thing)) {
    return false;
  }
  // Nobody shoves a small stone away like a bullet, however strong.
  const float most = kFastestPush * ground_.physics().mass(things_.get<StoneOf>(thing).shape);
  ground_.physics().push(things_.get<InPhysics>(thing).body, normalize(along) * std::min(impulse, most), hit->at);
  return true;
}

void World::step() {
  things_.each<Pose, PoseBefore>([](Entity, const Pose &pose, PoseBefore &before) { before = {pose.at, pose.turn}; });
  Physics &physics = ground_.physics();
  physics.step();
  // Bodies that slept and were struck.
  for (const uint64_t name : physics.takeWoken()) {
    const Entity thing{static_cast<uint32_t>(name), static_cast<uint32_t>(name >> 32)};
    if (things_.has<InPhysics>(thing)) {
      begins(thing);
    }
  }
  std::vector<Entity> rest;
  things_.each<Pose, PoseBefore, InPhysics>([&](Entity thing, Pose &pose, PoseBefore &, const InPhysics &in) {
    const Physics::Motion now = physics.motion(in.body);
    pose = {now.at, now.turn};
    if (!now.awake) {
      rest.push_back(thing);
    }
  });
  std::ranges::for_each(rest, [this](Entity thing) { ends(thing); });
  // Stones at rest that were struck, the hardest first.
  std::vector<Physics::Push> pushes = physics.takePushes();
  std::ranges::sort(pushes, [](const Physics::Push &a, const Physics::Push &b) {
    const float hardA = length(a.impulse), hardB = length(b.impulse);
    return hardA != hardB ? hardA > hardB : a.stone < b.stone; // the same whichever thread told first
  });
  size_t woken = 0;
  for (const Physics::Push &push : pushes) {
    const auto square = squareOf(push.stone);
    const auto kind = square ? kindOf_.find(square->layer) : kindOf_.end();
    if (kind == kindOf_.end() || woken >= kMostWoken || things_.alive(things_.find(push.stone))) {
      continue;
    }
    const auto of = ground_.ground().stone(kind->second, square->i, square->j);
    if (!of) {
      continue;
    }
    const float mass = physics.mass({static_cast<uint32_t>(kind->second), of->shape, of->pose.scale});
    const bool moves = push.walked ? length(push.impulse) / Physics::kStep > kFriction * 9.81f * mass : length(push.impulse) > kWakes * mass;
    if (moves) {
      const Entity thing = wake(push.stone);
      if (!things_.alive(thing)) {
        break; // there are as many as there may be
      }
      physics.push(things_.get<InPhysics>(thing).body, push.impulse * (push.walked ? 1.0f : kPassedOn), push.at);
      ++woken;
    }
  }
}

// What comes to where there is no ground yet leaves physics until there is.
void World::waitOrGo() {
  Physics &physics = ground_.physics();
  std::vector<Entity> stop, go;
  things_.each<Pose, PoseBefore, InPhysics, StoneOf>([&](Entity thing, Pose &pose, PoseBefore &, InPhysics &, const StoneOf &stone) {
    if (!ground_.ready(toVec3(pose.at), stone.shape.scale)) {
      stop.push_back(thing);
    }
  });
  things_.each<Pose, WaitsForGround, StoneOf>([&](Entity thing, const Pose &pose, WaitsForGround &, const StoneOf &stone) {
    if (ground_.ready(toVec3(pose.at), stone.shape.scale)) {
      go.push_back(thing);
    }
  });
  for (const Entity thing : stop) {
    const Physics::Body body = things_.get<InPhysics>(thing).body;
    const Physics::Motion motion = physics.motion(body);
    physics.removeBody(body);
    things_.remove<InPhysics>(thing);
    ends(thing);
    things_.add(thing, WaitsForGround{motion.velocity, motion.spin});
  }
  for (const Entity thing : go) {
    const WaitsForGround waits = things_.get<WaitsForGround>(thing);
    const Pose pose = things_.get<Pose>(thing);
    things_.remove<WaitsForGround>(thing);
    things_.add(thing, InPhysics{physics.addBody(things_.get<StoneOf>(thing).shape, {.at = pose.at, .turn = pose.turn, .velocity = waits.velocity, .spin = waits.spin, .awake = true}, nameOf(thing))});
    begins(thing);
  }
}

void World::frame(float seconds, float realSeconds, const std::optional<Walking> &walking, bool wait) {
  Physics &physics = ground_.physics();
  std::vector<KeptGround::Centre> centres;
  if (walking) {
    centres.push_back(walk_.centre(walking->want));
  }
  if (attended_) {
    centres.push_back({*attended_, kAttended, *attended_});
  }
  things_.each<Pose, PoseBefore, InPhysics, StoneOf>([&](Entity, const Pose &pose, PoseBefore &, const InPhysics &in, const StoneOf &stone) {
    const Vec3 at = toVec3(pose.at), way = physics.motion(in.body).velocity * kAhead;
    centres.push_back({at, kStoneReach + stone.shape.scale + length(way), at + way});
  });
  things_.each<Pose, WaitsForGround, StoneOf>([&](Entity, const Pose &pose, const WaitsForGround &waits, const StoneOf &stone) {
    const Vec3 at = toVec3(pose.at);
    centres.push_back({at, kStoneReach + stone.shape.scale, at + waits.velocity * kAhead});
  });
  ground_.follow(centres, [this](ThingKey stone) { return !things_.alive(things_.find(stone)); }, wait);
  waitOrGo();
  if (walking) {
    walk_.move(walking->want, walking->jump, realSeconds);
  }
  owed_ = std::min(owed_ + seconds, kMostSeconds);
  const bool idle = moving() == 0 && physics.awake() == 0;
  while (owed_ >= Physics::kStep) {
    owed_ -= Physics::kStep;
    // Nothing moves: only what somebody has just walked against is left to look at.
    if (!idle || walking) {
      step();
    }
  }
  std::vector<Entity> lost;
  things_.each<Pose, PoseBefore, StoneOf>([&](Entity thing, const Pose &pose, PoseBefore &, const StoneOf &) {
    things_.changed(thing);
    if (pose.at.y < static_cast<double>(ground_.ground().height(static_cast<float>(pose.at.x), static_cast<float>(pose.at.z)) - kLost)) {
      lost.push_back(thing);
    }
  });
  for (const Entity thing : lost) {
    Pose &pose = things_.get<Pose>(thing);
    log(LogLevel::Warning, "world", "a stone fell through the ground at %.1f, %.1f: it is put back on it", pose.at.x, pose.at.z);
    pose.at.y = static_cast<double>(ground_.ground().height(static_cast<float>(pose.at.x), static_cast<float>(pose.at.z)) + 1.0f);
    physics.removeBody(things_.get<InPhysics>(thing).body);
    things_.get<InPhysics>(thing).body = physics.addBody(things_.get<StoneOf>(thing).shape, {.at = pose.at, .turn = pose.turn, .velocity = {}, .spin = {}, .awake = true}, nameOf(thing));
  }
}

void World::update(float seconds, float realSeconds, const std::optional<Walking> &walking) { frame(seconds, realSeconds, walking, false); }
void World::updateAndWait(float seconds, const std::optional<Walking> &walking) { frame(seconds, seconds, walking, true); }

Vec3 World::middleOf(const Physics::Shape &shape) const {
  const KindShape::Shape &its = ground_.ground().shapes()[shape.kind].shapes[shape.shape];
  return {0.0f, 0.5f * (its.low + its.high) * shape.scale, 0.0f};
}

World::Changes World::takeChanges() {
  Changes out;
  out.left = std::exchange(left_, {});
  const float share = owed_ / Physics::kStep;
  things_.takeChanged([&](Entity thing) {
    if (!things_.has<Drawn>(thing)) {
      return;
    }
    const Pose &pose = things_.get<Pose>(thing);
    Shown &shown = out.shown.emplace_back(things_.get<Drawn>(thing).slot, things_.get<StoneOf>(thing), pose.at, pose.turn);
    if (const PoseBefore *before = things_.tryGet<PoseBefore>(thing)) {
      shown.at = between(before->at, pose.at, share);
      shown.turn = between(before->turn, pose.turn, share);
    }
  });
  return out;
}

} // namespace meridian
