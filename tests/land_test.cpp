#include <doctest/doctest.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/land_tiles.h>
#include <meridian/terrain/stone.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace meridian;

// A level plane to lay nets over; its sides wear a small even scan.
class Plane : public TileSource {
public:
  Plane() {
    along = {1, 0, 0};
    up = {0, 0, -1};
    out = {0, 1, 0};
    width = height = 100;
    floor = true;
    sides_ = SurfaceLevels(std::vector<SurfaceTexel>(64, {0.2f, 0.2f, 0.2f, 0.0f}), 8, 1.0f);
  }
  Look look(float, float) const override { return {0, 1}; }
  std::unique_ptr<Reader> reader() const override { return nullptr; }
  const SurfaceLevels &sides() const override { return sides_; }

private:
  SurfaceLevels sides_;
};

std::vector<float> corners(auto &&depth) {
  std::vector<float> out;
  for (int j = 0; j < kNetCorners; ++j) {
    for (int i = 0; i < kNetCorners; ++i) {
      out.push_back(depth(i - kNetAround, j - kNetAround));
    }
  }
  return out;
}

// How far `p` is from the net's surface.
float awayFrom(const TileNet &net, Vec3 p) {
  float nearest = 1e9f;
  const auto at = [&](size_t i) { return Vec3{net.vertices[net.indices[i]].x, net.vertices[net.indices[i]].y, net.vertices[net.indices[i]].z}; };
  for (size_t i = 0; i < net.indices.size(); i += 3) {
    const Vec3 a = at(i), ab = at(i + 1) - a, ac = at(i + 2) - a, ap = p - a, n = cross(ab, ac);
    const float nn = dot(n, n);
    if (nn > 0.0f) {
      const float v = dot(cross(ap, ac), n) / nn, w = dot(cross(ab, ap), n) / nn;
      if (v >= -1e-3f && w >= -1e-3f && v + w <= 1.001f) {
        nearest = std::min(nearest, std::abs(dot(ap, n)) / std::sqrt(nn));
      }
    }
    nearest = std::min(nearest, length(ap));
  }
  return nearest;
}

// The furthest `left` is from `right`, which begins `apart` further along, where they overlap.
float furthestApart(const TileNet &left, const TileNet &right, float apart) {
  float furthest = 0.0f;
  size_t shared = 0;
  for (const TileNet::Vertex &a : left.vertices) {
    if (std::abs(a.x - apart) < 0.0045f && a.z < -0.02f && a.z > -0.62f) {
      furthest = std::max(furthest, awayFrom(right, {a.x - apart, a.y, a.z}));
      ++shared;
    }
  }
  CHECK(shared >= static_cast<size_t>(kTileCells) / 2);
  return furthest;
}

bool sound(const TileNet &net) {
  const auto finite = [](const TileNet::Vertex &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
  return std::ranges::all_of(net.vertices, finite) && std::ranges::all_of(net.indices, [&](uint32_t i) { return i < net.vertices.size(); }) && net.indices.size() % 3 == 0;
}

} // namespace

TEST_CASE("land: a net covers a plane") {
  const Plane plane;
  TileNet net;
  CHECK(net.make(corners([](int, int) { return 1.003f; }), plane, 0, 0, 1.0f, 0.01f, false));
  CHECK(sound(net));
  // Its own cells and two around: two triangles each.
  CHECK(net.indices.size() / 3 >= 2u * kTileCells * kTileCells);
  for (const TileNet::Vertex &v : net.vertices) {
    const bool outer = std::min(v.x, -v.z) < -0.01f || std::max(v.x, -v.z) > 0.65f; // under the neighbours
    CHECK(std::abs(v.y - (outer ? 0.003f - kUnder * 0.01f : 0.003f)) < 1e-3f);
  }
}

TEST_CASE("land: a net leaves out what is not there") {
  const Plane plane;
  TileNet net;
  CHECK(net.make(corners([](int, int) { return kNothing; }), plane, 0, 0, 0, 0.002f, true));
  CHECK(net.indices.empty());
  // Half of it missing, in no order, at the finest size: nothing odd comes out.
  CHECK(net.make(corners([](int i, int j) { return (i * 7 + j * 13) % 3 == 0 ? kNothing : 1800.0f + 0.001f * static_cast<float>(i); }), plane, 0, 0, 1800, 0.002f, true));
  CHECK(sound(net));
  CHECK(net.make(corners([](int i, int) { return i < 32 ? kNothing : 0.5f; }), plane, 0, 0, 0.5f, 0.01f, false));
  CHECK(sound(net));
  CHECK(!net.indices.empty());
  for (const TileNet::Vertex &v : net.vertices) {
    CHECK(v.x > 0.30f);
  }
}

