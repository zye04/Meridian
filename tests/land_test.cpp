#include <doctest/doctest.h>
#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/land_tiles.h>
#include <meridian/terrain/stone.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace meridian;

// Level land with something of such a height on it.
std::vector<TileCorner> corners(auto &&height) {
  std::vector<TileCorner> out;
  const uint32_t up = packRockNormal({0, 1, 0});
  for (int j = 0; j < kNetCorners; ++j) {
    for (int i = 0; i < kNetCorners; ++i) {
      out.push_back({height(i - kNetAround, j - kNetAround), 0.0f, up});
    }
  }
  return out;
}

// A scan with some relief, written as a file; and a description of a land that uses it.
std::filesystem::path writeLand(const std::string &name, const std::string &layers) {
  const auto dir = std::filesystem::temp_directory_path() / name;
  std::filesystem::create_directories(dir);
  std::ofstream(dir / "rock.json") << R"({"scan": "flat.surface"})";
  std::ofstream(dir / "land.ground.json") << R"({"rock": "rock.json", "streamFrom": 0.1, "layers": [)" + layers + "]}";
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
  return dir;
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
  CHECK(shared >= static_cast<size_t>(kTileCells) / 4);
  return furthest;
}

bool sound(const TileNet &net) {
  const auto finite = [](const TileNet::Vertex &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
  return std::ranges::all_of(net.vertices, finite) && std::ranges::all_of(net.indices, [&](uint32_t i) { return i < net.vertices.size(); }) && net.indices.size() % 3 == 0;
}

} // namespace

TEST_CASE("land: a net covers a plane") {
  TileNet net;
  CHECK(net.make(corners([](int, int) { return 0.003f; }), 0.0f, 0.01f));
  CHECK(sound(net));
  // A plane needs few: every fourth corner, and one beyond on every side.
  CHECK(net.indices.size() / 3 == 2u * 18 * 18);
  TileNet rough; // something on it, and it has its own cells and two around: two triangles each
  CHECK(rough.make(corners([](int i, int j) { return i == 20 && j == 20 ? 0.02f : 0.003f; }), 0.0f, 0.01f));
  CHECK(sound(rough));
  CHECK(rough.indices.size() / 3 >= 2u * kTileCells * kTileCells);
  for (const TileNet::Vertex &v : net.vertices) {
    const bool outer = std::min(v.x, -v.z) < -0.01f || std::max(v.x, -v.z) > 0.65f; // under the neighbours
    CHECK(std::abs(v.y - (outer ? 0.003f - kUnder * 0.01f : 0.003f)) < 1e-3f);
    // Its place on the tile is where it lies.
    CHECK(std::abs(static_cast<float>(v.cell & 0xffffu) / 65535.0f * TileNet::kCellSpan + TileNet::kCellFrom - v.x / 0.01f) < 0.01f);
    CHECK(std::abs(static_cast<float>(v.cell >> 16) / 65535.0f * TileNet::kCellSpan + TileNet::kCellFrom + v.z / 0.01f) < 0.01f);
  }
}

TEST_CASE("land: a step gets a side of its own") {
  TileNet net;
  CHECK(net.make(corners([](int i, int) { return i < 32 ? 0.0f : 0.2f; }), 0.0f, 0.01f));
  CHECK(sound(net));
  const auto between = std::ranges::count_if(net.vertices, [](const TileNet::Vertex &v) { return v.y > 0.05f && v.y < 0.15f; });
  CHECK(between > 5 * kTileCells); // points all the way up, not one long triangle
  // What is no number, or no rock's, is no tile.
  CHECK(!net.make(corners([](int i, int) { return i < 32 ? 0.0f : 50.0f; }), 0.0f, 0.01f));
  CHECK(!net.make(corners([](int i, int) { return i == 40 ? std::nanf("") : 0.0f; }), 0.0f, 0.01f));
}

