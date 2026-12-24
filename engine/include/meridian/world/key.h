#pragma once

// The permanent number of a thing, for as long as there are saves. What the land grew is named by its
// layer and square, what was put there by hand by a random number. Never the cell it lies in, never
// its place in a list: both change, and an old save would mean something else.

#include <compare>
#include <cstdint>
#include <optional>

namespace meridian {

struct ThingKey {
  uint64_t value = 0; // 0: none
  constexpr explicit operator bool() const { return value != 0; }
  constexpr auto operator<=>(const ThingKey &) const = default;
};

// The land's own: its layer (GroundStand::layer) and its square of that layer's grid.
struct LandSquare {
  int32_t layer = 0, i = 0, j = 0;
  constexpr bool operator==(const LandSquare &) const = default;
};
constexpr int32_t kMostLayer = (1 << 15) - 1, kMostSquare = (1 << 23) - 1; // squares also so far below 0

// One bit for which sort it is, then 15 for the layer and 24 for each of the square's numbers.
constexpr bool fits(LandSquare s) {
  return s.layer >= 0 && s.layer <= kMostLayer && s.i >= -kMostSquare && s.i <= kMostSquare && s.j >= -kMostSquare && s.j <= kMostSquare;
}
constexpr ThingKey keyOf(LandSquare s) {
  constexpr int64_t kZero = 1 << 23;
  return {uint64_t{1} << 63 | static_cast<uint64_t>(s.layer) << 48 | static_cast<uint64_t>(s.i + kZero) << 24 | static_cast<uint64_t>(s.j + kZero)};
}
constexpr std::optional<LandSquare> squareOf(ThingKey key) {
  if ((key.value >> 63) == 0) {
    return std::nullopt;
  }
  constexpr int32_t kZero = 1 << 23;
  return LandSquare{static_cast<int32_t>(key.value >> 48 & 0x7FFF), static_cast<int32_t>(key.value >> 24 & 0xFFFFFF) - kZero, static_cast<int32_t>(key.value & 0xFFFFFF) - kZero};
}
// Of what is put there by hand. `random`: 64 bits by chance.
constexpr ThingKey handKey(uint64_t random) { return {(random & ~(uint64_t{1} << 63)) == 0 ? 1 : random & ~(uint64_t{1} << 63)}; }

} // namespace meridian
