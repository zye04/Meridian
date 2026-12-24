#pragma once

#include <filesystem>

namespace meridian::cook {

// The forest's marks on a real place (docs/designs/forest.md): how long a cell of it takes, whether
// every tree has a key of its own, and how far feet are from the ground that carries a walker, for
// some hundred trees spread over all cells. False if a key is there twice, one foot in ten is over
// 5 cm off, or one is further off than the walker's ground is fine.
bool checkForest(const std::filesystem::path &place, const std::filesystem::path &assets);

} // namespace meridian::cook
