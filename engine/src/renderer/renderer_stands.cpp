// What stands on the land near the eye: stones, plants (GroundStand, ground_cover.h). Every
// frame land_stands.comp goes through the squares around the eye and writes a record for the
// traced scene for each thing it finds there. Large things are seen from afar and small ones
// from near, so that there are about as many everywhere.
#include "land_horizon.h"
#include "land_stands.h"
#include "land_trees.h"
#include "pipeline_registry.h"
#include "vulkan_util.h"

#include <meridian/core/log.h>
#include <chrono>
#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/kind_shape.h>
#include <meridian/geometry/leaf_width.h>
#include <meridian/geometry/model.h>
#include <meridian/geometry/stray.h>
#include <meridian/geometry/tree_model.h>
#include <meridian/math/half.h>
#include <meridian/terrain/ground_cover.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>

namespace meridian {

LandStands::LandStands(Renderer::Impl &renderer) : r(renderer) {}

LandStands::~LandStands() {
  trees.reset();
  horizon.reset();
  for (Buffer *buffer : {&stands, &meshes, &tints, &fars, &counter, &gusts, &counted[0], &counted[1]}) {
    r.destroyBuffer(*buffer);
  }
  for (LooseFrame &frame : looseFrames) {
    for (Buffer *buffer : {&frame.things, &frame.records, &frame.left, &frame.pressers}) {
      r.destroyBuffer(*buffer);
    }
  }
  if (layout != VK_NULL_HANDLE) {
    destroyPipeline(r.device.device, place);
    destroyPipeline(r.device.device, blow);
    destroyPipeline(r.device.device, press);
    vkDestroyPipelineLayout(r.device.device, layout, nullptr);
  }
}

namespace {

uint32_t halves(float a, float b) { return uint32_t{floatToHalf(a)} | uint32_t{floatToHalf(b)} << 16; }

GpuFarShape packed(const FarShape &s) {
  GpuFarShape to;
  to.head = {halves(s.radius, s.tall), halves(s.upward, s.through), halves(s.above, s.beside), halves(s.thinAbove, s.thinBeside)};
  for (size_t i = 0; i < to.leaf.size(); ++i) {
    to.leaf[i] = halves(s.leaf[2 * i], s.leaf[2 * i + 1]);
  }
  for (size_t i = 0; i < to.colour.size(); ++i) {
    for (size_t c = 0; c < 3; ++c) {
      to.colour[i] |= static_cast<uint32_t>(std::sqrt(std::clamp(s.colour[i][c], 0.0f, 1.0f)) * 255.0f + 0.5f) << (8 * c);
    }
  }
  return to;
}

// How wide a cell of its leaves' opacity map is, m: its largest leaf has the coarsest ones.
float opacityCell(uint32_t level, std::span<const Vec3> places, std::span<const uint32_t> triangles) {
  float widest = 0.0f;
  for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
    const Vec3 a = places[triangles[t]], b = places[triangles[t + 1]], c = places[triangles[t + 2]];
    widest = std::max({widest, length(b - a), length(c - b), length(a - c)});
  }
  return widest / static_cast<float>(1u << level);
}

// How wide a texel of a mesh's picture is, m: `places` are its corners as they stand.
float texelOf(const MeshData &data, std::span<const Vec3> places, uint32_t width) {
  double surface = 0.0, picture = 0.0;
  for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
    const uint32_t a = data.indices[i], b = data.indices[i + 1], c = data.indices[i + 2];
    const Vertex &u = data.vertices[a], &v = data.vertices[b], &w = data.vertices[c];
    surface += length(cross(places[b] - places[a], places[c] - places[a]));
    picture += std::abs((v.uvX - u.uvX) * (w.uvY - u.uvY) - (v.uvY - u.uvY) * (w.uvX - u.uvX));
  }
  return static_cast<float>(std::sqrt(surface / std::max(picture, 1e-12)) / std::max(width, 1u));
}