TEST_CASE("land: things stand out of a slope the way it says") {
  // 45 degrees up to the east; out of it is level, to the west.
  std::vector<TileCorner> slope = corners([](int, int) { return 0.05f; });
  for (int k = 0; k < static_cast<int>(slope.size()); ++k) {
    slope[static_cast<size_t>(k)].land = 0.01f * static_cast<float>(k % kNetCorners - kNetAround);
    slope[static_cast<size_t>(k)].out = packRockNormal({-1, 0, 0});
  }
  TileNet net;
  CHECK(net.make(slope, 0.0f, 0.01f));
  CHECK(sound(net));
  for (const TileNet::Vertex &v : net.vertices) {
    const float east = (static_cast<float>(v.cell & 0xffffu) / 65535.0f * TileNet::kCellSpan + TileNet::kCellFrom) * 0.01f;
    if (std::min(east, -v.z) > -0.01f && std::max(east, -v.z) < 0.65f) { // not those under the neighbours
      CHECK(v.x == doctest::Approx(east - 0.05f).epsilon(0.01));
      CHECK(v.y == doctest::Approx(east).epsilon(0.01));
    }
  }
}

TEST_CASE("land: a net has a largest size") {
  TileNet net;
  // Three metres up and down between any two corners, at 2 mm.
  CHECK(!net.make(corners([](int i, int j) { return (i + j) % 2 == 0 ? 0.0f : 2.9f; }), 0.0f, 0.002f));
}

TEST_CASE("land: a net goes on in the next tile") {
  const auto wavy = [](int i, int j) { return 0.05f * std::sin(0.21f * static_cast<float>(i)) + 0.04f * std::cos(0.17f * static_cast<float>(j)); };
  const auto blocks = [](int i, int j) { return static_cast<float>(((i + 9) / 9 + (j + 7) / 7) % 3) * 0.12f + 0.0007f * static_cast<float>(i); };
  for (const bool steps : {false, true}) {
    const auto height = [&](int i, int j) { return steps ? blocks(i, j) : wavy(i, j); };
    TileNet left, right;
    CHECK(left.make(corners(height), 0.0f, 0.01f));
    CHECK(right.make(corners([&](int i, int j) { return height(i + kTileCells, j); }), 0.0f, 0.01f));
    CHECK(furthestApart(left, right, 0.64f) < 1e-4f);
  }
}

TEST_CASE("land: heights halve and stay where they are") {
  std::vector<float> heights;
  for (int j = 0; j < 128; ++j) {
    for (int i = 0; i < 128; ++i) {
      heights.push_back(100.0f + 0.5f * static_cast<float>(i) - 0.25f * static_cast<float>(j));
    }
  }
  const Heightfield land = quantizeHeightfield(heights, 128, 128, 2.0f);
  const HeightLevels levels(land);
  CHECK(levels.levels().size() == 4); // the smallest is 8 wide
  for (const float wide : {0.0f, 3.0f, 8.0f, 11.0f}) { // a plane is the same plane at any width
    const HeightLevels::Point p = levels.at(13.7f, -21.3f, wide);
    CHECK(p.height == doctest::Approx(100.0f + 0.25f * 13.7f + 0.25f * 63.5f + 0.125f * 21.3f).epsilon(1e-4));
    CHECK(p.riseX == doctest::Approx(0.25f).epsilon(0.01));
    CHECK(p.riseZ == doctest::Approx(-0.125f).epsilon(0.01));
  }
}

