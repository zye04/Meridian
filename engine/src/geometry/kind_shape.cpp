#include <meridian/geometry/kind_shape.h>

#include <algorithm>
#include <array>
#include <ranges>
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

KindShape measureKind(const GroundStand &kind, const Model &model) {
  KindShape out;
  const auto levels = static_cast<size_t>(std::max(kind.levels, 1));
  size_t count = 0;
  for (size_t i = 0; i < model.drawItems.size(); ++i) {
    if (!kind.only.empty() && std::ranges::find(kind.only, static_cast<int>(i)) == kind.only.end()) {
      continue;
    }
    if (count++ % levels != 0) {
      continue; // a simpler level of the shape before
    }
    const DrawItem &item = model.drawItems[i];
    const size_t mesh = item.mesh.index - model.firstMesh;
    const MeshData &data = model.meshes.at(mesh);
    KindShape::Shape &shape = out.shapes.emplace_back();
    shape.places = asItStands(data, item.transform);
    shape.indices = data.indices;
    if (shape.places.empty()) {
      continue;
    }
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
  }
  for (const KindShape::Shape &shape : out.shapes) {
    out.radius += shape.radius / static_cast<float>(out.shapes.size());
  }
  return out;
}

} // namespace meridian
