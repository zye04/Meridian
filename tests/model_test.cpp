#include <doctest/doctest.h>
#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/leaf_width.h>
#include <meridian/geometry/stray.h>
#include <meridian/geometry/mesh.h>
#include <meridian/geometry/model.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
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

TEST_CASE("far shape: a plant measured on its triangles") {
  using namespace meridian;
  // 40 upright blades of 1 x 20 cm in a ring of 10 cm, half of each below the ground.
  MeshData mesh;
  std::vector<Vec3> places;
  for (int i = 0; i < 40; ++i) {
    const float turn = 6.2831853f * static_cast<float>(i) / 40.0f;
    const Vec3 at{0.1f * std::cos(turn), 0.0f, 0.1f * std::sin(turn)}, side{-0.005f * std::sin(turn), 0.0f, 0.005f * std::cos(turn)};
    for (const Vec3 p : {at - side + Vec3{0, -0.2f, 0}, at + side + Vec3{0, -0.2f, 0}, at - side + Vec3{0, 0.2f, 0}, at + side + Vec3{0, 0.2f, 0}}) {
      Vertex v;
      v.position = p;
      mesh.vertices.push_back(v);
      places.push_back(p);
    }
    const auto from = static_cast<uint32_t>(4 * i);
    for (const uint32_t k : {0u, 1u, 2u, 2u, 1u, 3u}) {
      mesh.indices.push_back(from + k);
    }
  }
  MeshLook look;
  look.colour = {0.1f, 0.2f, 0.05f};
  look.through = 0.4f;
  const FarShape s = farShape(mesh, places, look);
  CHECK(s.tall == doctest::Approx(0.2f));
  CHECK(s.radius == doctest::Approx(0.1f).epsilon(0.03));
  CHECK(s.upward < 0.05f); // they stand
  CHECK(s.above < 0.0005f);
  CHECK(s.through == 0.4f);
  CHECK(s.colour[0][1] == doctest::Approx(0.2f));
  CHECK(s.colour[7][2] == doctest::Approx(0.05f));
  // From beside: blades of 40 x 1 x 20 cm, each as wide as it is turned, some behind others.
  CHECK(s.beside > 0.6f * 0.2f * 0.2f);
  CHECK(s.beside < 0.2f * 0.21f);
  // All of the leaf over the ground is in its rings and layers.
  float leaf = 0.0f;
  for (size_t k = 0; k < FarShape::kLayers; ++k) {
    for (size_t r = 0; r < FarShape::kRings; ++r) {
      const float ring = s.radius / FarShape::kRings;
      leaf += s.leaf[k * FarShape::kRings + r] * 3.1415927f * ring * ring * static_cast<float>(2 * r + 1) * s.tall / FarShape::kLayers;
    }
  }
  CHECK(leaf == doctest::Approx(40 * 0.01f * 0.2f).epsilon(0.12));
}

TEST_CASE("leaf width: of blades and of round leaves") {
  using namespace meridian;
  MeshData mesh;
  std::vector<Vec3> places;
  const auto strip = [&](Vec3 at, Vec3 side, Vec3 up, int steps) { // from `at` along `up`, as wide as twice `side`
    const auto from = static_cast<uint32_t>(places.size());
    for (int k = 0; k <= steps; ++k) {
      for (const Vec3 p : {at + up * (static_cast<float>(k) / static_cast<float>(steps)) - side, at + up * (static_cast<float>(k) / static_cast<float>(steps)) + side}) {
        Vertex v;
        v.position = p;
        mesh.vertices.push_back(v);
        places.push_back(p);
      }
    }
    for (uint32_t k = 0; k < 2 * static_cast<uint32_t>(steps); k += 2) {
      for (const uint32_t c : {0u, 1u, 2u, 2u, 1u, 3u}) {
        mesh.indices.push_back(from + k + c);
      }
    }
  };
  for (int i = 0; i < 30; ++i) {
    strip({0.02f * static_cast<float>(i), 0, 0}, {0.002f, 0, 0}, {0, 0.2f, 0.05f}, 5);
  }
  const MeshLook look;
  CHECK(leafWidth(mesh, places, look) == doctest::Approx(0.004f).epsilon(0.02));
  mesh = {};
  places.clear();
  for (int i = 0; i < 30; ++i) {
    strip({0.05f * static_cast<float>(i), 0, 0}, {0.01f, 0, 0}, {0, 0.02f, 0}, 1);
  }
  CHECK(leafWidth(mesh, places, look) == doctest::Approx(0.02f).epsilon(0.02));
}

TEST_CASE("model: made tangents follow glTF: green in a normal map is up in the picture") {
  using namespace meridian;
  // A square that faces +z with its picture upright on it: v grows downwards, as glTF has it.
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "meridian-tangents";
  std::filesystem::create_directories(folder);
  const std::vector<float> floats{0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, /* normals */ 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1, /* places in the picture */ 0, 1, 1, 1, 1, 0, 0, 0};
  const std::vector<uint32_t> indices{0, 1, 2, 0, 2, 3};
  std::ofstream(folder / "square.bin", std::ios::binary)
      .write(reinterpret_cast<const char *>(floats.data()), static_cast<std::streamsize>(floats.size() * 4))
      .write(reinterpret_cast<const char *>(indices.data()), static_cast<std::streamsize>(indices.size() * 4));
  std::ofstream(folder / "square.gltf") << R"({"asset": {"version": "2.0"}, "buffers": [{"uri": "square.bin", "byteLength": 152}],
    "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 48}, {"buffer": 0, "byteOffset": 48, "byteLength": 48}, {"buffer": 0, "byteOffset": 96, "byteLength": 32}, {"buffer": 0, "byteOffset": 128, "byteLength": 24}],
    "accessors": [{"bufferView": 0, "componentType": 5126, "count": 4, "type": "VEC3", "min": [0, 0, 0], "max": [1, 1, 0]}, {"bufferView": 1, "componentType": 5126, "count": 4, "type": "VEC3"},
      {"bufferView": 2, "componentType": 5126, "count": 4, "type": "VEC2"}, {"bufferView": 3, "componentType": 5125, "count": 6, "type": "SCALAR"}],
    "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3}]}], "nodes": [{"mesh": 0}], "scenes": [{"nodes": [0]}], "scene": 0})";
  const Model model = readGltf(folder / "square.gltf");
  REQUIRE(model.meshes.size() == 1);
  for (const Vertex &v : model.meshes[0].vertices) {
    const Vec3 along{v.tangent[0], v.tangent[1], v.tangent[2]};
    CHECK(along.x == doctest::Approx(1.0f));
    CHECK((cross(v.normal, along) * v.tangent[3]).y == doctest::Approx(1.0f));
  }
}

TEST_CASE("model: triangles wound against their normals are turned round, the others stay") {
  using namespace meridian;
  MeshData mesh;
  for (const Vec3 at : {Vec3{0, 0, 0}, Vec3{1, 0, 0}, Vec3{1, 1, 0}, Vec3{0, 1, 0}}) {
    Vertex v;
    v.position = at;
    v.normal = {0, 0, 1};
    mesh.vertices.push_back(v);
  }
  mesh.indices = {0, 1, 2, 0, 3, 2}; // the second one looks away
  CHECK(windAsNormals(mesh) == 1);
  CHECK(mesh.indices == std::vector<uint32_t>{0, 1, 2, 0, 2, 3});
  CHECK(windAsNormals(mesh) == 0);
  for (Vertex &v : mesh.vertices) {
    v.normal = {}; // none given: nothing to go by
  }
  mesh.indices = {0, 2, 1};
  CHECK(windAsNormals(mesh) == 0);
}
