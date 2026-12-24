#include "meadow.h"

#include <meridian/world/world.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <vector>

using namespace meridian;

namespace {

constexpr float kFrame = 1.0f / 90.0f;

struct Here {
  test::Meadow meadow;
  std::shared_ptr<const SolidGround> solid = std::make_shared<const SolidGround>(test::solidGround(meadow));
  World world{meadow.land, solid};
  std::vector<GroundPiece::Stone> stones;
  Here() {
    for (int j = -4; j < 4; ++j) {
      for (int i = -4; i < 4; ++i) {
        const GroundPiece piece = solid->piece(i, j);
        stones.insert(stones.end(), piece.stones.begin(), piece.stones.end());
      }
    }
  }
  // Until nothing moves; how many seconds that took, or -1.
  float settle(float most = 20.0f) {
    for (float t = 0.0f; t < most; t += kFrame) {
      world.updateAndWait(kFrame, std::nullopt);
      if (world.moving() == 0) {
        return t;
      }
    }
    return -1.0f;
  }
};

} // namespace

TEST_CASE("turns: from axes and back, one after the other, half way") {
  const Quat a = unit({0.3f, -0.2f, 0.5f, 0.7f}), b = unit({-0.6f, 0.1f, 0.2f, -0.3f});
  const Vec3 v{1.0f, -2.0f, 0.5f};
  const auto near = [](Vec3 p, Vec3 q) { return length(p - q) < 1e-5f; };
  CHECK(near(rotate(a * b, v), rotate(a, rotate(b, v))));
  CHECK(near(rotate(back(a), rotate(a, v)), v));
  for (const Quat q : {a, b, unit({1, 0.01f, 0, 0}), unit({0, 1, 0.01f, 0}), unit({0, 0, 1, 0.01f})}) {
    CHECK(near(rotate(turnTo(rotate(q, {1, 0, 0}), rotate(q, {0, 1, 0}), rotate(q, {0, 0, 1})), v), rotate(q, v)));
  }
  CHECK(near(rotate(between(a, a, 0.5f), v), rotate(a, v)));
  CHECK(near(rotate(between(a, {-a.x, -a.y, -a.z, -a.w}, 0.5f), v), rotate(a, v))); // the same turn, written the other way
}

TEST_CASE("world: a stone that wakes lies exactly where the land had it, and its square is told once") {
  Here place;
  REQUIRE(place.stones.size() > 20);
  const GroundPiece::Stone &stone = place.stones[7];
  const Entity thing = place.world.wake(keyOf(stone.square));
  REQUIRE(place.world.things().alive(thing));
  CHECK(place.world.things().keyOf(thing) == keyOf(stone.square));
  const World::Changes changes = place.world.takeChanges();
  REQUIRE(changes.shown.size() == 1);
  REQUIRE(changes.left.size() == 1);
  CHECK(changes.left[0] == stone.square);
  CHECK(changes.shown[0].stone.key == stone.one.key);
  for (const Vec3 corner : {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{0, 1, 0}, Vec3{0, 0, 1}}) {
    const Vec3 mine = toVec3(changes.shown[0].at + rotate(changes.shown[0].turn, corner * changes.shown[0].stone.shape.scale));
    CHECK(length(mine - stone.pose.at(corner)) < 1e-3f);
  }
  CHECK(place.world.wake(keyOf(stone.square)) == thing); // it is one thing, however often it is woken
  CHECK_FALSE(place.world.things().alive(place.world.wake(keyOf({3, 4000, 4000})))); // nothing there
  CHECK_FALSE(place.world.things().alive(place.world.wake(handKey(5))));
}

TEST_CASE("world: pushed stones roll, come to rest on the ground, and stay") {
  Here place;
  std::vector<Entity> pushed;
  for (size_t k = 0; k < place.stones.size(); k += 9) {
    const GroundPiece::Stone &stone = place.stones[k];
    place.world.updateAndWait(kFrame, std::nullopt);
    const Entity thing = place.world.wake(keyOf(stone.square));
    pushed.push_back(thing);
    place.world.updateAndWait(kFrame, std::nullopt); // its ground comes
    const Vec3 from = stone.pose.at({0, 0.4f, 0}) + Vec3{0, 0, 6};
    place.world.push(Point(from), {0, 0, -12}, 4.0f * 2600.0f * 0.17f * std::pow(stone.one.size, 3.0f));
  }
  REQUIRE(place.settle() >= 0.0f);
  size_t moved = 0;
  for (size_t k = 0; k < pushed.size(); ++k) {
    const GroundPiece::Stone &stone = place.stones[9 * k];
    const Pose &pose = place.world.things().get<Pose>(pushed[k]);
    moved += length(pose.at - Point(stone.pose.foot)) > 0.3f ? 1 : 0;
    // Its middle is over the ground, and not far.
    const Vec3 middle = toVec3(pose.at + rotate(pose.turn, {0, 0.35f, 0}) * stone.one.size);
    const float over = middle.y - place.solid->height(middle.x, middle.z);
    CHECK(over > 0.0f);
    CHECK(over < 1.2f * stone.one.size);
  }
  CHECK(moved > pushed.size() / 2);
  // Nothing moves any more, and nobody is told of anything.
  place.world.takeChanges();
  for (int k = 0; k < 50; ++k) {
    place.world.updateAndWait(kFrame, std::nullopt);
  }
  const World::Changes none = place.world.takeChanges();
  CHECK(none.shown.empty());
  CHECK(none.left.empty());
}

