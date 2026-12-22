#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace meridian {

// IEEE half, round to nearest even, subnormals and overflow included.
inline uint16_t floatToHalf(float value) {
  uint32_t bits = 0;
  std::memcpy(&bits, &value, sizeof(bits));
  const uint32_t sign = (bits >> 16) & 0x8000u;
  const uint32_t magnitude = bits & 0x7FFFFFFFu;
  if (magnitude >= 0x47800000u) { // >= 65536 (or inf/nan): infinity
    return static_cast<uint16_t>(sign | 0x7C00u);
  }
  if (magnitude < 0x38800000u) { // below the smallest normal half
    const uint32_t mantissa = (magnitude & 0x7FFFFFu) | 0x800000u;
    const int shift = 126 - static_cast<int>(magnitude >> 23);
    if (shift > 24) {
      return static_cast<uint16_t>(sign);
    }
    const uint32_t half = mantissa >> shift;
    const uint32_t rest = mantissa & ((1u << shift) - 1);
    const uint32_t halfway = 1u << (shift - 1);
    return static_cast<uint16_t>(
        sign | (half + (rest > halfway || (rest == halfway && (half & 1)))));
  }
  const uint32_t rounded = magnitude - 0x38000000u + 0xFFFu + ((magnitude >> 13) & 1);
  return static_cast<uint16_t>(sign | std::min(rounded >> 13, 0x7C00u));
}

} // namespace meridian
