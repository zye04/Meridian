// What stands on the land near the eye: stones, plants (GroundStand, ground_cover.h). Every
// frame land_stands.comp goes through the squares around the eye and writes a record for the
// traced scene for each thing it finds there. Large things are seen from afar and small ones
// from near, so that there are about as many everywhere.
#include "pipeline_registry.h"
#include "renderer_impl.h"
#include "vulkan_util.h"

#include <meridian/geometry/far_shape.h>
#include <meridian/geometry/leaf_width.h>
#include <meridian/geometry/model.h>
#include <meridian/geometry/stray.h>
#include <meridian/math/half.h>
#include <meridian/terrain/ground_cover.h>

#include <cmath>
#include <cstring>
#include <map>
#include <string>

namespace meridian {

struct LandStands {
  explicit LandStands(Renderer::Impl &renderer) : r(renderer) {}
  ~LandStands();

  Renderer::Impl &r;
  std::vector<GroundStand> kinds;
  std::vector<float> extents; // of each kind, m at size 1
  Buffer stands, meshes, tints, fars, counter, gusts;
  std::array<Buffer, kFramesInFlight> counted;
  std::array<bool, kFramesInFlight> used{};
  uint32_t lately = 0; // the most there were in the last second or so
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline place = VK_NULL_HANDLE, blow = VK_NULL_HANDLE;
};

LandStands::~LandStands() {
  for (Buffer *buffer : {&stands, &meshes, &tints, &fars, &counter, &gusts, &counted[0], &counted[1]}) {
    r.destroyBuffer(*buffer);
  }
  if (layout != VK_NULL_HANDLE) {
    destroyPipeline(r.device.device, place);
    destroyPipeline(r.device.device, blow);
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

void Renderer::makeStands(const Land &land) {
  const MemoryOwner owner("stands");
  Impl &r = *impl_;
  const std::vector<GroundStand> &kinds = land.recipe().stands;
  if (kinds.empty()) {
    return;
  }
  auto made = std::make_shared<LandStands>(r);
  std::vector<GpuStand> stands;
  std::vector<GpuStandMesh> meshes;
  std::vector<std::array<float, 4>> tints;
  std::vector<GpuFarShape> fars(1); // 0: none
  std::map<std::string, Model> models;
  for (const GroundStand &kind : kinds) {
    const std::filesystem::path file = land.assets() / kind.models;
    if (!std::filesystem::exists(file)) {
      std::printf("Missing %s: it stands nowhere\n", file.c_str());
      continue;
    }
    if (!models.contains(kind.models)) {
      models.emplace(kind.models, loadGltf(*this, file, Plants::None, true));
    }
    const Model &model = models.at(kind.models);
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
    if (const auto of = std::ranges::find(made->kinds, kind.by, &GroundStand::name); !kind.by.empty()) {
      if (of == made->kinds.end()) {
        throw std::runtime_error(land.place().name + ": " + kind.name + " stands by " + kind.by + ", which has to come before it");
      }
      to.stones = static_cast<uint32_t>(of - made->kinds.begin()) + 1;
    }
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
      const auto standing = [&](const MeshData &data) {
        std::vector<Vec3> places;
        places.reserve(data.vertices.size());
        for (const Vertex &v : data.vertices) {
          const auto along = [&](size_t row) { return one.rows[row][0] * v.position.x + one.rows[row][1] * v.position.y + one.rows[row][2] * v.position.z + one.rows[row][3]; };
          places.push_back({along(0), along(1), along(2)});
        }
        return places;
      };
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
        one.stray = std::max(strayFrom(finest, standing(data), data.indices), meshes[meshes.size() - 2].stray); // never less than the one before
      }
      one.far = static_cast<uint32_t>(fars.size() - 1) * (sizeof(GpuFarShape) / 4);
      ++to.meshCount;
    }
    if (to.meshCount % to.levels != 0) {
      throw std::runtime_error(file.string() + ": its shapes don't all have " + std::to_string(to.levels) + " levels");
    }
    if (to.meshCount > 0) {
      to.extent = extent / static_cast<float>(to.meshCount / to.levels);
      to.blade = blades / static_cast<float>(to.meshCount / to.levels);
      made->extents.push_back(to.extent);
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
      made->kinds.push_back(kind);
    }
  }
  if (stands.empty()) {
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
  made->stands = give(stands);
  made->meshes = give(meshes);
  made->tints = give(tints);
  made->fars = give(fars);
  made->gusts = r.createBuffer(VkDeviceSize{2} * kGustCells * kGustCells * 8, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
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
  // More on a larger GPU; every record is some 200 bytes in the traced scene.
  VkPhysicalDeviceMemoryProperties memory{};
  vkGetPhysicalDeviceMemoryProperties(r.device.physical_device, &memory);
  VkDeviceSize size = 0;
  for (uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap) {
    size = (memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 ? std::max(size, memory.memoryHeaps[heap].size) : size;
  }
  r.mostStands = size >= VkDeviceSize{11} << 30 ? 1u << 19 : size >= VkDeviceSize{5} << 30 ? 1u << 18 : 1u << 17;
  std::printf("Land: %zu kinds of things stand on it, %zu shapes\n", stands.size(), meshes.size());
  r.stands = std::move(made);
}

VkDeviceAddress Renderer::Impl::standTints() const { return stands ? stands->tints.address : 0; }
VkDeviceAddress Renderer::Impl::standShapes() const { return stands ? stands->meshes.address : 0; }
VkDeviceAddress Renderer::Impl::standFars() const { return stands ? stands->fars.address : 0; }
VkDeviceAddress Renderer::Impl::standGusts() const { return stands ? stands->gusts.address : 0; }
std::pair<VkDeviceAddress, uint32_t> Renderer::Impl::standKinds() const {
  return stands ? std::pair{stands->stands.address, static_cast<uint32_t>(stands->kinds.size())} : std::pair{VkDeviceAddress{0}, 0u};
}

// Things are there until they are a few pixels large; beyond, they are painted on the land
// (stand_place.glsl), which can't be told apart there. Only where there is no room for so many, or
// the traced scene takes too long to put together, are they painted from nearer on. (Not to hold a
// frame rate: painted ones cost as much time as real ones, and the place where they change shows.)
void Renderer::Impl::fitStands() {
  for (uint32_t i = 0; i < passTimeCount; ++i) {
    if (std::strcmp(passTimes[i].name, "upload + tlas") == 0 && passTimes[i].ms > 0.0f) {
      standsMs = standsMs > 0.0f ? std::lerp(standsMs, passTimes[i].ms, 0.05f) : passTimes[i].ms;
    }
  }
  const float most = landSettings.standsMs;
  if (standCount > mostStands / 100 * 94) {
    standsFit *= std::max(std::sqrt(0.90f * static_cast<float>(mostStands) / static_cast<float>(standCount)), 0.7f);
  } else if (most > 0.0f && standsMs > most) {
    standsFit *= 0.997f;
  } else if (standCount < mostStands / 100 * 80 && (most <= 0.0f || standsMs < 0.8f * most)) {
    standsFit *= 1.003f;
  }
  standsFit = std::clamp(standsFit, 0.1f, 1.0f);
}

float Renderer::Impl::standsSeen() const {
  constexpr float kPixels = 5.0f; // of the finished picture, in its middle. Painted from there on, no patch of it changes by more than 1.5 of 255
  return landSettings.standsSeen * standsFit / (kPixels * landView.pixel);
}

// What the camera sees, for land_stands.comp.
void Renderer::Impl::LandView::look(const Camera &camera, float aspect, float height, float sunHigh) {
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
uint32_t Renderer::Impl::recordStands(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye) {
  standCount = 0;
  if (!stands || !landOn || !landSettings.stands) {
    return 0;
  }
  LandStands &s = *stands;
  // About as many as in this slot's last frame; the rest of the room stays empty.
  uint32_t most = mostStands;
  if (s.used[frameSlot]) {
    check(vmaInvalidateAllocation(allocator, s.counted[frameSlot].allocation, 0, VK_WHOLE_SIZE), "vmaInvalidateAllocation");
    const uint32_t last = *static_cast<const uint32_t *>(s.counted[frameSlot].mapped);
    standCount = std::min(last, mostStands);
    // Turning brings many into view at once.
    s.lately = std::max(last, s.lately - s.lately / 64);
    most = std::min(mostStands, s.lately + s.lately / 4 + 32768);
  }
  s.used[frameSlot] = true;
  fitStands();
  constexpr float kPlantsNear = 14.0f; // kPlantsBounce, stand_place.glsl
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  vkCmdFillBuffer(cmd, tlasRecords.buffer, behind * kRecord, most * kRecord, 0);
  GpuStandView view;
  view.shadow = landView.shadow;
  std::memcpy(view.sides, landView.sides.data(), sizeof(view.sides));
  vkCmdUpdateBuffer(cmd, s.counter.buffer, 0, sizeof(view), &view);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  const uint32_t turn = static_cast<uint32_t>((frameNumber - cutFrame) & 1); // as scene.frameIndex goes
  if (plantsSway() > 0.0f) {
    GpuGustPush blow;
    blow.wind = wind;
    blow.gusts = s.gusts.address;
    blow.eye[0] = eye.x;
    blow.eye[1] = eye.z;
    blow.turn = turn;
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.blow);
    vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(blow), &blow);
    vkCmdDispatch(cmd, kGustCells / 8, kGustCells / 8, 1);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  }
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.place);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &materialSet, 0, nullptr);
  for (size_t i = 0; i < s.kinds.size(); ++i) {
    const GroundStand &kind = s.kinds[i];
    const float large = s.extents[i] * kind.size[1], reach = large * standsSeen();
    // The squares around the eye, and those in view as far as the thing is there.
    const float near = std::min(kPlantsNear + 21.0f * large, reach), beside = large * (1.5f + landView.shadow);
    std::array<float, 4> box{eye.x - near, eye.z - near, eye.x + near, eye.z + near};
    for (const auto &[x, z] : landView.around) {
      box = {std::min(box[0], eye.x + x * reach * 1.02f - beside), std::min(box[1], eye.z + z * reach * 1.02f - beside),
             std::max(box[2], eye.x + x * reach * 1.02f + beside), std::max(box[3], eye.z + z * reach * 1.02f + beside)};
    }
    GpuStandPush push;
    push.make = landMake();
    push.stands = s.stands.address;
    push.meshes = s.meshes.address;
    push.records = tlasRecords.address + behind * kRecord;
    push.counter = s.counter.address;
    push.seen = standsSeen();
    push.sway = plantsSway();
    push.gusts = s.gusts.address;
    push.turn = turn;
    push.time = wind.time;
    push.eye[0] = eye.x;
    push.eye[1] = eye.y;
    push.eye[2] = eye.z;
    push.stand = static_cast<uint32_t>(i);
    push.from[0] = static_cast<int32_t>(std::floor(box[0] / kind.every));
    push.from[1] = static_cast<int32_t>(std::floor(box[1] / kind.every));
    const uint32_t across = std::min(static_cast<uint32_t>((box[2] - box[0]) / kind.every) + 2, 4096u), along = std::min(static_cast<uint32_t>((box[3] - box[1]) / kind.every) + 2, 4096u);
    push.stand |= across << 16;
    push.pixel = landView.sidePixel;
    push.most = most;
    vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (across + 7) / 8, (along + 7) / 8, 1);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
  const VkBufferCopy copy{0, 0, 16};
  vkCmdCopyBuffer(cmd, s.counter.buffer, s.counted[frameSlot].buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  return most;
}

} // namespace meridian