TEST_CASE("world: the same pushes give the same world, to the last bit") {
  const auto run = [] {
    Here place;
    for (size_t k = 0; k < 6; ++k) {
      place.world.wake(keyOf(place.stones[3 * k].square));
    }
    place.world.updateAndWait(kFrame, std::nullopt);
    for (size_t k = 0; k < 6; ++k) {
      place.world.push(Point(place.stones[3 * k].pose.at({0, 0.4f, 0}) + Vec3{5, 0, 0}), {-10, 0, 0}, 3000.0f);
    }
    for (int k = 0; k < 400; ++k) {
      place.world.updateAndWait(kFrame, std::nullopt);
    }
    std::map<uint64_t, Pose> out;
    place.world.things().each<Pose>([&](Entity thing, Pose &pose) { out[place.world.things().keyOf(thing).value] = pose; });
    return out;
  };
  const auto a = run(), b = run();
  REQUIRE(a.size() == b.size());
  CHECK(a.size() >= 6);
  for (const auto &[key, pose] : a) {
    CHECK(b.at(key).at == pose.at);
    CHECK(b.at(key).turn == pose.turn);
  }
}

TEST_CASE("world: a stone that is struck hard comes loose, and one struck softly doesn't") {
  size_t loose = 0;
  for (const float speed : {0.3f, 6.0f, 10.0f, 15.0f, 25.0f}) {
    Here place;
    // The two nearest to each other.
    size_t a = 0, b = 1;
    float least = 1e9f;
    for (size_t i = 0; i < place.stones.size(); ++i) {
      for (size_t j = 0; j < place.stones.size(); ++j) {
        const float apart = length(place.stones[i].pose.foot - place.stones[j].pose.foot);
        if (i != j && apart < least && apart > 2.5f && place.stones[i].one.size >= place.stones[j].one.size) {
          least = apart;
          a = i;
          b = j;
        }
      }
    }
    const Entity thing = place.world.wake(keyOf(place.stones[a].square));
    place.world.updateAndWait(kFrame, std::nullopt);
    const Vec3 way = normalize(place.stones[b].pose.at({0, 0.3f, 0}) - place.stones[a].pose.at({0, 0.3f, 0}));
    const float mass = 2600.0f * 0.17f * std::pow(place.stones[a].one.size, 3.0f);
    for (float left = speed; left > 0.0f; left -= 5.0f) { // one push gives no more
      CHECK(place.world.push(Point(place.stones[a].pose.at({0, 0.3f, 0}) - way * 4.0f), way * 8.0f, std::min(left, 5.0f) * mass));
    }
    for (int k = 0; k < 270; ++k) {
      place.world.updateAndWait(kFrame, std::nullopt);
    }
    CHECK(place.world.things().alive(thing));
    const bool woken = place.world.things().alive(place.world.things().find(keyOf(place.stones[b].square)));
    CHECK_FALSE((woken && speed < 1.0f));
    loose += woken ? 1 : 0;
  }
  CHECK(loose >= 2); // some of them fly past
}

TEST_CASE("world: however hard the push, a stone isn't shot away") {
  Here place;
  const GroundPiece::Stone &stone = place.stones[4];
  const Entity thing = place.world.wake(keyOf(stone.square));
  place.world.updateAndWait(kFrame, std::nullopt);
  CHECK(place.world.push(Point(stone.pose.at({0, 0.4f, 0}) + Vec3{0, 0, 6}), {0, 0, -12}, 1e9f));
  const Point from = place.world.things().get<Pose>(thing).at;
  for (int k = 0; k < 9; ++k) {
    place.world.updateAndWait(kFrame, std::nullopt);
  }
  CHECK(length(place.world.things().get<Pose>(thing).at - from) < 1.5f);
}