// What a kind's shapes are on average, for where they can't be told apart.
FarShape meanOf(std::span<const FarShape> shapes) {
  FarShape mean;
  mean.upward = mean.thinAbove = mean.thinBeside = 0.0f;
  const float share = 1.0f / static_cast<float>(shapes.size());
  for (const FarShape &s : shapes) {
    for (const auto field : {&FarShape::radius, &FarShape::tall, &FarShape::upward, &FarShape::through, &FarShape::above, &FarShape::beside, &FarShape::thinAbove, &FarShape::thinBeside}) {
      mean.*field += share * s.*field;
    }
    for (size_t i = 0; i < s.leaf.size(); ++i) {
      mean.leaf[i] += share * s.leaf[i];
    }
    for (size_t i = 0; i < s.colour.size(); ++i) {
      for (size_t c = 0; c < 3; ++c) {
        mean.colour[i][c] += share * s.colour[i][c];
      }
    }
  }
  return mean;
}

} // namespace

// Takes a kind in, with its shapes from `model` and all their levels: false if none of the model's
// meshes is one of it.
bool StandTable::add(Renderer::Impl &r, const GroundStand &kind, const Model &model, const std::string &file) {
  GpuStand to;
  to.layer = static_cast<uint32_t>(kind.layer);
  to.every = kind.every;
  to.often = kind.often;
  to.low = kind.size[0];
  to.high = std::max(kind.size[1], kind.size[0] * 1.001f);
  to.sunk = kind.sunk;
  to.upright = kind.upright;
  to.tilt = kind.tilt / 57.29578f;
  to.clump = kind.clump[0];
  to.clumped = kind.clump[1];
  to.firstMesh = static_cast<uint32_t>(meshes.size());
  to.levels = static_cast<uint32_t>(std::max(kind.levels, 1));
  to.uneven = kind.uneven;
  to.sway = kind.sway;
  to.beside = kind.beside;
  std::ranges::copy(kind.steepness, to.steepness);
  std::ranges::copy(kind.debris, to.debris);
  std::ranges::copy(kind.water, to.water);
  std::ranges::copy(kind.stream, to.stream);
  std::ranges::copy(kind.altitude, to.altitude);
  std::vector<Vec3> finest;
  std::vector<FarShape> shapes;
  float extent = 0.0f, texel = 0.0f, blades = 0.0f;
  for (size_t i = 0; i < model.drawItems.size(); ++i) {
    if (!kind.only.empty() && std::ranges::find(kind.only, static_cast<int>(i)) == kind.only.end()) {
      continue;
    }
    const DrawItem &item = model.drawItems[i];
    GpuMesh &mesh = r.meshes.at(item.mesh.index);
    if (mesh.blas.handle == VK_NULL_HANDLE) {
      mesh.blas = r.buildBlas(std::span(&item.mesh.index, 1));
    }
    GpuStandMesh &one = meshes.emplace_back();
    const Mat4 &m = item.transform;
    for (size_t row = 0; row < 3; ++row) {
      for (size_t column = 0; column < 4; ++column) {
        one.rows[row][column] = m.m[column][row];
      }
    }
    // Files lay their shapes out side by side: that is no part of the shape.
    one.rows[0][3] = one.rows[2][3] = 0.0f;
    const float middle = one.rows[1][0] * mesh.boundsCenter.x + one.rows[1][1] * mesh.boundsCenter.y + one.rows[1][2] * mesh.boundsCenter.z + one.rows[1][3];
    const float half = std::abs(one.rows[1][0]) * mesh.halfExtent.x + std::abs(one.rows[1][1]) * mesh.halfExtent.y + std::abs(one.rows[1][2]) * mesh.halfExtent.z;
    one.low = middle - half;
    one.high = middle + half;
    one.structure = mesh.blas.address;
    const uint32_t mask = mesh.alphaMode == AlphaMode::Blend ? kNonCasterMask : kShadowCasterMask | kWholeMask;
    if (item.mesh.index >= kStandMeshes) {
      throw std::runtime_error("too many meshes for what stands on the land");
    }
    one.customIndex = (kStandBase + static_cast<uint32_t>(stands.size()) * kStandMeshes + item.mesh.index) | mask << 24;
    // How far it strays from the finest one of its shape, both as they stand.
    const auto standing = [&](const MeshData &data) { return asItStands(data, item.transform); };
    const MeshData &data = model.meshes.at(item.mesh.index - model.firstMesh);
    if (mesh.micromap != VK_NULL_HANDLE) {
      one.leaf = opacityCell(mesh.micromapUsage.subdivisionLevel, standing(data), data.indices);
    }
    if (to.meshCount % to.levels == 0) {
      finest = standing(data);
      if (kind.uneven > 0.0f || kind.sway > 0.0f) {
        blades += leafWidth(data, finest, model.looks.at(item.mesh.index - model.firstMesh));
      }
      Vec3 least = finest.empty() ? Vec3{} : finest[0], most = least;
      for (const Vec3 &v : finest) {
        least = {std::min(least.x, v.x), std::min(least.y, v.y), std::min(least.z, v.z)};
        most = {std::max(most.x, v.x), std::max(most.y, v.y), std::max(most.z, v.z)};
      }
      // From afar: what stands over the ground.
      std::vector<Vec3> over = finest;
      for (Vec3 &v : over) {
        v.y -= least.y + kind.sunk * (most.y - least.y);
      }
      if (const std::optional<TextureId> &picture = r.materials.at(mesh.materialIndex).baseColorTexture) {
        texel = std::max(texel, texelOf(data, finest, r.textureWidths.at(picture->index)));
      }
      shapes.push_back(farShape(data, over, model.looks.at(item.mesh.index - model.firstMesh)));
      fars.push_back(packed(shapes.back()));
      extent += std::max({most.x - least.x, (most.y - least.y) * (1.0f - kind.sunk), most.z - least.z});
    } else {
      // Levels are chosen where they stray less than a quarter of a pixel (stand_record.glsl): blades as wide as four of
      // those are as wide as the pixel. Never less than the one before.
      const float stray = kind.blades.empty() ? strayFrom(finest, standing(data), data.indices) : 0.22f * kind.blades.at(to.meshCount % to.levels);
      one.stray = std::max(stray, meshes[meshes.size() - 2].stray);
    }
    one.far = static_cast<uint32_t>(fars.size() - 1) * (sizeof(GpuFarShape) / 4);
    ++to.meshCount;
  }
  if (to.meshCount % to.levels != 0) {
    throw std::runtime_error(file + ": its shapes don't all have " + std::to_string(to.levels) + " levels");
  }
  if (to.meshCount == 0) {
    return false;
  }
  to.extent = extent / static_cast<float>(to.meshCount / to.levels);
  to.blade = blades / static_cast<float>(to.meshCount / to.levels);
  extents.push_back(to.extent);
  const FarShape mean = meanOf(shapes);
  to.far = static_cast<uint32_t>(fars.size()) * (sizeof(GpuFarShape) / 4);
  fars.push_back(packed(mean));
  to.wide = mean.radius;
  for (int i = 0; i < 64; ++i) { // standIn() in stand_place.glsl: most are small
    const float size = to.low * std::pow(to.high / to.low, std::pow((static_cast<float>(i) + 0.5f) / 64.0f, 2.2f));
    to.squares += (size * size - to.squares) / static_cast<float>(i + 1);
  }
  const auto look = [&](const FarShape &s, float *look_) { // its colour from afar, where it is painted as a whole
    for (size_t c = 0; c < 3; ++c) {
      float sum = 0.0f;
      for (const auto &layer : s.colour) {
        sum += layer[c] / static_cast<float>(s.colour.size());
      }
      look_[c] = sum * kind.tint[c];
    }
  };
  look(mean, to.look);
  for (uint32_t i = 0; i < to.meshCount; ++i) {
    look(shapes[i / to.levels], meshes[to.firstMesh + i].look);
  }
  std::printf("  %s: %.2f m wide, %.2f m tall, covers %.3f m2 from above, %.3f from beside, leaves %.2f upward, %.2f of the light through, colour %.3f %.3f %.3f\n", kind.models.c_str(), 2.0f * mean.radius,
              mean.tall, mean.above, mean.beside, mean.upward, mean.through, to.look[0], to.look[1], to.look[2]);
  stands.push_back(to);
  tints.push_back({kind.tint[0], kind.tint[1], kind.tint[2], kind.vary});
  constexpr float kSharp = 4.0f; // texels: made, filtered and scaled, a picture is soft below that
  tints.push_back({kind.ofRock ? kSharp * texel : 0.0f, kind.uneven, kind.sunk, kind.sway});
  return true;
}

