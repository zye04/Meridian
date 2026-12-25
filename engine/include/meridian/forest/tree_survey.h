#pragma once

// The trees of a piece of land, one by one. Real ones, as tools/tree-survey/tree-survey.py found them in
// airborne laser points (the file's layout is described there): what teaches a rule and tests it.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace meridian {

// Where a tree stands and how large it is; which kind, whoever has the list says.
struct StandingTree {
  float x = 0, z = 0;       // m of the place
  uint16_t height = 0;      // cm
  uint16_t width = 0;       // of its crown, cm
  uint16_t kind = 0;
  uint8_t crowded = 0; // how closed the wood is around it, of 255; what was surveyed doesn't say
  uint8_t dead = 0;    // 1: it stands dead
};
static_assert(sizeof(StandingTree) == 16);

struct TreeSurvey {
  struct Square {
    float west, north, east, south;
    bool has(float x, float z) const { return x >= west && x < east && z >= north && z < south; }
  };
  std::vector<Square> squares;     // what was surveyed: where no tree is in them, none stands
  std::vector<std::string> kinds;  // what the survey can tell apart, such as "needles"
  std::string source;              // whose it is, and what may be done with it
  std::vector<StandingTree> trees; // kind: in `kinds`. By row and column of a 1 m grid, no two in one square of it
};

// Throws std::runtime_error with the file and what is wrong with it.
TreeSurvey readTreeSurvey(const std::filesystem::path &path);
void writeTreeSurvey(const TreeSurvey &survey, const std::filesystem::path &path);

} // namespace meridian
