#include <doctest/doctest.h>

#include <meridian/geometry/moving_parts.h>

#include <cmath>
#include <filesystem>
#include <set>

using namespace meridian;

namespace {

// A closed-sided tube from a to b, a ring every 5 cm.
void addTube(MeshData &mesh, Vec3 a, Vec3 b, float radius) {
  const Vec3 along = normalize(b - a);
  const Vec3 side = normalize(cross(along, std::abs(along.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0}));
  const Vec3 other = cross(along, side);
  const int rings = std::max(2, int(length(b - a) / 0.05f));
  const uint32_t first = uint32_t(mesh.vertices.size());
  for (int r = 0; r <= rings; ++r) {
    for (int k = 0; k < 8; ++k) {
      const float angle = float(k) * 0.785398f;
      Vertex v;
      v.position = a + (b - a) * (float(r) / float(rings)) + side * (radius * std::cos(angle)) +
                   other * (radius * std::sin(angle));
      mesh.vertices.push_back(v);
    }
  }
  for (uint32_t r = 0; r < uint32_t(rings); ++r) {
    for (uint32_t k = 0; k < 8; ++k) {
      const uint32_t i = first + r * 8 + k, j = first + r * 8 + (k + 1) % 8;
      for (uint32_t index : {i, j, i + 8, j, j + 8, i + 8}) {
        mesh.indices.push_back(index);
      }
    }
  }
}

void addLeaf(MeshData &mesh, Vec3 at) {
  const uint32_t first = uint32_t(mesh.vertices.size());
  for (Vec3 corner : {Vec3{0, 0, 0}, Vec3{0.1f, 0, 0}, Vec3{0, 0, 0.1f}}) {
    Vertex v;
    v.position = at + corner;
    mesh.vertices.push_back(v);
  }
  for (uint32_t k = 0; k < 3; ++k) {
    mesh.indices.push_back(first + k);
  }
}

// A 10 m trunk; two loose branches starting inside it, left at 5 m and right
// at 7 m; a leaf at each tip.
struct TestTree {
  std::vector<MeshData> meshes{2};
  std::vector<uint8_t> foliage{0, 1};
  size_t trunkEnd = 0, leftEnd = 0;
  TestTree() {
    addTube(meshes[0], {0, 0, 0}, {0, 10, 0}, 0.2f);
    trunkEnd = meshes[0].indices.size() / 3;
    addTube(meshes[0], {-0.19f, 5, 0}, {-3, 6, 0}, 0.04f);
    leftEnd = meshes[0].indices.size() / 3;
    addTube(meshes[0], {0.19f, 7, 0}, {3, 8, 0}, 0.04f);
    addLeaf(meshes[1], {-3, 6.02f, 0});
    addLeaf(meshes[1], {3, 8.02f, 0});
  }
};

uint32_t rootOf(const MovingParts &p, uint32_t part) {
  while (p.parts[part].parent != 0) {
    part = p.parts[part].parent;
  }
  return part;
}

} // namespace

TEST_CASE("moving parts: branches are separate, carried by the trunk, with their leaves") {
  const TestTree tree;
  const MovingParts p = splitMovingParts(tree.meshes, tree.foliage, 64);
  CHECK(p.parts.size() > 3);
  CHECK(p.parts.size() <= 65);
  for (uint32_t i = 1; i < p.parts.size(); ++i) {
    CHECK(p.parts[i].parent < i);
    CHECK(std::isfinite(p.parts[i].compliance));
    CHECK(p.parts[i].compliance > 0.0f);
    CHECK(length(p.parts[i].toLoad) == doctest::Approx(1.0f));
  }
  const auto &wood = p.partOfTriangle[0];
  const std::set<uint16_t> trunk(wood.begin(), wood.begin() + long(tree.trunkEnd));
  const std::set<uint16_t> left(wood.begin() + long(tree.trunkEnd), wood.begin() + long(tree.leftEnd));
  const std::set<uint16_t> right(wood.begin() + long(tree.leftEnd), wood.end());
  CHECK(!trunk.contains(0));
  for (uint16_t part : left) {
    CHECK(!right.contains(part));
  }
  // Where the trunk is cut in two, the upper part overlaps the lower one;
  // the loose branches need no sleeve at their base.
  for (const MovingParts::Sleeve &s : p.sleeves) {
    CHECK(p.partOfTriangle[s.mesh][s.triangle] == p.parts[s.part].parent);
  }
  // The leaves go with the branch tips.
  CHECK(left.contains(p.partOfTriangle[1][0]));
  CHECK(right.contains(p.partOfTriangle[1][1]));
  // One root, on the ground.
  const uint32_t root = rootOf(p, *left.begin());
  CHECK(rootOf(p, *right.begin()) == root);
  CHECK(p.parts[root].pivot.y == doctest::Approx(0.0f).epsilon(0.1));
}

