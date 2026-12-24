#pragma once

#include <meridian/math/vec3.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace meridian {

// CPU-side vertex; the GPU gets it quantized (PackedVertex, vertex_pack.h).
struct Vertex {
  Vec3 position;
  float uvX = 0.0f;
  Vec3 normal;
  float uvY = 0.0f;
  // xyz: tangent along +U; w: bitangent sign (glTF/MikkTSpace convention).
  float tangent[4] = {1.0f, 0.0f, 0.0f, 1.0f};
  // glTF COLOR_0 alpha (1 without COLOR_0); the alpha test multiplies it in.
  float alpha = 1.0f;
};
static_assert(sizeof(Vertex) == 52);

struct MeshData {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
};

} // namespace meridian
