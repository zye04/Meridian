#pragma once

// What a kind of tree is, wherever it stands: content/trees/*.json. No engine code names one.

#include <meridian/terrain/place.h>

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace meridian {

// One way it can look. Its model is as tall and wide as the tree it was made for.
struct TreeShape {
  std::string model;                          // a glTF; its meshes are one shape, ever simpler
  std::array<float, 2> heights{0.0f, 200.0f}; // of the trees it can stand for, m
  std::string parts;                          // the same tree for right before one, with all its needles: a glTF whose nodes set a few branches many times. None: `model` alone
};

// How it lives: what a forest of it grows from (forest/stand_map.h, growth.h). tools/tree-survey/teach.py finds
// these numbers where real trees were surveyed; heights count from a place's treeline, so they hold on any mountain.
struct TreeLife {
  // By cause (kTreeCauses): where it does best, and how far from there it still does well. A cause that isn't named doesn't matter to it.
  std::map<std::string, std::array<float, 2>> likes;
  std::array<float, 2> thins{1e9f, 2e9f}; // so high over the treeline there are fewer, and there none, m
  float strength = 1.0f;                  // against the others, and open ground, where all do equally well
  float closed = 0.6f;                    // the share of the ground under its crowns where it holds all of it
  std::array<float, 4> patches{};         // how strong soil, chance and history are, by how wide its patches are: about 30, 60, 120, 250 m
  std::vector<std::array<float, 2>> tall; // m over the treeline, and how tall the tallest twentieth is there. Upwards
  std::vector<float> sizes;               // heights as shares of that, in equal steps from the smallest tree to the largest
  float alike = 0.5f;                     // 1: neighbours are of one size, 0: chance
  float huddle = 0.0f;                    // how much more they stand together in groups of some metres than chance would have it
  std::array<float, 2> crown{1.5f, 0.45f}; // its width: the first times the height to the power of the second, m
  float crownVaries = 0.2f;               // from one to the next
};

struct TreeSpecies {
  std::string id;               // for ever: "tree.engelmann-spruce"
  std::vector<std::string> was; // earlier names, still understood
  std::vector<TreeShape> shapes; // none yet: it stands there and has its place, but isn't seen
  std::optional<TreeLife> life;  // none: it stands only where a survey says so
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
