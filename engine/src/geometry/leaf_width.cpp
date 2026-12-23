#include <meridian/geometry/leaf_width.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <vector>

namespace meridian {
namespace {

// What hangs together: a blade, a leaf, a twig.
struct Piece {
  std::vector<uint32_t> corners;
  Vec3 middle, along{0, 1, 0};
  float length = 0.0f, area = 0.0f; // as it stands, m and m2 of leaf
  float width() const { return area / std::max(length, 1e-9f); }
  bool blade() const { return length > 3.0f * width(); }
};

float leafShare(const MeshData &mesh, size_t t, const MeshLook &look) { // of a triangle
  if (!look.picture || look.cutoff <= 0.0f) {
    return 1.0f;
  }
  const CpuImage &picture = *look.picture;
  const Vertex &a = mesh.vertices[mesh.indices[t]], &b = mesh.vertices[mesh.indices[t + 1]], &c = mesh.vertices[mesh.indices[t + 2]];
  constexpr int kEach = 8;
  int leaf = 0, all = 0;
  for (int i = 0; i < kEach; ++i) {
    for (int j = 0; i + j < kEach; ++j) {
      const float u = (static_cast<float>(i) + 1.0f / 3.0f) / kEach, v = (static_cast<float>(j) + 1.0f / 3.0f) / kEach, w = 1.0f - u - v;
      const auto place = [](float at, uint32_t n) { return std::min(static_cast<uint32_t>((at - std::floor(at)) * static_cast<float>(n)), n - 1); };
      const uint32_t x = place(a.uvX * w + b.uvX * u + c.uvX * v, picture.width), y = place(a.uvY * w + b.uvY * u + c.uvY * v, picture.height);
      leaf += static_cast<float>(picture.rgba[(static_cast<size_t>(y) * picture.width + x) * 4 + 3]) >= 255.0f * look.cutoff ? 1 : 0;
      ++all;
    }
  }
  return static_cast<float>(leaf) / static_cast<float>(all);
}

std::vector<Piece> piecesOf(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look) {
  // Corners at one place are one, whatever their pictures and directions.
  std::map<std::array<float, 3>, uint32_t> at;
  std::vector<uint32_t> root(mesh.vertices.size());
  std::iota(root.begin(), root.end(), 0u);
  const auto find = [&](uint32_t i) {
    while (root[i] != i) {
      i = root[i] = root[root[i]];
    }
    return i;
  };
  for (uint32_t i = 0; i < root.size(); ++i) {
    root[i] = at.try_emplace({places[i].x, places[i].y, places[i].z}, i).first->second;
  }
  for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
    const uint32_t a = find(mesh.indices[t]);
    root[find(mesh.indices[t + 1])] = a;
    root[find(mesh.indices[t + 2])] = a;
  }
  std::map<uint32_t, size_t> which;
  std::vector<Piece> pieces;
  const auto pieceOf = [&](uint32_t corner) -> Piece & {
    const auto [found, fresh] = which.try_emplace(find(corner), pieces.size());
    if (fresh) {
      pieces.emplace_back();
    }
    return pieces[found->second];
  };
  for (size_t t = 0; t + 2 < mesh.indices.size(); t += 3) {
    Piece &piece = pieceOf(mesh.indices[t]);
    const Vec3 a = places[mesh.indices[t]], b = places[mesh.indices[t + 1]], c = places[mesh.indices[t + 2]];
    piece.area += 0.5f * length(cross(b - a, c - a)) * leafShare(mesh, t, look);
  }
  std::vector<uint8_t> used(mesh.vertices.size());
  for (const uint32_t i : mesh.indices) {
    if (used[i] == 0) {
      used[i] = 1;
      pieceOf(i).corners.push_back(i);
    }
  }
  for (Piece &piece : pieces) {
    for (const uint32_t i : piece.corners) {
      piece.middle = piece.middle + places[i];
    }
    piece.middle = piece.middle * (1.0f / static_cast<float>(piece.corners.size()));
    // The way it is longest, by asking its spread again and again.
    float far = -1.0f;
    for (const uint32_t i : piece.corners) {
      if (const Vec3 off = places[i] - piece.middle; dot(off, off) > far) {
        far = dot(off, off);
        piece.along = off;
      }
    }
    for (int turn = 0; turn < 8 && dot(piece.along, piece.along) > 0.0f; ++turn) {
      const Vec3 way = normalize(piece.along);
      Vec3 sum{};
      for (const uint32_t i : piece.corners) {
        const Vec3 off = places[i] - piece.middle;
        sum = sum + off * dot(off, way);
      }
      piece.along = sum;
    }
    piece.along = dot(piece.along, piece.along) > 0.0f ? normalize(piece.along) : Vec3{0, 1, 0};
    float least = 1e9f, most = -1e9f;
    for (const uint32_t i : piece.corners) {
      const float s = dot(places[i] - piece.middle, piece.along);
      least = std::min(least, s);
      most = std::max(most, s);
    }
    piece.length = most - least;
  }
  return pieces;
}

} // namespace

float leafWidth(const MeshData &mesh, std::span<const Vec3> places, const MeshLook &look) {
  double sum = 0.0, all = 0.0;
  for (const Piece &piece : piecesOf(mesh, places, look)) {
    sum += static_cast<double>(piece.area) * (piece.blade() ? piece.width() : std::sqrt(piece.area));
    all += piece.area;
  }
  return all > 0.0 ? static_cast<float>(sum / all) : 0.0f;
}

} // namespace meridian