TEST_CASE("land: a step gets a side of its own") {
  const Plane plane;
  TileNet net;
  const auto step = corners([](int i, int) { return i < 32 ? 0.0f : 0.2f; });
  CHECK(net.make(step, plane, 0, 0, 0, 0.01f, true));
  CHECK(sound(net));
  const auto between = std::ranges::count_if(net.vertices, [](const TileNet::Vertex &v) { return v.y > 0.05f && v.y < 0.15f; });
  CHECK(between > 5 * kTileCells); // points all the way up, not one long triangle
  // A step deeper than any rock's stays open.
  CHECK(net.make(corners([](int i, int) { return i < 32 ? 0.0f : 50.0f; }), plane, 0, 0, 0, 0.01f, true));
  CHECK(sound(net));
  CHECK(std::ranges::none_of(net.vertices, [](const TileNet::Vertex &v) { return v.y > 1.0f && v.y < 49.0f; }));
}

TEST_CASE("land: a net has a largest size") {
  const Plane plane;
  TileNet net;
  // Three metres up and down between any two corners, at 2 mm.
  CHECK(!net.make(corners([](int i, int j) { return (i + j) % 2 == 0 ? 0.0f : 2.9f; }), plane, 0, 0, 0, 0.002f, false));
}

TEST_CASE("land: a net goes on in the next tile") {
  const Plane plane;
  const auto wavy = [](int i, int j) { return 0.05f * std::sin(0.21f * static_cast<float>(i)) + 0.04f * std::cos(0.17f * static_cast<float>(j)); };
  TileNet left, right;
  CHECK(left.make(corners(wavy), plane, 0, 0, 0, 0.01f, false));
  CHECK(right.make(corners([&](int i, int j) { return wavy(i + kTileCells, j); }), plane, 0.64f, 0, 0, 0.01f, false));
  CHECK(furthestApart(left, right, 0.64f) < 1e-4f);
}

TEST_CASE("land: steps go on in the next tile") {
  const Plane plane;
  const auto blocks = [](int i, int j) { return ((i / 9 + j / 7) % 3) * 0.12f + 0.0007f * static_cast<float>(i); };
  TileNet left, right;
  CHECK(left.make(corners(blocks), plane, 0, 0, 0, 0.01f, true));
  CHECK(right.make(corners([&](int i, int j) { return blocks(i + kTileCells, j); }), plane, 0.64f, 0, 0, 0.01f, true));
  CHECK(furthestApart(left, right, 0.64f) < 1e-4f);
}

TEST_CASE("land: rock is the same whenever it is asked for") {
  SurfaceScan scan;
  scan.size = 256;
  scan.metres = 2.0f;
  scan.texels.assign(size_t{256} * 256, {0.2f, 0.1f, 0.05f, 0.0f});
  const RockFace rock(RockRecipe{}, scan, 0.0f, 40.0f);
  RockFace::Memory one, other;
  for (int i = 0; i < 400; ++i) {
    const float x = 0.37f * static_cast<float>(i) - 60.0f, y = 5.0f + 0.07f * static_cast<float>(i);
    const RockPoint a = rock.at(x, y, {}, 0.01f, one);
    rock.at(-x, 40.0f - y, {}, 0.01f, other); // somewhere else in between
    const RockPoint b = rock.at(x, y, {}, 0.01f, other);
    CHECK(a.depth == b.depth);
    CHECK(a.colour == b.colour);
    CHECK(std::isfinite(a.depth));
    CHECK(a.depth > -8.0f);
    CHECK(a.depth < 4.0f);
    CHECK(a.colour.x >= 0.0f);
    CHECK(a.colour.x < 1.0f);
  }
}

