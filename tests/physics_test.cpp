#include "meadow.h"

#include <meridian/physics/walk.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

using namespace meridian;

namespace {

constexpr float kStep = 1.0f / 100.0f;

// One piece of 8 by 8 m whose height hangs on x alone, as a net of cells `cell` wide.
template <typename Height>
GroundPiece strip(Height &&height, float cell = 0.1f) {
  GroundPiece piece;
  const int n = static_cast<int>(std::lround(8.0f / cell));
  for (int k = 0; k <= n; ++k) {
    for (int i = 0; i <= n; ++i) {
      const float x = static_cast<float>(i) * cell;
      piece.places.push_back({x, height(x), static_cast<float>(k) * cell});
    }
  }
  for (int k = 0; k < n; ++k) {
    for (int i = 0; i < n; ++i) {
      const auto a = static_cast<uint32_t>(k * (n + 1) + i), b = a + static_cast<uint32_t>(n) + 1;
      piece.indices.insert(piece.indices.end(), {a, b, a + 1, a + 1, b, b + 1});
    }
  }
  return piece;
}

struct OnStrip {
  Physics physics{{}};
  Walker walker{physics, {}};
  OnStrip(const GroundPiece &piece, Vec3 feet) {
    physics.add(*physics.prepare(piece), [](ThingKey) { return true; });
    walker.put(feet);
  }
  Vec3 go(Vec3 want, float seconds, float jump = 0.0f) {
    for (float t = 0.0f; t < seconds; t += kStep) {
      walker.move(want, t == 0.0f ? jump : 0.0f, kStep);
    }
    return walker.feet();
  }
};

} // namespace

TEST_CASE("walker: stands still on a slope one can walk on, for as long as it likes") {
  OnStrip on(strip([](float x) { return 0.7f * x; }), {4.0f, 2.9f, 4.0f}); // 35 degrees
  const Vec3 before = on.go({}, 1.0f), after = on.go({}, 10.0f);
  CHECK(on.walker.onGround());
  CHECK(length(after - before) < 0.005f);
}

TEST_CASE("walker: climbs a slope of 35 degrees and slides down one of 60") {
  OnStrip gentle(strip([](float x) { return 0.7f * x; }), {2.0f, 1.45f, 4.0f});
  const float far = gentle.go({1.4f, 0, 0}, 2.0f).x;
  CHECK(far > 3.5f);
  CHECK(far < 4.3f); // slower than on the level
  OnStrip steep(strip([](float x) { return std::max(0.0f, 1.73f * (x - 4.0f)); }), {3.0f, 0.02f, 4.0f});
  CHECK(steep.go({1.4f, 0, 0}, 5.0f).y < 0.3f);
}

TEST_CASE("walker: steps on what is 30 cm high, stops at 60, and gets there with a jump") {
  const auto ledge = [](float high) { return strip([high](float x) { return x < 4.0f ? 0.0f : high; }, 0.05f); };
  OnStrip low(ledge(0.3f), {3.0f, 0.02f, 4.0f}), high(ledge(0.6f), {3.0f, 0.02f, 4.0f});
  const Vec3 up = low.go({1.4f, 0, 0}, 2.0f);
  CHECK(up.y == doctest::Approx(0.3f).epsilon(0.1));
  CHECK(up.x > 5.0f);
  const Vec3 below = high.go({1.4f, 0, 0}, 2.0f);
  CHECK(below.y < 0.1f);
  CHECK(below.x < 4.0f);
  CHECK(high.go({1.4f, 0, 0}, 1.5f, 3.6f).y == doctest::Approx(0.6f).epsilon(0.1));
}

TEST_CASE("walker: falls where there is nothing") {
  OnStrip on(strip([](float) { return 0.0f; }), {4.0f, 3.0f, 4.0f});
  CHECK_FALSE(on.walker.onGround());
  CHECK(on.go({}, 0.3f).y == doctest::Approx(3.0f - 0.5f * 9.81f * 0.09f).epsilon(0.05));
  CHECK(on.go({}, 1.0f).y == doctest::Approx(0.0f).epsilon(0.05));
}

namespace {

struct OnMeadow {
  test::Meadow meadow;
  std::shared_ptr<const SolidGround> solid = std::make_shared<const SolidGround>(test::solidGround(meadow));
  KeptGround ground{solid};
  Walk walk{ground};
  void go(Vec3 want, bool wait) {
    const KeptGround::Centre centre = walk.centre(want);
    ground.follow({&centre, 1}, [](ThingKey) { return true; }, wait);
    walk.move(want, 0.0f, kStep);
  }
};

} // namespace

TEST_CASE("walk: across the meadow on the ground, around its stones, the eye calm above") {
  OnMeadow on;
  on.walk.put(-40.0f, 3.0f);
  on.go({}, true); // waits, so that this test doesn't hang on how fast threads are
  REQUIRE(on.walk.ready());
  const Stands stands(on.meadow.land, {0.6f, 0.2f});
  std::vector<Standing> stones;
  stands.within(0, -64, -64, 64, 64, [&](const Standing &one) { stones.push_back(one); });
  float under = 0.0f, over = 0.0f, jerk = 0.0f, last = on.walk.eye().y, speed = 0.0f;
  size_t inside = 0;
  for (int step = 0; step < 4000; ++step) {
    const float turn = std::sin(static_cast<float>(step) * kStep * 1.3f); // to and fro, as one goes around things
    on.go({1.7f, 0, 1.7f * turn}, true);
    const Vec3 feet = on.walk.feet();
    const float off = feet.y - on.solid->height(feet.x, feet.z), now = (on.walk.eye().y - last) / kStep;
    under = std::min(under, off);
    over = std::max(over, off);
    jerk = std::max(jerk, std::abs(now - speed));
    last = on.walk.eye().y;
    speed = now;
    for (const Standing &stone : stones) {
      inside += std::hypot(feet.x - stone.x, feet.z - stone.z) < 0.25f * stone.size ? 1 : 0;
    }
  }
  CHECK(on.walk.feet().x > 0.0f);
  CHECK(under > -0.15f);
  CHECK(over < 0.6f);
  CHECK(inside == 0);
  CHECK(jerk < 0.6f);
}

TEST_CASE("walk: nobody falls while the ground isn't there yet") {
  OnMeadow on;
  on.walk.put(10.0f, 10.0f);
  const auto near = [&] { return std::abs(on.walk.feet().y - on.solid->height(on.walk.feet().x, on.walk.feet().z)) < 0.5f; };
  for (int step = 0; step < 5; ++step) {
    on.go({5, 0, 0}, false);
    CHECK((!on.walk.ready() || near()));
  }
  on.go({}, true);
  CHECK(on.walk.ready());
  CHECK(near());
}
