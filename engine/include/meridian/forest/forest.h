#pragma once

// The trees of a place, as records (docs/designs/forest.md): the one truth that the picture, the
// physics, the wind and the ground beneath read. It decides which tree stands where and knows
// neither the renderer nor Vulkan, and neither does its library (meridian_forest).

#include <meridian/forest/species.h>
#include <meridian/forest/tree_survey.h>
#include <meridian/terrain/land.h>

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace meridian {

enum class TreeState : uint8_t { Alive, Dead };

struct TreeRecord {
  uint64_t key = 0;       // for ever (keyOf() of its layer and its square of the 1 m grid)
  float x = 0, y = 0, z = 0; // its foot, on the ground as it is seen from near. On a ledge it can be a step beside where it was surveyed
  uint16_t height = 0;    // cm
  uint16_t width = 0;     // of its crown, cm
  uint16_t turn = 0;      // about its trunk, of 65,536
  uint8_t species = 0;    // in Forest::species()
  uint8_t shape = 0;      // of the species
  TreeState state = TreeState::Alive;
  uint8_t crowded = 0;    // how closed the wood is around it, of 255
  uint8_t spare[2] = {};
  bool operator==(const TreeRecord &) const = default;
};
static_assert(sizeof(TreeRecord) == 32);

class Forest {
public:
  static constexpr float kCell = 256.0f; // m
  struct Cell {
    int32_t i = 0, j = 0; // east, south
    bool operator==(const Cell &) const = default;
  };
  static Cell cellAt(float x, float z);

  // The trees of a place that has any; else none. `place`: its file, with the species in the folder
  // trees/ beside places/. Throws if something is missing or wrong.
  static std::shared_ptr<const Forest> open(std::shared_ptr<const Land> land, const std::filesystem::path &place);
  // `species`: as the place lists them, one for each of its entries. `trees`: StandingTree::kind is a
  // species' number there. What can't stand on this land is left out.
  Forest(std::shared_ptr<const Land> land, std::vector<TreeSpecies> species, std::vector<StandingTree> trees);

  const std::vector<TreeSpecies> &species() const { return species_; }
  // By cells, and in each by row and column of the 1 m grid.
  const std::vector<StandingTree> &standing() const { return trees_; }
  // Those that have trees, by row and column.
  std::vector<Cell> cells() const;
  uint32_t count(Cell cell) const; // of its trees, without working them out
  // All trees of one, by row and column of the 1 m grid. It is the same to the byte whoever asks,
  // in whatever order, from any thread.
  std::vector<TreeRecord> cell(Cell cell) const;

private:
  struct Span {
    Cell cell;
    uint32_t first = 0, count = 0; // in trees_
  };
  const Span *spanOf(Cell cell) const; // none: it has no trees
  std::shared_ptr<const Land> land_;
  std::vector<TreeSpecies> species_;
  std::vector<StandingTree> trees_;
  std::vector<Span> spans_;
};

// A survey's trees as a place's: `species` says what the survey calls each. What has no name here is left out.
std::vector<StandingTree> surveyedTrees(const TreeSurvey &survey, const PlaceTrees &species);
// What they do to the ground, for the communities that compete for it (PlantCover::shade, litter). `species` as the place lists them;
// those without a model do nothing.
UnderTrees underTrees(const Land &land, std::span<const TreeSpecies> species, std::span<const StandingTree> trees);
// All trees that grow in a place by themselves. On all threads.
std::vector<StandingTree> grownTrees(const Land &land, std::span<const TreeSpecies> species);

} // namespace meridian