TEST_CASE("world: a stone that has left doesn't come back with its piece of the ground") {
  Here place;
  const GroundPiece::Stone &stone = place.stones[12];
  const World::Walking standing{};
  Walk &walk = place.world.walk();
  walk.put(stone.one.x + 3.0f, stone.one.z);
  place.world.updateAndWait(kFrame, standing);
  const Entity thing = place.world.wake(keyOf(stone.square));
  place.world.push(Point(stone.pose.at({0, 0.4f, 0}) + Vec3{0, 0, 6}), {0, 0, -12}, 20.0f * 2600.0f * 0.17f * std::pow(stone.one.size, 3.0f));
  REQUIRE(place.settle(40.0f) >= 0.0f);
  const Pose lies = place.world.things().get<Pose>(thing);
  // Far away and back again.
  for (const float x : {stone.one.x > 0 ? -100.0f : 100.0f, stone.one.x + 3.0f}) {
    walk.put(x, stone.one.z);
    place.world.updateAndWait(kFrame, standing);
  }
  const GroundPiece piece = place.solid->piece(static_cast<int32_t>(std::floor(stone.one.x / 8)), static_cast<int32_t>(std::floor(stone.one.z / 8)));
  CHECK(std::ranges::any_of(piece.stones, [&](const auto &s) { return s.square == stone.square; })); // the land's rule still has it
  CHECK(place.world.things().get<Pose>(thing).at == lies.at);
  CHECK_FALSE(place.world.push(Point(stone.pose.foot + Vec3{0, 4.0f, 0}), {0, -3.9f, 0}, 1.0f)); // and there is nothing where it was
}

TEST_CASE("world: whoever walks against a small stone pushes it, and not a large one") {
  Here place;
  size_t light = 0;
  for (const GroundPiece::Stone &stone : place.stones) {
    const float mass = 2600.0f * 0.17f * std::pow(stone.one.size, 3.0f);
    light += mass < 50.0f ? 1 : 0;
  }
  CHECK(light == 0); // all of this meadow's weigh 400 kg and more
  place.world.walk().put(-40, 3);
  for (int k = 0; k < 3000; ++k) {
    const float turn = std::sin(static_cast<float>(k) * kFrame * 1.3f);
    place.world.updateAndWait(kFrame, World::Walking{{1.7f, 0, 1.7f * turn}});
  }
  CHECK(place.world.walk().feet().x > -20.0f);
  CHECK(place.world.things().size() == 0);
}

TEST_CASE("world: a heavy stone on a small one doesn't press it through the ground") {
  const KindShape::Shape slab{{{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0.5f, 0, 0.5f}, {-0.5f, 0, 0.5f}, {-0.5f, 0.2f, -0.5f}, {0.5f, 0.2f, -0.5f}, {0.5f, 0.2f, 0.5f}, {-0.5f, 0.2f, 0.5f}},
                              {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 5, 1, 0, 4, 5, 1, 6, 2, 1, 5, 6, 2, 7, 3, 2, 6, 7, 3, 4, 0, 3, 7, 4}, 0.0f, 0.2f, 0.6f};
  KindShape kind;
  kind.shapes = {slab};
  Physics physics({kind});
  GroundPiece piece; // 8 by 8 m, rough
  for (int k = 0; k <= 64; ++k) {
    for (int i = 0; i <= 64; ++i) {
      piece.places.push_back({0.125f * static_cast<float>(i), 0.03f * std::sin(static_cast<float>(i) * 1.7f) * std::cos(static_cast<float>(k) * 1.3f), 0.125f * static_cast<float>(k)});
    }
  }
  for (uint32_t k = 0; k < 64; ++k) {
    for (uint32_t i = 0; i < 64; ++i) {
      const uint32_t a = k * 65 + i, b = a + 65;
      piece.indices.insert(piece.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
    }
  }
  physics.add(*physics.prepare(piece), [](ThingKey) { return true; });
  // A slab of a few kilos; a block of tons put on it, more than once.
  const Physics::Body small = physics.addBody({0, 0, 0.35f}, {.at = {4, 0.05, 4}, .turn = {}, .velocity = {}, .spin = {}, .awake = true}, 1);
  const Physics::Body large = physics.addBody({0, 0, 3.0f}, {.at = {4, 0.3, 4}, .turn = {}, .velocity = {0, -3, 0}, .spin = {}, .awake = true}, 2);
  for (int step = 0; step < 600; ++step) {
    physics.step();
    if (step % 120 == 119) {
      physics.push(large, {0, -3.0f * physics.mass({0, 0, 3.0f}), 0}, physics.motion(large).at);
    }
  }
  CHECK(physics.motion(small).at.y > -0.1);
  CHECK(physics.motion(large).at.y > -0.1);
}
