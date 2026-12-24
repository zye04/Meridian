#include <meridian/terrain/ground_around.h>
#include <meridian/terrain/solid_ground.h>
#include <meridian/terrain/stands.h>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <tuple>
#include <unistd.h>

using namespace meridian;

namespace {

using Square = std::tuple<size_t, int32_t, int32_t>;

// Gently rolling land with large stones, and grass that keeps off them.
struct Meadow {
  std::filesystem::path root = std::filesystem::temp_directory_path() / ("meridian-stands-test-" + std::to_string(getpid()));
  std::shared_ptr<const Land> land;
  Meadow() {
    for (const char *folder : {"content/kinds", "content/rocks", "content/places", "assets"}) {
      std::filesystem::create_directories(root / folder);
    }
    write("content/rocks/plain.json", R"({"scan": "flat.surface"})");
    write("content/kinds/stone.json", R"({"id": "stone", "model": "s.gltf", "size": [1, 3], "solid": true, "origin": {"from": "own", "licence": "own"}})");
    write("content/kinds/grass.json", R"({"id": "grass", "model": "g.gltf", "origin": {"from": "own", "licence": "own"}})");
    write("content/places/here.json", R"({"name": "here", "heights": "here.height", "rock": "plain.json", "layers": [{"surface": "flat.surface"}],
      "stands": [{"layer": 3, "kind": "stone", "every": 5, "often": 0.5}, {"layer": 8, "kind": "grass", "every": 0.8, "often": 0.6, "by": "stone", "beside": 0.5}]})");
    std::ofstream scan(root / "assets/flat.surface", std::ios::binary);
    const uint32_t size = 64;
    const float metres = 1.0f, texel[4] = {0.2f, 0.15f, 0.1f, 0.0f};
    scan.write("MSF1", 4).write(reinterpret_cast<const char *>(&size), 4).write(reinterpret_cast<const char *>(&metres), 4);
    for (uint32_t i = 0; i < size * size; ++i) {
      scan.write(reinterpret_cast<const char *>(texel), sizeof(texel));
    }
    scan.close();
    std::vector<float> heights(128 * 128);
    for (size_t k = 0; k < heights.size(); ++k) {
      heights[k] = 100.0f + 2.0f * std::sin(0.1f * static_cast<float>(k % 128)) * std::cos(0.07f * static_cast<float>(k / 128));
    }
    saveHeightfield(quantizeHeightfield(heights, 128, 128, 2.0f), root / "assets/here.height");
    land = Land::open(root / "content/places/here.json", root / "assets");
  }
  ~Meadow() {
    land.reset();
    std::filesystem::remove_all(root);
  }
  void write(const std::string &name, const std::string &text) const { std::ofstream(root / name) << text; }
};

} // namespace

TEST_CASE("stands: cells side by side hold what the whole does, each thing once") {
  const Meadow meadow;
  const Stands stands(meadow.land, {0.6f, 0.2f});
  for (const size_t kind : {0, 1}) {
    std::set<Square> whole, parts;
    size_t taken = 0;
    stands.within(kind, -64, -64, 64, 64, [&](const Standing &one) { whole.insert({one.kind, one.i, one.j}); });
    for (float z = -64; z < 64; z += 32) {
      for (float x = -64; x < 64; x += 32) {
        stands.within(kind, x, z, x + 32, z + 32, [&](const Standing &one) {
          CHECK(one.x >= x);
          CHECK(one.x < x + 32);
          parts.insert({one.kind, one.i, one.j});
          ++taken;
        });
      }
    }
    CHECK(whole.size() > 100);
    CHECK(parts == whole);
    CHECK(taken == whole.size());
  }
}

TEST_CASE("stands: a square always holds the same") {
  const Meadow meadow;
  const Stands a(meadow.land, {0.6f, 0.2f}), b(meadow.land, {0.6f, 0.2f});
  for (int32_t i = -10; i < 10; ++i) {
    const auto one = a.at(0, i, 3), again = b.at(0, i, 3);
    REQUIRE(one.has_value() == again.has_value());
    if (one) {
      CHECK(one->x == again->x);
      CHECK(one->size == again->size);
      CHECK(one->size >= 1.0f);
      CHECK(one->size <= 3.01f);
      CHECK(one->own() < 1u << 24);
      CHECK(one->own() == again->own());
    }
  }
}

TEST_CASE("stands: nothing grows under a large stone, and nothing stands off the land") {
  const Meadow meadow;
  const Stands stands(meadow.land, {0.6f, 0.2f});
  std::vector<Standing> stones;
  stands.within(0, -64, -64, 64, 64, [&](const Standing &one) { stones.push_back(one); });
  size_t under = 0;
  stands.within(1, -60, -60, 60, 60, [&](const Standing &one) {
    for (const Standing &stone : stones) {
      under += std::hypot(one.x - stone.x, one.z - stone.z) < 0.7f * 0.6f * stone.size ? 1 : 0;
    }
  });
  CHECK(under == 0);
  size_t off = 0;
  stands.within(0, -400, -400, 400, 400, [&](const Standing &one) { off += std::abs(one.x) > 128 || std::abs(one.z) > 128 ? 1 : 0; });
  CHECK(off == 0);
}

