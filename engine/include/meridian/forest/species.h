#pragma once

// What a kind of tree is, wherever it stands: content/trees/*.json. No engine code names one.

#include <meridian/terrain/place.h>

#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace meridian {

// One way it can look. Its model is as tall and wide as the tree it was made for.
struct TreeShape {
  std::string model;                          // a glTF; its meshes are one shape, ever simpler
  std::array<float, 2> heights{0.0f, 200.0f}; // of the trees it can stand for, m
};

struct TreeSpecies {
  std::string id;               // for ever: "tree.engelmann-spruce"
  std::vector<std::string> was; // earlier names, still understood
  std::vector<TreeShape> shapes;
  int levels = 1;                            // so many meshes every shape has
  std::array<float, 2> stretch{0.75f, 1.35f}; // how much wider than its model one may be drawn, for its height
  float sunk = 0.1f;                         // its foot is so deep in the ground, m
  std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
  float vary = 0.0f;                         // from one to the next, times its brightness
  float sway = 0.0f;                         // how easily the wind bends it
  Origin origin;
};

// By id. Throws std::runtime_error with the file and what is wrong with it.
std::map<std::string, TreeSpecies> readSpecies(const std::filesystem::path &folder);

} // namespace meridian
