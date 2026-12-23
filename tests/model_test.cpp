#include <doctest/doctest.h>
#include <meridian/geometry/stray.h>
#include <meridian/geometry/mesh.h>
#include <meridian/geometry/model.h>

#include <cmath>
#include <span>
#include <utility>
#include <vector>

// The extension's example: offset (0, 1), scale 0.5 and a quarter turn map
// the texture onto the image's lower-left quadrant, rotated clockwise.
TEST_CASE("applyUvTransform matches the KHR_texture_transform example") {
  meridian::MeshData mesh;
  const float corners[][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 1}};
  for (const auto &[u, v] : corners) {
    meridian::Vertex vertex;
    vertex.uvX = u;
    vertex.uvY = v;
    mesh.vertices.push_back(vertex);
  }
  meridian::applyUvTransform(mesh, {{0.0f, 1.0f}, {0.5f, 0.5f}, 1.57079632679f});
  const float expected[][2] = {{0, 1}, {0, 0.5f}, {0.5f, 1}, {0.5f, 0.5f}};
  for (size_t i = 0; i < mesh.vertices.size(); ++i) {
    CHECK(mesh.vertices[i].uvX == doctest::Approx(expected[i][0]));
    CHECK(mesh.vertices[i].uvY == doctest::Approx(expected[i][1]));
  }
}

TEST_CASE("a model voxelizes when a foliage mesh is taller than 4 m") {
  meridian::MeshData crown, trunk;
  for (float y : {0.0f, 5.0f}) {
    meridian::Vertex v;
    v.position = {0.0f, y, 0.0f};
    crown.vertices.push_back(v);
    trunk.vertices.push_back(v);
  }
  std::vector<meridian::MeshData> meshes{crown, trunk};
  CHECK(meridian::voxelizesModel(meshes, std::vector<uint8_t>{1, 0}));
  CHECK(!meridian::voxelizesModel(meshes, std::vector<uint8_t>{0, 0}));
  meshes[0].vertices[1].position.y = 3.0f; // a 3 m plant: grass, ferns, flowers stay triangles
  CHECK(!meridian::voxelizesModel(meshes, std::vector<uint8_t>{1, 0}));
}

TEST_CASE("stray: how far a simpler shape is from the finest one") {
  using namespace meridian;
  // A sheet of 1 m with a bump every 10 cm, 4 mm high, against a flat one.
  const auto sheet = [](int n, float bump) {
    std::pair<std::vector<Vec3>, std::vector<uint32_t>> made;
    for (int z = 0; z <= n; ++z) {
      for (int x = 0; x <= n; ++x) {
        const float u = static_cast<float>(x) / static_cast<float>(n), v = static_cast<float>(z) / static_cast<float>(n);
        made.first.push_back({u, bump * std::pow(std::sin(31.4159f * u) * std::sin(31.4159f * v), 2.0f), v});
      }
    }
    for (int z = 0; z < n; ++z) {
      for (int x = 0; x < n; ++x) {
        const auto at = [&](int i, int j) { return static_cast<uint32_t>((z + j) * (n + 1) + x + i); };
        for (const uint32_t i : {at(0, 0), at(0, 1), at(1, 0), at(1, 0), at(0, 1), at(1, 1)}) {
          made.second.push_back(i);
        }
      }
    }
    return made;
  };
  const auto fine = sheet(200, 0.004f), flat = sheet(3, 0.0f);
  CHECK(strayFrom(fine.first, fine.first, fine.second) == doctest::Approx(0.0f));
  const float off = strayFrom(fine.first, flat.first, flat.second);
  CHECK(off > 0.0038f);
  CHECK(off <= 0.004f);
  // And from far away and beside it, where no triangle is near.
  const std::vector<Vec3> away{{0.5f, 3.0f, 0.5f}, {3.0f, 0.0f, 0.5f}};
  CHECK(strayFrom(std::span(away).first(1), flat.first, flat.second) == doctest::Approx(3.0f));
  CHECK(strayFrom(std::span(away).last(1), flat.first, flat.second) == doctest::Approx(2.0f));
}
