#include "stones.h"

#include "ktx2.h"

#include <meridian/terrain/stone.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace meridian::cook {
namespace {

void save(const std::filesystem::path &path, const void *data, size_t bytes) {
  std::ofstream file(path, std::ios::binary);
  file.write(static_cast<const char *>(data), static_cast<std::streamsize>(bytes));
  if (!file.good()) {
    throw std::runtime_error("can't write " + path.string());
  }
}

} // namespace

void cookStones(const std::filesystem::path &recipePath, const std::filesystem::path &output, uint32_t seed, int count, uint32_t side, int cells, int levels) {
  const RockRecipe recipe = loadRockRecipe(recipePath);
  const RockFace rock(recipe, wearOf(recipe, loadSurfaceScan(recipePath.parent_path() / recipe.scan)), 0.0f, 20.0f);
  const StoneSet set = makeStones(rock, seed, count, side, cells, levels);
  const std::string name = output.stem().string();
  basisu::basisu_encoder_init();
  basisu::job_pool jobs(std::max(1u, std::thread::hardware_concurrency()));
  basisu::image colour(side, side), normal(side, side);
  const auto byte = [](float v) { return static_cast<uint8_t>(std::clamp(v * 127.5f + 128.0f, 0.0f, 255.0f)); };
  for (uint32_t y = 0; y < side; ++y) {
    for (uint32_t x = 0; x < side; ++x) {
      const Vec3 c = set.colour[size_t{y} * side + x], n = set.normal[size_t{y} * side + x];
      colour(x, y).set(linearToSrgb8(c.x), linearToSrgb8(c.y), linearToSrgb8(c.z), 255);
      normal(x, y).set(byte(n.x), byte(n.y), byte(n.z), 255);
    }
  }
  std::filesystem::create_directories(output.parent_path());
  const auto beside = [&](const std::string &end) { return output.parent_path() / (name + end); };
  const std::vector<uint8_t> colourFile = encodeKtx2(colour, Usage::Color, jobs), normalFile = encodeKtx2(normal, Usage::Normal, jobs);
  save(beside("_colour.ktx2"), colourFile.data(), colourFile.size());
  save(beside("_normal.ktx2"), normalFile.data(), normalFile.size());

  std::vector<char> data;
  std::ostringstream views, accessors, meshes, nodes, scene;
  int view = 0;
  const auto add = [&](const void *from, size_t bytes, size_t items, const char *type, int component, int target, const std::string &bounds = "") {
    views << (view ? "," : "") << "{\"buffer\":0,\"byteOffset\":" << data.size() << ",\"byteLength\":" << bytes << ",\"target\":" << target << "}";
    accessors << (view ? "," : "") << "{\"bufferView\":" << view << ",\"componentType\":" << component << ",\"count\":" << items << ",\"type\":\"" << type << "\"" << bounds << "}";
    data.insert(data.end(), static_cast<const char *>(from), static_cast<const char *>(from) + bytes);
    return view++;
  };
  size_t triangles = 0;
  for (size_t s = 0; s < set.stones.size(); ++s) {
    const StoneMesh &stone = set.stones[s];
    std::vector<float> positions, normals, tangents, uvs;
    Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
    for (const StoneVertex &v : stone.vertices) {
      positions.insert(positions.end(), {v.position.x, v.position.y, v.position.z});
      normals.insert(normals.end(), {v.normal.x, v.normal.y, v.normal.z});
      tangents.insert(tangents.end(), {v.tangent.x, v.tangent.y, v.tangent.z, v.side});
      uvs.insert(uvs.end(), {v.u, v.v});
      low = {std::min(low.x, v.position.x), std::min(low.y, v.position.y), std::min(low.z, v.position.z)};
      high = {std::max(high.x, v.position.x), std::max(high.y, v.position.y), std::max(high.z, v.position.z)};
    }
    std::ostringstream bounds;
    bounds << ",\"min\":[" << low.x << "," << low.y << "," << low.z << "],\"max\":[" << high.x << "," << high.y << "," << high.z << "]";
    constexpr int kFloat = 5126, kUint = 5125, kVertices = 34962, kIndices = 34963;
    const size_t n = stone.vertices.size();
    const int p = add(positions.data(), positions.size() * 4, n, "VEC3", kFloat, kVertices, bounds.str());
    const int no = add(normals.data(), normals.size() * 4, n, "VEC3", kFloat, kVertices);
    const int t = add(tangents.data(), tangents.size() * 4, n, "VEC4", kFloat, kVertices);
    const int u = add(uvs.data(), uvs.size() * 4, n, "VEC2", kFloat, kVertices);
    const int i = add(stone.indices.data(), stone.indices.size() * 4, stone.indices.size(), "SCALAR", kUint, kIndices);
    const char *comma = s ? "," : "";
    meshes << comma << "{\"primitives\":[{\"attributes\":{\"POSITION\":" << p << ",\"NORMAL\":" << no << ",\"TANGENT\":" << t << ",\"TEXCOORD_0\":" << u << "},\"indices\":" << i << ",\"material\":0}]}";
    nodes << comma << "{\"mesh\":" << s << ",\"name\":\"" << name << "_" << s << "\"}";
    scene << comma << s;
    triangles += stone.indices.size() / 3;
  }
  save(beside(".bin"), data.data(), data.size());
  std::ostringstream gltf;
  gltf << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"meridian-cook --stones\"},\"extensionsUsed\":[\"KHR_texture_basisu\"],\"extensionsRequired\":[\"KHR_texture_basisu\"],\"scene\":0,\"scenes\":[{\"nodes\":["
       << scene.str() << "]}],\"nodes\":[" << nodes.str() << "],\"meshes\":[" << meshes.str() << "],\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"metallicFactor\":0,\"roughnessFactor\":0.92},\"normalTexture\":{\"index\":1}}],"
       << "\"textures\":[{\"extensions\":{\"KHR_texture_basisu\":{\"source\":0}}},{\"extensions\":{\"KHR_texture_basisu\":{\"source\":1}}}],\"images\":[{\"uri\":\"" << name << "_colour.ktx2\",\"mimeType\":\"image/ktx2\"},{\"uri\":\"" << name
       << "_normal.ktx2\",\"mimeType\":\"image/ktx2\"}],\"buffers\":[{\"uri\":\"" << name << ".bin\",\"byteLength\":" << data.size() << "}],\"bufferViews\":[" << views.str() << "],\"accessors\":[" << accessors.str() << "]}";
  const std::string text = gltf.str();
  save(output, text.data(), text.size());
  std::printf("%zu stones, %zu triangles, %.1f MB\n", set.stones.size(), triangles, static_cast<double>(data.size() + colourFile.size() + normalFile.size()) * 1e-6);
}

} // namespace meridian::cook