// One surface: a tile twice as coarse lies where the finer one does. Any relief that is there at
// one size and gone at another shows here, wherever it is in the recipe.
TEST_CASE("land: the same shape at every level of detail") {
  const auto dir = writeLand("meridian_level_test", R"({"surface": "flat.surface"})");
  constexpr uint32_t kSize = 256;
  std::vector<float> heights;
  for (uint32_t j = 0; j < kSize; ++j) { // hills with cliffs of some 60 degrees between them
    for (uint32_t i = 0; i < kSize; ++i) {
      const float x = static_cast<float>(i) - 127.5f, z = static_cast<float>(j) - 127.5f;
      heights.push_back(300.0f + 14.0f * std::tanh(0.12f * (x + 9.0f * std::sin(0.05f * z))) + 3.0f * std::sin(0.04f * z));
    }
  }
  const Heightfield land = quantizeHeightfield(heights, kSize, kSize, 1.0f);
  const GroundCover cover(land, dir / "land.ground.json");
  const HeightLevels levels(land);
  const LandShape shape(cover, levels);
  // A tile, and the four times finer quarter of it that would take its place.
  const auto net = [&](float x, float z, float cell) {
    RockFace::Memory memory;
    std::vector<TileCorner> grid;
    for (int j = 0; j < kNetCorners; ++j) {
      for (int i = 0; i < kNetCorners; ++i) {
        grid.push_back(shape.corner(x + static_cast<float>(i - kNetAround) * cell, z - static_cast<float>(j - kNetAround) * cell, cell, memory));
      }
    }
    TileNet made;
    CHECK(made.make(grid, 300.0f, cell));
    return made;
  };
  struct Swap {
    bool steep;
    float cell, half, most;
  };
  std::vector<std::future<Swap>> swaps;
  for (const bool steep : {false, true}) {
    for (const float cell : {0.032f, 0.064f, 0.128f, 0.256f, 0.512f}) {
      swaps.push_back(std::async(std::launch::async, [&, steep, cell] {
        const float x = (steep ? 0.0f : 60.0f) - 32.0f * cell, z = 32.0f * cell;
        const TileNet coarse = net(x, z, cell), fine = net(x + 16.0f * cell, z - 16.0f * cell, 0.5f * cell);
        std::vector<float> apart;
        for (size_t k = 0; k < fine.vertices.size(); k += std::max<size_t>(fine.vertices.size() / 400, 1)) {
          const TileNet::Vertex &v = fine.vertices[k];
          const float east = static_cast<float>(v.cell & 0xffffu) / 65535.0f * TileNet::kCellSpan + TileNet::kCellFrom, north = static_cast<float>(v.cell >> 16) / 65535.0f * TileNet::kCellSpan + TileNet::kCellFrom;
          if (std::min(east, north) > 4.0f && std::max(east, north) < 60.0f) {
            apart.push_back(awayFrom(coarse, {v.x + 16.0f * cell, v.y, v.z - 16.0f * cell}) / cell);
          }
        }
        std::ranges::sort(apart);
        return Swap{steep, cell, apart[apart.size() / 2], apart[apart.size() * 97 / 100]};
      }));
    }
  }
  for (std::future<Swap> &swap : swaps) { // a cell is about four pixels where it is swapped (LandStream::visit)
    const auto [steep, cell, half, most] = swap.get();
    CAPTURE(steep);
    CAPTURE(cell);
    // Edges of rock are as round as the triangles are large, and cracks narrower than those are gone.
    // On open land triangles may lie a quarter of a cell off (TileNet::make): texels have the rest.
    CHECK(half < (steep ? 0.2f : 0.06f));
    CHECK(most < (steep ? 0.8f : 0.27f));
    MESSAGE(std::string(steep ? "cliff " : "open "), cell, " m: half ", half, ", 97 % ", most, " cells");
  }
  std::filesystem::remove_all(dir);
}