TEST_CASE("moving parts: a branch swings faster than the trunk and pivots where it joins") {
  const TestTree tree;
  const MovingParts p = splitMovingParts(tree.meshes, tree.foliage, 6);
  CHECK(p.parts.size() <= 7);
  const auto &wood = p.partOfTriangle[0];
  const std::set<uint16_t> trunk(wood.begin(), wood.begin() + long(tree.trunkEnd));
  // From a leaf down its branch to the part that joins the trunk.
  const auto branchBase = [&](uint32_t part) {
    CHECK(!trunk.contains(uint16_t(part)));
    while (p.parts[part].parent != 0 && !trunk.contains(uint16_t(p.parts[part].parent))) {
      part = p.parts[part].parent;
    }
    return part;
  };
  const uint32_t left = branchBase(p.partOfTriangle[1][0]);
  const uint32_t right = branchBase(p.partOfTriangle[1][1]);
  CHECK(left != right);
  CHECK(p.parts[left].pivot.y == doctest::Approx(5.0f).epsilon(0.05));
  CHECK(p.parts[right].pivot.y == doctest::Approx(7.0f).epsilon(0.05));
  CHECK(p.parts[left].toLoad.x < -0.8f);
  CHECK(p.parts[left].frequency > 1.5f * p.parts[p.partOfTriangle[0][0]].frequency);
}

TEST_CASE("moving parts: separate stems each stand on the ground") {
  std::vector<MeshData> meshes(1);
  for (int i = 0; i < 5; ++i) {
    addTube(meshes[0], {float(i), 0, 0}, {float(i), 1, 0}, 0.01f);
  }
  const std::vector<uint8_t> foliage = {1}; // blades: all leaf
  const MovingParts p = splitMovingParts(meshes, foliage, 64);
  std::set<uint32_t> stems;
  for (uint32_t i = 1; i < p.parts.size(); ++i) {
    stems.insert(rootOf(p, i));
  }
  CHECK(stems.size() == 5);
  // Fewer parts than stems still moves everything.
  const MovingParts few = splitMovingParts(meshes, foliage, 2);
  CHECK(few.parts.size() == 3);
}

TEST_CASE("moving parts: the cache returns what was written, and only for its key") {
  const TestTree tree;
  const MovingParts p = splitMovingParts(tree.meshes, tree.foliage, 16);
  const uint64_t key = movingPartsKey(tree.meshes, tree.foliage, 16);
  CHECK(key != movingPartsKey(tree.meshes, tree.foliage, 17));
  const auto path = std::filesystem::temp_directory_path() / "meridian_moving_parts_test.parts";
  writeMovingParts(path, key, p);
  const auto read = readMovingParts(path, key);
  REQUIRE(read);
  CHECK(read->partOfTriangle == p.partOfTriangle);
  CHECK(!p.sleeves.empty());
  CHECK(read->sleeves == p.sleeves);
  REQUIRE(read->parts.size() == p.parts.size());
  CHECK(read->parts[2].pivot == p.parts[2].pivot);
  CHECK(!readMovingParts(path, key + 1));
  std::filesystem::remove(path);
  CHECK(!readMovingParts(path, key));
}