namespace {

// The highest of the ground at a place; -1e9 where there is none.
float standOn(const GroundPiece &piece, float x, float z) {
  float best = -1e9f;
  for (size_t t = 0; t < piece.indices.size(); t += 3) {
    const Vec3 a = piece.from + piece.places[piece.indices[t]], b = piece.from + piece.places[piece.indices[t + 1]], c = piece.from + piece.places[piece.indices[t + 2]];
    const float whole = (b.x - a.x) * (c.z - a.z) - (c.x - a.x) * (b.z - a.z);
    if (std::abs(whole) < 1e-9f) {
      continue;
    }
    const float v = ((x - a.x) * (c.z - a.z) - (c.x - a.x) * (z - a.z)) / whole, w = ((b.x - a.x) * (z - a.z) - (x - a.x) * (b.z - a.z)) / whole;
    if (v >= -1e-4f && w >= -1e-4f && v + w <= 1.0001f) {
      best = std::max(best, a.y + v * (b.y - a.y) + w * (c.y - a.y));
    }
  }
  return best;
}

SolidGround solidGround(const Meadow &meadow) {
  KindShape stone, grass;
  stone.shapes.push_back({{{-0.5f, 0, -0.5f}, {0.5f, 0, -0.5f}, {0, 0, 0.5f}, {0, 1, 0}}, {0, 1, 3, 1, 2, 3, 2, 0, 3, 0, 2, 1}, 0.0f, 1.0f, 0.6f});
  stone.radius = 0.6f;
  grass.radius = 0.2f;
  return SolidGround(meadow.land, {stone, grass});
}

} // namespace

TEST_CASE("solid ground: there is ground everywhere, where the land is, and neighbours meet") {
  const Meadow meadow;
  const SolidGround ground = solidGround(meadow);
  const GroundPiece piece = ground.piece(0, 0), east = ground.piece(1, 0), south = ground.piece(0, 1);
  RockFace::Memory memory;
  float off = 0.0f, up = 1.0f;
  for (float z = 0.05f; z < 8.0f; z += 0.35f) {
    for (float x = 0.05f; x < 8.0f; x += 0.35f) {
      const LandFrame frame = landFrame(meadow.land->levels(), x, z, 0.0f);
      const Vec3 finest = Vec3{x, frame.land, z} + frame.out * meadow.land->cover().at(x, z, meadow.land->levels(), frame, 0.02f, memory).height;
      off = std::max(off, std::abs(standOn(piece, finest.x, finest.z) - finest.y));
    }
  }
  CHECK(off < 0.03f);
  for (float along = 0.1f; along < 8.0f; along += 0.3f) {
    CHECK(std::abs(standOn(piece, 7.999f, along) - standOn(east, 8.001f, along)) < 0.04f);
    CHECK(std::abs(standOn(piece, along, 7.999f) - standOn(south, along, 8.001f)) < 0.04f);
  }
  for (size_t t = 0; t < piece.indices.size(); t += 3) {
    const Vec3 a = piece.places[piece.indices[t]], b = piece.places[piece.indices[t + 1]], c = piece.places[piece.indices[t + 2]];
    up = std::min(up, normalize(cross(b - a, c - a)).y);
  }
  CHECK(up > 0.0f); // on gentle land all of it looks up
}

TEST_CASE("solid ground: every solid stone is in one piece, foot in the ground, and a piece is always the same") {
  const Meadow meadow;
  const SolidGround ground = solidGround(meadow);
  const Stands stands(meadow.land, {0.6f, 0.2f});
  std::set<Square> whole, parts;
  size_t taken = 0;
  stands.within(0, -32, -32, 32, 32, [&](const Standing &one) { whole.insert({one.kind, one.i, one.j}); });
  for (int32_t j = -4; j < 4; ++j) {
    for (int32_t i = -4; i < 4; ++i) {
      const GroundPiece piece = ground.piece(i, j);
      for (const GroundPiece::Stone &stone : piece.stones) {
        parts.insert({stone.one.kind, stone.one.i, stone.one.j});
        ++taken;
        CHECK(std::abs(stone.pose.at({0, 0, 0}).y - meadow.land->levels().at(stone.one.x, stone.one.z, 0).height) < 0.1f);
        CHECK(length(stone.pose.at({0, 1, 0}) - stone.pose.at({0, 0, 0})) == doctest::Approx(stone.one.size));
      }
    }
  }
  CHECK(!whole.empty());
  CHECK(parts == whole);
  CHECK(taken == whole.size());
  const GroundPiece a = ground.piece(2, -1), b = ground.piece(2, -1);
  REQUIRE(a.places.size() == b.places.size());
  CHECK(a.places.back().y == b.places.back().y);
  CHECK(a.indices == b.indices);
}

TEST_CASE("ground around: whoever walks always has ground, and what is left behind goes once") {
  const Meadow meadow;
  GroundAround around(std::make_shared<const SolidGround>(solidGround(meadow)), 12.0f, 3);
  Vec3 at{4, 0, 4};
  CHECK_FALSE(around.ready(at, 4));
  around.wait(at, 12);
  std::set<GroundAround::Square> here;
  const auto take = [&](const GroundAround::Change &change) {
    for (const auto &square : change.gone) {
      CHECK(here.erase(square) == 1);
    }
    for (const auto &piece : change.come) {
      CHECK(here.insert({piece->i, piece->j}).second);
    }
  };
  take(around.follow(at, at));
  CHECK(around.ready(at, 12));
  CHECK(here.size() >= 9);
  for (int step = 0; step < 60; ++step) { // to and fro
    at.x += step < 40 ? 1.0f : -1.0f;
    around.wait(at, 3);
    take(around.follow(at, at + Vec3{2, 0, 0}));
    CHECK(around.ready(at, 3));
    CHECK(here.size() < 60);
  }
  // A jump: nothing of before is left.
  at = {-90, 0, -90};
  around.wait(at, 12);
  take(around.follow(at, at));
  CHECK(around.ready(at, 12));
  for (const auto &[i, j] : here) {
    CHECK(std::hypot(static_cast<float>(i) * 8 + 4 - at.x, static_cast<float>(j) * 8 + 4 - at.z) < 30.0f);
  }
}
