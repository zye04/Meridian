#pragma once

#include <cstdint>
#include <filesystem>

namespace meridian::cook {

// Loose stones of a rock (a recipe, rock.h) as one glTF with a node a stone, all sharing
// one picture, `side` texels wide.
void cookStones(const std::filesystem::path &recipe, const std::filesystem::path &output, uint32_t seed, int count, uint32_t side);

} // namespace meridian::cook