void Renderer::makeStands(const Land &land, std::shared_ptr<const Forest> forest) {
  const MemoryOwner owner("stands");
  Impl &r = *impl_;
  const std::vector<GroundStand> &kinds = land.recipe().stands;
  if (kinds.empty() && !forest) {
    return;
  }
  auto made = std::make_shared<LandStands>(r);
  StandTable table;
  std::map<std::string, Model> models;
  for (const GroundStand &kind : kinds) {
    const std::filesystem::path file = land.assets() / kind.models;
    if (!std::filesystem::exists(file)) {
      std::printf("Missing %s: it stands nowhere\n", file.c_str());
      continue;
    }
    if (!models.contains(kind.models)) {
      models.emplace(kind.models, loadGltf(*this, file, true));
    }
    if (!table.add(r, kind, models.at(kind.models), file.string())) {
      continue;
    }
    if (const auto of = std::ranges::find(made->kinds, kind.by, &GroundStand::name); !kind.by.empty()) {
      if (of == made->kinds.end()) {
        throw std::runtime_error(land.place().name + ": " + kind.name + " stands by " + kind.by + ", which has to come before it");
      }
      table.stands.back().stones = static_cast<uint32_t>(of - made->kinds.begin()) + 1;
    }
    table.stands.back().covers = PlantCoverMap::packed(PlantCoverMap::sharesOf(land.recipe().covers, kind.covers, kind.name));
    table.stands.back().buried = PlantCoverMap::packed(PlantCoverMap::sharesOf(land.recipe().covers, kind.buried, kind.name));
    made->kinds.push_back(kind);
  }
  // The forest's shapes, each a kind of its own.
  std::vector<std::vector<LandTrees::Look>> looks;
  TreePieces pieces;
  for (size_t of = 0; forest && of < forest->species().size(); ++of) {
    const TreeSpecies &species = forest->species()[of];
    auto &its = looks.emplace_back(species.shapes.size());
    const std::filesystem::path file = land.assets() / species.model;
    if (species.model.empty()) {
      continue;
    }
    if (!std::filesystem::exists(file)) {
      std::printf("Missing %s: %s stands nowhere\n", file.c_str(), species.id.c_str());
      continue;
    }
    const auto began = std::chrono::steady_clock::now();
    const auto since = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count(); };
    const TreeModel tree = readTreeModel(file);
    const Model model = loadGltf(*this, std::filesystem::path(file).replace_extension(".gltf"), true);
    const double loaded = since();
    { // all its ray structures at once: there are thousands of small ones
      std::vector<uint32_t> needed;
      const auto need = [&](uint32_t mesh) { needed.push_back(model.drawItems.at(mesh).mesh.index); };
      for (const TreeShape &shape : species.shapes) {
        const int one = tree.find(shape.name);
        for (uint32_t level = 0; one >= 0 && level < tree.shapes[static_cast<size_t>(one)].levels; ++level) {
          need(tree.shapes[static_cast<size_t>(one)].firstLevel + level);
        }
        for (uint32_t k = 0; one >= 0 && k < tree.shapes[static_cast<size_t>(one)].pieces; ++k) {
          const TreeModel::Piece &piece = tree.pieces[tree.shapes[static_cast<size_t>(one)].firstPiece + k];
          need(piece.mesh);
          if (piece.wood != TreeModel::kNone) {
            need(piece.wood);
          }
          for (uint32_t i = 0; i < piece.parts; ++i) {
            need(tree.parts[piece.firstPart + i].mesh);
          }
        }
      }
      r.buildBlases(needed);
    }
    const double built = since();
    for (size_t shape = 0; shape < species.shapes.size(); ++shape) {
      const int one = tree.find(species.shapes[shape].name);
      if (one < 0) {
        throw std::runtime_error(species.id + ": " + file.string() + " has no shape called \"" + species.shapes[shape].name + "\"");
      }
      const TreeModel::Shape &made_ = tree.shapes[static_cast<size_t>(one)];
      GroundStand kind;
      kind.layer = land.place().trees->species[of].layer;
      kind.name = species.id;
      kind.models = species.model + ", " + species.shapes[shape].name;
      for (uint32_t level = 0; level < made_.levels; ++level) {
        kind.only.push_back(static_cast<int>(made_.firstLevel + level));
      }
      kind.levels = static_cast<int>(made_.levels);
      kind.upright = 1.0f;
      kind.tint = species.tint;
      kind.vary = species.vary;
      kind.sway = 0.0f; // it isn't grass: tree_wind.glsl
      if (!table.add(r, kind, model, file.string())) {
        throw std::runtime_error(file.string() + ": its meshes aren't in the glTF beside it");
      }
      const auto number = static_cast<uint32_t>(table.stands.size() - 1);
      const uint32_t set = pieces.add(r, tree, static_cast<uint32_t>(one), model, number);
      table.stands.back().parts = set + 1;
      table.stands.back().bends = species.sway * (species.shapes[shape].dead ? 0.35f : 1.0f); // bare wood catches little wind
      its[shape] = {static_cast<int32_t>(number), made_.tall, made_.wide, made_.low, set};
    }
    log(LogLevel::Info, "forest", "%s: %zu meshes loaded in %.2f s, their ray structures in %.2f s, its shapes in %.2f s", species.id.c_str(), model.drawItems.size(), loaded, built - loaded, since() - built);
  }
  if (table.stands.empty()) {
    return;
  }
  constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  const auto give = [&](const auto &list) { // small, and read once a frame
    const VkDeviceSize bytes = list.size() * sizeof(list[0]);
    Buffer buffer = r.createBuffer(bytes, kStorage, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, 16);
    std::memcpy(buffer.mapped, list.data(), bytes);
    check(vmaFlushAllocation(r.allocator, buffer.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
    return buffer;
  };
  made->stands = give(table.stands);
  made->meshes = give(table.meshes);
  made->tints = give(table.tints);
  made->fars = give(table.fars);
  made->gusts = r.createBuffer(kGustBytes, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  r.submitNow([&](VkCommandBuffer cmd) { vkCmdFillBuffer(cmd, made->gusts.buffer, 0, VK_WHOLE_SIZE, 0); });
  made->counter = r.createBuffer(sizeof(GpuStandView), kStorage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  for (Buffer &buffer : made->counted) {
    buffer = r.createBuffer(16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, std::max(sizeof(GpuStandPush), sizeof(GpuGustPush))};
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = 1;
  info.pSetLayouts = &r.materialSetLayout;
  info.pushConstantRangeCount = 1;
  info.pPushConstantRanges = &push;
  check(vkCreatePipelineLayout(r.device.device, &info, nullptr, &made->layout), "vkCreatePipelineLayout");
  made->place = createComputePipeline(r.device.device, "land_stands.comp", made->layout);
  made->blow = createComputePipeline(r.device.device, "land_gusts.comp", made->layout);
  made->press = createComputePipeline(r.device.device, "land_press.comp", made->layout);
  // More on a larger GPU; every record is some 200 bytes in the traced scene.
  VkPhysicalDeviceMemoryProperties memory{};
  vkGetPhysicalDeviceMemoryProperties(r.device.physical_device, &memory);
  VkDeviceSize size = 0;
  for (uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap) {
    size = (memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 ? std::max(size, memory.memoryHeaps[heap].size) : size;
  }
  made->most = size >= VkDeviceSize{11} << 30 ? 1u << 19 : size >= VkDeviceSize{5} << 30 ? 1u << 18 : 1u << 17;
  made->table = std::move(table.stands);
  made->shapes = std::move(table.meshes);
  made->extents = std::move(table.extents);
  made->makeLooseFrames();
  if (forest) {
    made->trees = std::make_unique<LandTrees>(r, std::move(forest), std::move(looks), std::move(pieces), made->most);
    made->horizon = std::make_unique<LandHorizon>(r);
  }
  std::printf("Land: %zu kinds of things stand on it, %zu shapes\n", made->table.size(), made->shapes.size());
  r.stands = std::move(made);
}

// Things are there until they are a few pixels large; beyond, they are painted on the land
// (stand_place.glsl), which can't be told apart there. Only where there is no room for so many, or
// the traced scene takes too long to put together, are they painted from nearer on. (Not to hold a
// frame rate: painted ones cost as much time as real ones, and the place where they change shows.)
void LandStands::refit() {
  for (uint32_t i = 0; i < r.passTimeCount; ++i) {
    if (std::strcmp(r.passTimes[i].name, "upload + tlas") == 0 && r.passTimes[i].ms > 0.0f) {
      ms = ms > 0.0f ? std::lerp(ms, r.passTimes[i].ms, 0.05f) : r.passTimes[i].ms;
    }
  }
  const float mostMs = r.landSettings.standsMs;
  if (count > most / 100 * 94) {
    fit *= std::max(std::sqrt(0.90f * static_cast<float>(most) / static_cast<float>(count)), 0.7f);
  } else if (mostMs > 0.0f && ms > mostMs) {
    fit *= 0.997f;
  } else if (count < most / 100 * 80 && (mostMs <= 0.0f || ms < 0.8f * mostMs)) {
    fit *= 1.003f;
  }
  fit = std::clamp(fit, 0.1f, 1.0f);
}

float LandStands::seen() const {
  constexpr float kPixels = 5.0f; // of the finished picture, in its middle. Painted from there on, no patch of it changes by more than 1.5 of 255
  return r.landSettings.standsSeen * fit / (kPixels * r.landView.pixel);
}

// What the camera sees, for land_stands.comp.
void Renderer::Impl::LandView::look(const Camera &camera, float aspect, float height, Vec3 towardsLight) {
  const float sunHigh = towardsLight.y;
  light = towardsLight;
  const float tall = std::tan(0.5f * camera.fovY), wide = tall * aspect;
  pixel = 2.0f * tall / height;
  sidePixel = pixel / std::sqrt(1.0f + wide * wide);
  shadow = std::min(std::sqrt(std::max(1.0f - sunHigh * sunHigh, 0.0f)) / std::max(sunHigh, 0.05f), 8.0f);
  const Vec3 ahead = camera.forward(), right = camera.right(), up = cross(right, ahead);
  const std::array<Vec3, 4> inwards{normalize(right + ahead * wide), normalize(right * -1.0f + ahead * wide), normalize(up + ahead * tall), normalize(up * -1.0f + ahead * tall)};
  for (size_t i = 0; i < 4; ++i) {
    sides[i] = {inwards[i].x, inwards[i].y, inwards[i].z, 0.0f};
  }
  // How far round on the land it reaches: all round when it looks far up or down.
  float half = 0.0f;
  for (const auto &[x, y] : {std::pair{-1.0f, -1.0f}, {-1.0f, 1.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}, {-1.0f, 0.0f}}) {
    const Vec3 to = normalize(ahead + right * (x * wide) + up * (y * tall));
    const float level = std::hypot(to.x, to.z), ahead_ = (to.x * std::sin(camera.yaw) - to.z * std::cos(camera.yaw)) / std::max(level, 1e-3f);
    half = std::max(half, level < 0.15f ? 3.15f : std::acos(std::clamp(ahead_, -1.0f, 1.0f)));
  }
  for (size_t i = 0; i < around.size(); ++i) {
    const float at = camera.yaw + half * (2.0f * static_cast<float>(i) / static_cast<float>(around.size() - 1) - 1.0f);
    around[i] = {std::sin(at), -std::cos(at)};
  }
}

// Into the traced scene's records from `behind` on; how many of them to read.
uint32_t LandStands::record(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye) {
  count = 0;
  // About as many as in this slot's last frame; the rest of the room stays empty.
  uint32_t read = most;
  if (used[frameSlot]) {
    check(vmaInvalidateAllocation(r.allocator, counted[frameSlot].allocation, 0, VK_WHOLE_SIZE), "vmaInvalidateAllocation");
    const uint32_t last = *static_cast<const uint32_t *>(counted[frameSlot].mapped);
    count = std::min(last, most);
    // Turning brings many into view at once.
    lately = std::max(last, lately - lately / 64);
    read = std::min(most, lately + lately / 4 + 32768);
  }
  used[frameSlot] = true;
  refit();
  constexpr float kPlantsNear = 14.0f; // kPlantsBounce, stand_place.glsl
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  vkCmdFillBuffer(cmd, r.tlasRecords.buffer, behind * kRecord, read * kRecord, 0);
  GpuStandView view;
  view.shadow = r.landView.shadow;
  view.light[0] = r.landView.light.x;
  view.light[1] = r.landView.light.y;
  view.light[2] = r.landView.light.z;
  view.left = leftSquares(frameSlot);
  std::memcpy(view.sides, r.landView.sides.data(), sizeof(view.sides));
  vkCmdUpdateBuffer(cmd, counter.buffer, 0, sizeof(view), &view);
  beginPress(cmd, eye);
  if (trees && r.landSettings.trees) {
    trees->begin(cmd, eye);
    trees->blow(cmd, behind, static_cast<uint32_t>((r.frameNumber - r.cutFrame) & 1));
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  const uint32_t turn = static_cast<uint32_t>((r.frameNumber - r.cutFrame) & 1); // as scene.frameIndex goes
  if (r.plantsSway() > 0.0f) {
    GpuGustPush push;
    push.wind = r.wind;
    push.gusts = gusts.address;
    push.eye[0] = eye.x;
    push.eye[1] = eye.z;
    push.turn = turn;
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, blow);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, kGustCells / 8, kGustCells / 8, 1);
  }
  recordPress(cmd, frameSlot, turn, eye);
  if (horizon && r.landSettings.horizon) {
    horizon->record(cmd, eye);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, place);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  for (size_t i = 0; i < kinds.size(); ++i) {
    const GroundStand &kind = kinds[i];
    const float large = extents[i] * kind.size[1], reach = large * seen();
    // The squares around the eye, and those in view as far as the thing is there.
    const float near = std::min(kPlantsNear + 21.0f * large, reach), beside = large * (1.5f + r.landView.shadow);
    std::array<float, 4> box{eye.x - near, eye.z - near, eye.x + near, eye.z + near};
    for (const auto &[x, z] : r.landView.around) {
      box = {std::min(box[0], eye.x + x * reach * 1.02f - beside), std::min(box[1], eye.z + z * reach * 1.02f - beside),
             std::max(box[2], eye.x + x * reach * 1.02f + beside), std::max(box[3], eye.z + z * reach * 1.02f + beside)};
    }
    GpuStandPush push;
    push.make = r.landMake();
    push.stands = stands.address;
    push.meshes = meshes.address;
    push.records = r.tlasRecords.address + behind * kRecord;
    push.counter = counter.address;
    push.seen = seen();
    push.sway = r.plantsSway();
    push.gusts = gusts.address;
    push.turn = turn;
    push.time = r.wind.time;
    push.eye[0] = eye.x;
    push.eye[1] = eye.y;
    push.eye[2] = eye.z;
    push.stand = static_cast<uint32_t>(i);
    push.from[0] = static_cast<int32_t>(std::floor(box[0] / kind.every));
    push.from[1] = static_cast<int32_t>(std::floor(box[1] / kind.every));
    const uint32_t across = std::min(static_cast<uint32_t>((box[2] - box[0]) / kind.every) + 2, 4096u), along = std::min(static_cast<uint32_t>((box[3] - box[1]) / kind.every) + 2, 4096u);
    push.stand |= across << 16;
    push.pixel = r.landView.sidePixel;
    push.most = read;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (across + 7) / 8, (along + 7) / 8, 1);
  }
  if (trees && r.landSettings.trees) {
    trees->record(cmd, r.tlasRecords.address + behind * kRecord, read, eye, horizon && r.landSettings.horizon ? horizon->address() : 0);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
  const VkBufferCopy copy{0, 0, 16};
  vkCmdCopyBuffer(cmd, counter.buffer, counted[frameSlot].buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  return read;
}

} // namespace meridian
