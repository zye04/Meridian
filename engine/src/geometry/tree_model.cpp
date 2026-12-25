#include <meridian/geometry/tree_model.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace meridian {

int TreeModel::find(const std::string &name) const {
  const auto found = std::ranges::find(names, name);
  return found == names.end() ? -1 : static_cast<int>(found - names.begin());
}

TreeModel readTreeModel(const std::filesystem::path &path) {
  constexpr uint32_t kVersion = 1, kMost = 1u << 24;
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("cannot open " + path.string());
  }
  const auto wrong = [&](const std::string &what) { return std::runtime_error(path.string() + ": " + what); };
  std::array<char, 4> magic{};
  std::array<uint32_t, 5> head{}; // version, shapes, pieces, parts, bytes of names
  file.read(magic.data(), 4).read(reinterpret_cast<char *>(head.data()), sizeof(head));
  if (!file || std::memcmp(magic.data(), "MTRE", 4) != 0) {
    throw wrong("not a species of trees");
  }
  if (head[0] != kVersion) {
    throw wrong("made by another version of tools/trees/make-species.py");
  }
  if (head[1] == 0 || std::ranges::any_of(head, [](uint32_t n) { return n > kMost; })) {
    throw wrong("broken");
  }
  TreeModel model;
  model.shapes.resize(head[1]);
  model.pieces.resize(head[2]);
  model.parts.resize(head[3]);
  std::string names(head[4], '\0');
  const auto read = [&](auto &list) { file.read(reinterpret_cast<char *>(list.data()), static_cast<std::streamsize>(list.size() * sizeof(list[0]))); };
  read(model.shapes);
  read(model.pieces);
  read(model.parts);
  read(names);
  if (!file || file.peek() != std::ifstream::traits_type::eof()) {
    throw wrong("not as long as it says");
  }
  for (size_t at = 0; at < names.size();) {
    model.names.emplace_back(names.c_str() + at);
    at += model.names.back().size() + 1;
  }
  const auto inside = [](uint32_t first, uint32_t count, size_t all) { return first <= all && count <= all - first; };
  bool whole = model.names.size() == model.shapes.size();
  for (const TreeModel::Shape &shape : model.shapes) {
    whole = whole && shape.levels > 0 && shape.tall > 0.0f && inside(shape.firstPiece, shape.pieces, model.pieces.size()) && inside(shape.firstPart, shape.parts, model.parts.size());
  }
  for (const TreeModel::Piece &piece : model.pieces) {
    whole = whole && inside(piece.firstPart, piece.parts, model.parts.size());
  }
  whole = whole && std::ranges::all_of(model.parts, [&](const TreeModel::Part &part) { return part.piece < model.pieces.size(); });
  if (!whole) {
    throw wrong("broken");
  }
  return model;
}

std::array<float, 2> TreeModel::trunkAt(const Shape &shape, const Piece &piece) const {
  const auto ends = [](const Piece &p) { return std::array<float, 2>{p.at.y, p.at.y + p.along.y * p.length}; };
  if (piece.trunk != 0) {
    return ends(piece);
  }
  std::array<float, 2> best{};
  float off = std::numeric_limits<float>::max();
  for (uint32_t k = 0; k < shape.pieces; ++k) {
    const Piece &other = pieces.at(shape.firstPiece + k);
    if (other.trunk != 0) {
      const std::array<float, 2> of = ends(other);
      if (const float away = std::max({of[0] - piece.at.y, piece.at.y - of[1], 0.0f}); away < off) {
        off = away;
        best = of;
      }
    }
  }
  return best;
}

} // namespace meridian
