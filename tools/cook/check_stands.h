#pragma once

#include <meridian/math/vec3.h>

#include <filesystem>

namespace meridian::cook {

// Holds what the traced scene says stands around a place (a -records.txt of --capture-records)
// against what terrain/stands.h says: thing by thing, whether it is there and, but for what the wind
// bends, how it stands. Prints a line for each kind; false if more than one in 10,000 of the
// solid ones is on one side only, or one in 100 of them stands over 2 cm elsewhere.
bool checkStands(const std::filesystem::path &place, const std::filesystem::path &assets, const std::filesystem::path &records, Vec3 eye);

} // namespace meridian::cook
