#pragma once

#include <meridian/math/vec3.h>

#include <cstdint>
#include <vector>

namespace meridian {

// What a kind of thing measures, from its model alone (measureKind() in geometry/kind_shape.h):
// for whoever has to know its size and form without drawing it.
struct KindShape {
  struct Shape {
    std::vector<Vec3> places; // corners of its body as it stands at size 1, m: as few as keep the largest true to 1.5 cm
    std::vector<uint32_t> indices;
    float low = 0, high = 0; // of its finest mesh's box
    float radius = 0;        // of what it covers (FarShape::radius)
  };
  std::vector<Shape> shapes; // chance picks one of them
  float radius = 0;          // on average
};

} // namespace meridian