TEST_CASE("land: a stream finds its way out of a pit") {
  const auto dir = std::filesystem::temp_directory_path() / "meridian_ground_test";
  std::filesystem::create_directories(dir);
  {
    std::ofstream(dir / "rock.json") << R"({"scan": "flat.surface"})";
    std::ofstream(dir / "land.ground.json") << R"({"rock": "rock.json", "streamFrom": 0.1, "layers": [{"surface": "flat.surface"}, {"surface": "flat.surface", "stream": [0.3, 0.5, 9, 10]}]})";
    std::ofstream scan(dir / "flat.surface", std::ios::binary);
    const uint32_t size = 64;
    const float metres = 1.0f;
    scan.write("MSF1", 4);
    scan.write(reinterpret_cast<const char *>(&size), 4);
    scan.write(reinterpret_cast<const char *>(&metres), 4);
    for (uint32_t i = 0; i < size * size; ++i) {
      const float texel[4] = {0.2f, 0.15f, 0.1f, 0.001f * static_cast<float>(i % 7)};
      scan.write(reinterpret_cast<const char *>(texel), sizeof(texel));
    }
  }
  // A valley that falls to the south, with a hole of 6 m in its floor and a bar behind it.
  constexpr uint32_t kSize = 256;
  std::vector<float> heights;
  for (uint32_t j = 0; j < kSize; ++j) {
    for (uint32_t i = 0; i < kSize; ++i) {
      const float x = 4.0f * (static_cast<float>(i) - 127.5f), z = 4.0f * (static_cast<float>(j) - 127.5f), hole = std::hypot(x, z) / 30.0f;
      heights.push_back(300.0f + 0.25f * std::abs(x) - 0.06f * z - 6.0f * std::exp(-hole * hole) + 3.0f * std::exp(-std::pow((z - 60.0f) / 12.0f, 2.0f)));
    }
  }
  const Heightfield land = quantizeHeightfield(heights, kSize, kSize, 4.0f);
  const GroundCover cover(land, dir / "land.ground.json", landRock(land, dir / "rock.json"));
  for (float z = -100.0f; z < 480.0f; z += 4.0f) { // through the hole, over the bar, and on
    float best = 0.0f;
    for (float x = -40.0f; x <= 40.0f; x += 2.0f) {
      best = std::max(best, cover.causes(x, z).stream);
    }
    CHECK(best > 0.4f); // the bed begins at less than half of that
  }
  CHECK(cover.causes(300.0f, 0.0f).stream == 0.0f);
  // What the GPU gets is what the CPU has.
  const std::vector<uint32_t> texels = cover.causeTexels();
  REQUIRE(texels.size() == size_t{cover.farWidth()} * cover.farHeight());
  const uint32_t row = cover.farHeight() * 3 / 4, column = cover.farWidth() / 2;
  const float x = (static_cast<float>(column) - 0.5f * static_cast<float>(cover.farWidth()) + 0.5f) * cover.farSpacing(), z = (static_cast<float>(row) - 0.5f * static_cast<float>(cover.farHeight()) + 0.5f) * cover.farSpacing();
  CHECK(static_cast<float>(texels[size_t{row} * cover.farWidth() + column] >> 24) / 255.0f == doctest::Approx(cover.causes(x, z).stream).epsilon(0.01));
  std::filesystem::remove_all(dir);
}

TEST_CASE("land: stones are closed bodies that look outward") {
  SurfaceScan scan;
  scan.size = 64;
  scan.metres = 1.0f;
  scan.texels.assign(size_t{64} * 64, {0.2f, 0.1f, 0.05f, 0.0f});
  const RockFace rock(RockRecipe{}, scan, 0.0f, 5.0f);
  const StoneSet set = makeStones(rock, 3, 30, 768, 28, 2);
  REQUIRE(set.stones.size() == 60);
  CHECK(set.stones[0].indices.size() > 2 * set.stones[1].indices.size());
  for (const StoneMesh &stone : set.stones) {
    CHECK(stone.indices.size() > 200);
    // Six times its volume, from its faces, and their sum, which is nothing if none is missing.
    float volume = 0.0f;
    Vec3 sum{};
    size_t outward = 0;
    for (size_t i = 0; i < stone.indices.size(); i += 3) {
      const StoneVertex &a = stone.vertices[stone.indices[i]], &b = stone.vertices[stone.indices[i + 1]], &c = stone.vertices[stone.indices[i + 2]];
      const Vec3 face = cross(b.position - a.position, c.position - a.position);
      volume += dot(a.position, cross(b.position, c.position));
      sum = sum + face;
      outward += dot(face, a.normal + b.normal + c.normal) > 0.0f;
    }
    CHECK(volume / 6.0f > 0.03f);
    CHECK(volume / 6.0f < 0.9f);
    CHECK(length(sum) < 1e-3f);
    CHECK(outward > stone.indices.size() / 3 * 92 / 100);
    for (const StoneVertex &v : stone.vertices) {
      CHECK(v.u >= 0.0f);
      CHECK(v.u <= 1.0f);
      CHECK(v.v >= 0.0f);
      CHECK(v.v <= 1.0f);
    }
  }
}

TEST_CASE("land: the shaders' numbers are the CPU's") {
  std::stringstream text;
  text << std::ifstream(std::filesystem::path(MERIDIAN_SHADER_DIR) / "land" / "land_tile.comp").rdbuf();
  const std::string shader = text.str();
  const auto number = [&](const std::string &name) {
    std::smatch found;
    REQUIRE(std::regex_search(shader, found, std::regex("\\b" + name + " = ([0-9.]+)")));
    return std::stof(found[1]);
  };
  CHECK(number("kCells") == kTileCells);
  CHECK(number("kEach") == kTexelsPerCell);
  CHECK(number("kNetAround") == kNetAround);
  CHECK(number("kSheetSize") == doctest::Approx(RockWall::kSize));
  CHECK(number("kSheetSpacing") == doctest::Approx(RockSheet::kSpacing));
  CHECK(number("kSheetAround") == RockSheet::kAround);
}
