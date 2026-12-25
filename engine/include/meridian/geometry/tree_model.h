#pragma once

// A species of trees as tools/trees/make-species.py puts it together: X.tree, beside X.gltf with its meshes.
// All its shapes share the species' real branches, set some thousand times in each. From far away a shape is
// one mesh, ever simpler; near, it is made of pieces that move as one, each bough and the trunk in lengths.
// The file's layout is described in the tool.

#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace meridian {

struct TreeModel {
  static constexpr uint32_t kNone = 0xFFFFFFFF;
  struct Shape {
    uint32_t firstLevel = 0, levels = 0; // meshes: the whole of it, ever simpler
    uint32_t firstPiece = 0, pieces = 0;
    uint32_t firstPart = 0, parts = 0;
    float tall = 0, wide = 0; // m; tall: what has broken off counted in
    float low = 0;            // its foot over the model's zero, m
    float spare = 0;
  };
  struct Piece {
    Vec3 at;             // where it is held
    float length = 0;    // m
    Vec3 along;          // the way it goes from there
    uint32_t trunk = 0;  // 1: a length of the trunk, or of what grows right on it
    uint32_t mesh = 0;   // from some metres off: its branches are cards
    uint32_t wood = kNone; // right before the eye: its wood, with bark
    uint32_t firstPart = 0, parts = 0; // and these branches
  };
  struct Part {
    std::array<float, 12> rows{}; // where the branch stands in the tree: a matrix by rows
    uint32_t mesh = 0;
    uint32_t piece = 0;
  };
  // From and to which height the straight length of trunk goes that a piece is, or stands on (or the nearest to it).
  std::array<float, 2> trunkAt(const Shape &shape, const Piece &piece) const;
  std::vector<Shape> shapes;
  std::vector<Piece> pieces;
  std::vector<Part> parts;
  std::vector<std::string> names; // of the shapes

  int find(const std::string &name) const; // -1: it has no such shape
};
static_assert(sizeof(TreeModel::Shape) == 40 && sizeof(TreeModel::Piece) == 48 && sizeof(TreeModel::Part) == 56);

// Throws std::runtime_error with the file and what is wrong with it.
TreeModel readTreeModel(const std::filesystem::path &path);

} // namespace meridian
