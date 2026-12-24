#include <meridian/geometry/kind_shape.h>

#include <meshoptimizer.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <future>
#include <optional>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace meridian {

std::vector<Vec3> asItStands(const MeshData &mesh, const Mat4 &m) {
  std::vector<Vec3> places;
  places.reserve(mesh.vertices.size());
  const std::array<float, 3> away{0.0f, m.m[3][1], 0.0f};
  for (const Vertex &v : mesh.vertices) {
    const auto along = [&](size_t row) { return m.m[0][row] * v.position.x + m.m[1][row] * v.position.y + m.m[2][row] * v.position.z + away[row]; };
    places.push_back({along(0), along(1), along(2)});
  }
  return places;
}

namespace {

// As few triangles as show the shape to within `off` metres. What one stands on or runs into needs no
// more, and a body that touches thousands of small ones at once costs milliseconds.
void simplify(KindShape::Shape &shape, float off) {
  std::vector<uint32_t> remap(shape.places.size());
  // By place alone: a seam in the picture is none in the stone.
  const size_t count = meshopt_generateVertexRemap(remap.data(), shape.indices.data(), shape.indices.size(), shape.places.data(), shape.places.size(), sizeof(Vec3));
  std::vector<Vec3> places(count);
  std::vector<uint32_t> indices(shape.indices.size());
  meshopt_remapVertexBuffer(places.data(), shape.places.data(), shape.places.size(), sizeof(Vec3), remap.data());
  meshopt_remapIndexBuffer(indices.data(), shape.indices.data(), shape.indices.size(), remap.data());
  indices.resize(meshopt_simplify(indices.data(), indices.data(), indices.size(), &places[0].x, places.size(), sizeof(Vec3), 0, off, meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPrune, nullptr));
  places.resize(meshopt_optimizeVertexFetch(places.data(), indices.data(), indices.size(), places.data(), places.size(), sizeof(Vec3)));
  shape.places = std::move(places);
  shape.indices = std::move(indices);
}

} // namespace

KindShape measureKind(const GroundStand &kind, const Model &model) {
  constexpr float kOff = 0.015f; // m, of the largest that stands
  KindShape out;
  const auto levels = static_cast<size_t>(std::max(kind.levels, 1));
  std::vector<size_t> items;
  for (size_t i = 0; i < model.drawItems.size(); ++i) {
    if (kind.only.empty() || std::ranges::find(kind.only, static_cast<int>(i)) != kind.only.end()) {
      items.push_back(i);
    }
  }
  for (size_t first = 0; first + levels <= items.size(); first += levels) {
    const DrawItem &item = model.drawItems[items[first]];
    const size_t mesh = item.mesh.index - model.firstMesh;
    const MeshData &data = model.meshes.at(mesh);
    KindShape::Shape &shape = out.shapes.emplace_back();
    shape.places = asItStands(data, item.transform);
    shape.indices = data.indices;
    // Its mesh's own box as it stands, as makeStands() has it: things are put down by this.
    const Mat4 &m = item.transform;
    shape.low = shape.high = m.m[3][1];
    for (const auto &[axis, up] : {std::pair{&Vec3::x, m.m[0][1]}, {&Vec3::y, m.m[1][1]}, {&Vec3::z, m.m[2][1]}}) {
      const auto [least, most] = std::ranges::minmax(data.vertices | std::views::transform([&](const Vertex &v) { return v.position.*axis; }));
      shape.low += std::min(up * least, up * most);
      shape.high += std::max(up * least, up * most);
    }
    std::vector<Vec3> over = shape.places;
    for (Vec3 &v : over) {
      v.y -= shape.low + kind.sunk * (shape.high - shape.low);
    }
    shape.radius = farShape(data, over, model.looks.at(mesh)).radius;
    if (!shape.indices.empty()) {
      simplify(shape, kOff / std::max(kind.size[1], kind.size[0]));
    }
  }
  for (const KindShape::Shape &shape : out.shapes) {
    out.radius += shape.radius / static_cast<float>(out.shapes.size());
  }
  return out;
}

