#pragma once

#include <filesystem>

namespace meridian::cook {

// The forest's marks on a real place (docs/designs/forest.md): how long a cell of it takes, whether
// every tree has a key of its own, and how far feet are from the ground that carries a walker, for
// some hundred trees spread over all cells. False if a key is there twice, one foot in ten is over
// 5 cm off, or one is further off than the walker's ground is fine.
bool checkForest(const std::filesystem::path &place, const std::filesystem::path &assets);

// All trees of a place as a survey's file (forest/tree_survey.h), to hold them against a real one with
// tools/tree-survey/compare.py. Kinds: the species' ids.
void writeTrees(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &out);

// The causes trees live by (forest/causes.h) as a file, for tools/tree-survey/teach.py, which finds the
// numbers of a species file: "MTCS", u32 width, height, how many, f32 spacing, then the maps one after the other.
// A map from above, `metres` wide around a place: a colour for each plant community where it is (mixed where two are), bare
// soil darker, a black dot for every trunk. And how much of it each has. For whoever writes a place, and to see a rule's shapes.
void writeCovers(const std::filesystem::path &place, const std::filesystem::path &assets, float x, float z, float metres, const std::filesystem::path &out);
void writeTreeCauses(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &out);

} // namespace meridian::cook
