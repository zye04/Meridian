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

// One way it can look, and which trees do. A tree takes one of those that suit it best, by chance.
struct TreeShape {
  std::string name;                           // in the species' model (geometry/tree_model.h)
  std::array<float, 2> heights{0.0f, 200.0f}; // of the trees it can stand for, m
  std::array<float, 2> crowded{0.0f, 1.0f};   // how closed the wood is around them: the share of the ground under crowns
  std::array<float, 2> cold{-1e9f, 1e9f};     // how high over the place's treeline they stand, m
  bool dead = false;
  float often = 1.0f;                         // against the others that suit a tree as well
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
  std::array<float, 2> dead{0.0f, 0.0f};  // the share of its trees that stand dead: alone, and in the most closed wood
};

struct TreeSpecies {
  std::string id;               // for ever: "tree.engelmann-spruce"
  std::vector<std::string> was; // earlier names, still understood
  std::string model;             // X.tree in the assets. None yet: it stands there and has its place, but isn't seen
  std::vector<TreeShape> shapes;
  std::optional<TreeLife> life;  // none: it stands only where a survey says so
  std::array<float, 2> stretch{0.75f, 1.35f}; // how much wider than its model one may be drawn, for its height
  float sunk = 0.1f;                         // its foot is so deep in the ground, m
  std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
  float vary = 0.0f;                         // from one to the next, times its brightness
  float sway = 0.0f;                         // how easily the wind bends it
  float shades = 0.6f;                       // how much of the light is lost under a grown one, 0 to 1: needles more than leaves
  float sheds = 0.3f;                        // how thick lies what it has shed, 0 to 1: needles lie for decades, leaves for a year or two
  Origin origin;
};

// By id. Throws std::runtime_error with the file and what is wrong with it.
std::map<std::string, TreeSpecies> readSpecies(const std::filesystem::path &folder);

} // namespace meridian