namespace {

std::vector<std::byte> bytesOf(const std::filesystem::path &path) {
  std::ifstream file(path, std::ios::binary | std::ios::ate);
  if (!file) {
    throw std::runtime_error("can't read " + path.string());
  }
  std::vector<std::byte> bytes(static_cast<size_t>(file.tellg()));
  file.seekg(0);
  file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  return bytes;
}

// A model's file and all that it names: any change of them is another model.
void addModel(CookKey &key, const std::filesystem::path &path) {
  const std::vector<std::byte> bytes = bytesOf(path);
  key.add(std::span<const std::byte>(bytes));
  const std::string_view text(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  for (size_t at = text.find("\"uri\""); at != std::string_view::npos; at = text.find("\"uri\"", at + 1)) {
    const size_t from = text.find('"', text.find(':', at)), to = from == std::string_view::npos ? from : text.find('"', from + 1);
    if (to == std::string_view::npos) {
      return;
    }
    const std::string_view name = text.substr(from + 1, to - from - 1);
    if (name.starts_with("data:")) {
      continue;
    }
    // Files may name pictures that nobody reads and that aren't there: that too is part of the key.
    const std::filesystem::path file = path.parent_path() / name;
    if (std::filesystem::exists(file)) {
      const std::vector<std::byte> named = bytesOf(file);
      key.add(std::span<const std::byte>(named));
    } else {
      key.add(name);
    }
  }
}

std::optional<KindShape> unpack(std::vector<std::byte> bytes) {
  Packed packed(std::move(bytes));
  KindShape out;
  uint32_t shapes = 0;
  bool whole = packed.take(std::span<float>(&out.radius, 1)) && packed.take(std::span<uint32_t>(&shapes, 1)) && shapes < 100000;
  for (uint32_t i = 0; whole && i < shapes; ++i) {
    KindShape::Shape &shape = out.shapes.emplace_back();
    std::array<float, 3> numbers{};
    std::array<uint32_t, 2> counts{};
    whole = packed.take(std::span<float>(numbers)) && packed.take(std::span<uint32_t>(counts)) && counts[0] < 100000000 && counts[1] < 100000000;
    if (whole) {
      shape.places.resize(counts[0]);
      shape.indices.resize(counts[1]);
      std::tie(shape.low, shape.high, shape.radius) = std::tie(numbers[0], numbers[1], numbers[2]);
      whole = packed.take(std::span<Vec3>(shape.places)) && packed.take(std::span<uint32_t>(shape.indices));
    }
  }
  return whole && packed.allTaken() ? std::optional(std::move(out)) : std::nullopt;
}

} // namespace

std::vector<KindShape> measureKinds(const GroundRecipe &recipe, const std::filesystem::path &assets, const CookStore *cooked) {
  constexpr uint32_t kShapeVersion = 2;
  std::vector<std::future<KindShape>> all;
  for (const GroundStand &kind : recipe.stands) {
    const bool kept = kind.solid || std::ranges::any_of(recipe.stands, [&](const GroundStand &other) { return other.by == kind.name; });
    all.push_back(std::async(kept ? std::launch::async : std::launch::deferred, [&kind, &assets, cooked, kept] {
      if (!kept) {
        return KindShape{};
      }
      const std::filesystem::path path = assets / kind.models;
      if (!cooked) {
        return measureKind(kind, readGltf(path));
      }
      CookKey key("kind-shape", kShapeVersion);
      addModel(key, path);
      key.add(static_cast<uint32_t>(kind.levels)).add(kind.sunk).add(std::max(kind.size[1], kind.size[0]));
      for (const int one : kind.only) {
        key.add(static_cast<uint32_t>(one));
      }
      if (auto found = cooked->read(key)) {
        if (auto shape = unpack(std::move(*found))) {
          return std::move(*shape);
        }
        throw std::runtime_error(key.name() + " in the cook store is not what this program writes; delete it");
      }
      KindShape shape = measureKind(kind, readGltf(path));
      Packed packed;
      const auto count = static_cast<uint32_t>(shape.shapes.size());
      packed.put(std::span<const float>(&shape.radius, 1)).put(std::span<const uint32_t>(&count, 1));
      for (const KindShape::Shape &s : shape.shapes) {
        const std::array<float, 3> numbers{s.low, s.high, s.radius};
        const std::array<uint32_t, 2> counts{static_cast<uint32_t>(s.places.size()), static_cast<uint32_t>(s.indices.size())};
        packed.put(std::span<const float>(numbers)).put(std::span<const uint32_t>(counts)).put(std::span<const Vec3>(s.places)).put(std::span<const uint32_t>(s.indices));
      }
      cooked->write(key, packed.bytes());
      return shape;
    }));
  }
  std::vector<KindShape> out;
  for (auto &one : all) {
    out.push_back(one.get());
  }
  return out;
}

} // namespace meridian