TEST_CASE("land: rock is the same whenever it is asked for") {
  SurfaceScan scan;
  scan.size = 256;
  scan.metres = 2.0f;
  scan.texels.assign(size_t{256} * 256, {0.2f, 0.1f, 0.05f, 0.0f});
  const RockFace rock(RockRecipe{}, wearOf(RockRecipe{}, scan), 0.0f, 40.0f);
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

TEST_CASE("land: formations lie one above the other, in their own colours") {
  SurfaceScan scan;
  scan.size = 256;
  scan.metres = 2.0f;
  scan.texels.assign(size_t{256} * 256, {0.2f, 0.1f, 0.05f, 0.0f});
  RockRecipe recipe;
  recipe.formations = {{"low", 0.0f, 0.0f, {{{0.4f, 0.4f, 0.4f}, 1.0f}}}, {"high", 200.0f, 20.0f, {{{0.2f, 0.1f, 0.1f}, 3.0f}, {{0.4f, 0.1f, 0.1f}, 1.0f}}}};
  const RockFace rock(recipe, wearOf(recipe, scan), -50.0f, 1200.0f);
  const Vec3 mean = rock.meanColour();
  const auto over = [&](float height, float half) {
    const Vec3 tint = rock.band(height, half).tint;
    return Vec3{mean.x * tint.x, mean.y * tint.y, mean.z * tint.z};
  };
  // (thin beds are a fifth darker)
  const Vec3 low = over(60.0f, 100.0f), high = over(700.0f, 450.0f);
  CHECK(low.x == doctest::Approx(low.z).epsilon(0.01)); // grey, and below where it begins too
  CHECK(low.x == doctest::Approx(0.38f).epsilon(0.06));
  CHECK(high.x / high.y == doctest::Approx(2.5f).epsilon(0.08)); // three parts of 2 and one of 4
  CHECK(high.y == doctest::Approx(0.095f).epsilon(0.06));
  CHECK(over(178.0f, 1.0f).x == doctest::Approx(over(178.0f, 1.0f).z).epsilon(0.01));
}

TEST_CASE("land: rubble has the colour of the rock it broke from, further up") {
  const auto dir = writeLand("meridian_fallen_test", R"({"surface": "flat.surface", "ofBeds": 1})");
  constexpr uint32_t kWidth = 1024, kHeight = 128;
  std::vector<float> heights; // to the east: a long fall of 17 degrees, a slope of 30, a wall of 60 only in the southern half, a plain
  for (uint32_t j = 0; j < kHeight; ++j) {
    for (uint32_t i = 0; i < kWidth; ++i) {
      const float x = 2.0f * static_cast<float>(i) - 1700.0f, slope = 0.3f * std::min(x, 0.0f) + 0.577f * std::clamp(x, 0.0f, 200.0f), wall = j < kHeight / 2 ? 0.0f : 1.732f * std::clamp(x - 200.0f, 0.0f, 60.0f);
      heights.push_back(600.0f + slope + wall);
    }
  }
  const Heightfield land = quantizeHeightfield(heights, kWidth, kHeight, 2.0f);
  RockRecipe rock = loadRockRecipe(dir / loadGroundRecipe(dir / "land.ground.json").rock);
  rock.dip = {0.0f, 0.0f};
  rock.formations = {{"grey", 0.0f, 0.0f, {{{0.3f, 0.3f, 0.3f}, 1.0f}}}, {"red", 725.0f, 0.0f, {{{0.3f, 0.1f, 0.1f}, 1.0f}}}};
  const CookStore store(dir / "cooked");
  const GroundCover cover(land, loadGroundRecipe(dir / "land.ground.json"), rock, dir, &store), again(land, loadGroundRecipe(dir / "land.ground.json"), rock, dir, &store);
  const auto redness = [&](float x, float z) { const Vec3 c = cover.fallen(x + 1700.0f - 1024.0f, z); return c.x / c.y; }; // x as above
  CHECK(redness(180.0f, 64.0f) > 2.0f);                                 // under the wall: red on grey rock
  CHECK(redness(180.0f, -64.0f) == doctest::Approx(1.0f).epsilon(0.05)); // where there is none: its own
  CHECK(cover.fallenTexels() == again.fallenTexels());
  uint32_t least = 255, most = 0; // where hardly a grain comes to, too
  for (const uint32_t c : cover.fallenTexels()) {
    least = std::min(least, c & 255u);
    most = std::max(most, c & 255u);
  }
  CHECK(least > 100u); // roots: 0.3 and, of thin beds, 0.24 are 140 and 125
  CHECK(most < 150u);
  std::filesystem::remove_all(dir);
}

TEST_CASE("land: a stream finds its way out of a pit") {
  const auto dir = writeLand("meridian_ground_test", R"({"surface": "flat.surface"}, {"surface": "flat.surface", "stream": [0.3, 0.5, 9, 10]})");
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
  const GroundCover cover(land, dir / "land.ground.json");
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

TEST_CASE("land: what lies where comes back from the store to the last bit") {
  const auto dir = writeLand("meridian_cooked_ground_test", R"({"surface": "flat.surface"}, {"surface": "flat.surface", "debris": [0.1, 0.3, 9, 10]})");
  constexpr uint32_t kSize = 192;
  std::vector<float> heights;
  for (uint32_t j = 0; j < kSize; ++j) {
    for (uint32_t i = 0; i < kSize; ++i) {
      const float x = static_cast<float>(i), z = static_cast<float>(j);
      heights.push_back(300.0f + 40.0f * std::sin(0.05f * x) * std::cos(0.04f * z) + 0.4f * x);
    }
  }
  const Heightfield land = quantizeHeightfield(heights, kSize, kSize, 2.0f);
  const CookStore store(dir / "cooked");
  const auto files = [&] { return std::distance(std::filesystem::directory_iterator(dir / "cooked"), {}); };
  const GroundCover without(land, dir / "land.ground.json"), first(land, dir / "land.ground.json", &store);
  CHECK(first.farColours(&store) == without.farColours());
  CHECK(files() == 4); // causes, the rock's wear, one cleaned scan for both layers, far colours
  const GroundCover second(land, dir / "land.ground.json", &store);
  CHECK(second.farColours(&store) == without.farColours());
  CHECK(files() == 4);
  CHECK(surfaceHalves(second.rock().worn()) == surfaceHalves(without.rock().worn()));
  CHECK(second.rock().loudTable() == without.rock().loudTable());
  CHECK(second.rock().bedTable() == without.rock().bedTable());
  CHECK(surfaceHalves(second.made()[1].scan) == surfaceHalves(without.made()[1].scan));
  CHECK(without.causeTexels() == first.causeTexels());
  CHECK(without.causeTexels() == second.causeTexels());
  CHECK(without.farColours() == second.farColours());
  for (float z = -150.0f; z < 150.0f; z += 7.3f) {
    const GroundCover::Causes a = without.causes(0.7f * z, z), b = second.causes(0.7f * z, z);
    CHECK(a.steepness == b.steepness);
    CHECK(a.debris == b.debris);
    CHECK(a.water == b.water);
    CHECK(a.stream == b.stream);
    CHECK(a.altitude == b.altitude);
  }
  // Another land, or another recipe, is another file.
  Heightfield other = land;
  ++other.samples[kSize * 20 + 20];
  const GroundCover third(other, dir / "land.ground.json", &store);
  CHECK(files() == 5);
  std::ofstream(dir / "land.ground.json") << R"({"rock": "rock.json", "streamFrom": 0.2, "layers": [{"surface": "flat.surface"}]})";
  const GroundCover fourth(land, dir / "land.ground.json", &store);
  CHECK(files() == 6);
  std::filesystem::remove_all(dir);
}

TEST_CASE("land: stones are closed bodies that look outward") {
  SurfaceScan scan;
  scan.size = 64;
  scan.metres = 1.0f;
  scan.texels.assign(size_t{64} * 64, {0.2f, 0.1f, 0.05f, 0.0f});
  const RockFace rock(RockRecipe{}, wearOf(RockRecipe{}, scan), 0.0f, 5.0f);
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
  CHECK(number("kMeanReach") == kMeanReach);
}

TEST_CASE("land: a tile that reaches over the edge of the land ends there") {
  constexpr float kCell = 2.0f;
  for (const bool rough : {false, true}) { // a plain grid, and a net
    std::vector<TileCorner> corners(static_cast<size_t>(kNetCorners) * kNetCorners);
    for (int j = 0; j < kNetCorners; ++j) {
      for (int i = 0; i < kNetCorners; ++i) {
        corners[static_cast<size_t>(j) * kNetCorners + static_cast<size_t>(i)] = {rough ? 3.0f * std::sin(static_cast<float>(i * 7 + j * 3)) : 0.0f, 100.0f + static_cast<float>(i), packRockNormal({0, 1, 0})};
      }
    }
    TileNet net;
    REQUIRE(net.make(corners, 100.0f, kCell));
    const size_t before = net.indices.size();
    net.endAt(-1000.0f, 50.0f, 30.0f, 1000.0f, kCell); // its east and its south are cut
    CHECK(net.indices.size() < before);
    CHECK(net.indices.size() > before / 5);
    float east = -1e9f, south = 1e9f, area = 0.0f;
    for (size_t t = 0; t < net.indices.size(); t += 3) {
      const auto at = [&](size_t k) { return Vec3{net.vertices[net.indices[t + k]].x, 0.0f, net.vertices[net.indices[t + k]].z}; };
      for (size_t k = 0; k < 3; ++k) {
        east = std::max(east, at(k).x);
        south = std::min(south, -at(k).z);
      }
      area += rough ? 0.0f : 0.5f * length(cross(at(1) - at(0), at(2) - at(0)));
    }
    CHECK(east == doctest::Approx(50.0f));
    CHECK(south == doctest::Approx(30.0f));
    if (!rough) { // all of what is left of it is covered: 50 m and its rim by 98 m and its rim
      CHECK(area == doctest::Approx((50.0f + 8.0f) * (98.0f + 8.0f)).epsilon(0.1));
    }
  }
}
