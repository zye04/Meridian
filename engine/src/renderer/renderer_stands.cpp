// What stands on the land near the eye: stones, plants (GroundStand, ground_cover.h). Every
// frame land_stands.comp goes through the squares around the eye and writes a record for the
// traced scene for each thing it finds there. Large things are seen from afar and small ones
// from near, so that there are about as many everywhere.
#include "pipeline_registry.h"
#include "renderer_impl.h"
#include "vulkan_util.h"

#include <meridian/geometry/model.h>
#include <meridian/geometry/stray.h>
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
  Buffer stands, meshes, tints, counter;
  std::array<Buffer, kFramesInFlight> counted;
  std::array<bool, kFramesInFlight> used{};
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline place = VK_NULL_HANDLE;
};

LandStands::~LandStands() {
  for (Buffer *buffer : {&stands, &meshes, &tints, &counter, &counted[0], &counted[1]}) {
    r.destroyBuffer(*buffer);
  }
  if (layout != VK_NULL_HANDLE) {
    destroyPipeline(r.device.device, place);
    vkDestroyPipelineLayout(r.device.device, layout, nullptr);
  }
}

void Renderer::setStands(const std::filesystem::path &path) {
  Impl &r = *impl_;
  r.stands.reset();
  const std::vector<GroundStand> kinds = loadGroundRecipe(path).stands;
  if (kinds.empty() || !r.rayTracing) {
    return;
  }
  auto made = std::make_shared<LandStands>(r);
  std::vector<GpuStand> stands;
  std::vector<GpuStandMesh> meshes;
  std::vector<std::array<float, 4>> tints;
  std::map<std::string, Model> models;
  for (const GroundStand &kind : kinds) {
    const std::filesystem::path file = path.parent_path() / kind.models;
    if (!std::filesystem::exists(file)) {
      std::printf("Missing %s: it stands nowhere\n", file.c_str());
      continue;
    }
    if (!models.contains(kind.models)) {
      models.emplace(kind.models, loadGltf(*this, file, Plants::None, true));
    }
    const Model &model = models.at(kind.models);
    GpuStand to;
    to.every = kind.every;
    to.often = kind.often;
    to.low = kind.size[0];
    to.high = std::max(kind.size[1], kind.size[0] * 1.001f);
    to.seen = kind.seen;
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
        throw std::runtime_error(path.string() + ": no kind before it is named " + kind.by);
      }
      to.stones = static_cast<uint32_t>(of - made->kinds.begin()) + 1;
    }
    std::ranges::copy(kind.steepness, to.steepness);
    std::ranges::copy(kind.debris, to.debris);
    std::ranges::copy(kind.look, to.look);
    to.wide = kind.wide;
    to.dense = kind.dense;
    std::ranges::copy(kind.water, to.water);
    std::ranges::copy(kind.stream, to.stream);
    std::ranges::copy(kind.altitude, to.altitude);
    std::vector<Vec3> finest;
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
      std::ranges::copy(to.meshCount / to.levels < kind.looks.size() ? kind.looks[to.meshCount / to.levels] : kind.look, one.look);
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
      if (to.meshCount % to.levels == 0) {
        finest = standing(data);
      } else {
        one.stray = std::max(strayFrom(finest, standing(data), data.indices), meshes[meshes.size() - 2].stray); // never less than the one before
      }
      ++to.meshCount;
    }
    if (to.meshCount % to.levels != 0) {
      throw std::runtime_error(file.string() + ": its shapes don't all have " + std::to_string(to.levels) + " levels");
    }
    if (to.meshCount > 0) {
      stands.push_back(to);
      tints.push_back({kind.tint[0], kind.tint[1], kind.tint[2], kind.vary});
      tints.push_back({kind.grain, kind.uneven, kind.sunk, kind.sway});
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
  made->counter = r.createBuffer(16, kStorage | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  for (Buffer &buffer : made->counted) {
    buffer = r.createBuffer(16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuStandPush)};
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = 1;
  info.pSetLayouts = &r.materialSetLayout;
  info.pushConstantRangeCount = 1;
  info.pPushConstantRanges = &push;
  check(vkCreatePipelineLayout(r.device.device, &info, nullptr, &made->layout), "vkCreatePipelineLayout");
  made->place = createComputePipeline(r.device.device, "land_stands.comp", made->layout);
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
std::pair<VkDeviceAddress, uint32_t> Renderer::Impl::standKinds() const {
  return stands ? std::pair{stands->stands.address, static_cast<uint32_t>(stands->kinds.size())} : std::pair{VkDeviceAddress{0}, 0u};
}

// Things reach as far as the machine can carry them: nobody sees where they end, since they are
// painted from there on (stand_place.glsl), so that is what gives way, and what grows.
void Renderer::Impl::fitStands() {
  const float asked = landSettings.framesPerSecond;
  // Room first: with too many, some would be missing.
  if (standCount > mostStands / 100 * 94) {
    standsFit *= std::max(std::sqrt(0.90f * static_cast<float>(mostStands) / static_cast<float>(standCount)), 0.7f);
  } else if (asked <= 0.0f) {
    if (standCount < mostStands / 100 * 80) {
      standsFit = std::min(standsFit * 1.004f, 1.0f);
    }
  } else if (gpuFrameMs > 0.0f) {
    gpuUsualMs = gpuUsualMs > 0.0f ? std::lerp(gpuUsualMs, gpuFrameMs, 0.05f) : gpuFrameMs;
    const float target = 1000.0f / asked;
    // Back to what the land asks for as soon as there is time; beyond it only with some to spare.
    if (gpuUsualMs > target) {
      standsFit *= 0.997f;
    } else if (gpuUsualMs < (standsFit < 1.0f ? 0.98f : 0.90f) * target && standCount < mostStands / 100 * 80) {
      standsFit *= 1.003f;
    }
  }
  standsFit = std::clamp(standsFit, 0.4f, asked > 0.0f ? 1.5f : 1.0f);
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
    most = std::min(mostStands, last + last / 4 + 4096);
  }
  s.used[frameSlot] = true;
  fitStands();
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  vkCmdFillBuffer(cmd, tlasRecords.buffer, behind * kRecord, most * kRecord, 0);
  vkCmdFillBuffer(cmd, s.counter.buffer, 0, VK_WHOLE_SIZE, 0);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.place);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, s.layout, 0, 1, &materialSet, 0, nullptr);
  for (size_t i = 0; i < s.kinds.size(); ++i) {
    const GroundStand &kind = s.kinds[i];
    const float reach = kind.seen * kind.size[1] * standsSeen();
    GpuStandPush push;
    push.make = landMake();
    push.stands = s.stands.address;
    push.meshes = s.meshes.address;
    push.records = tlasRecords.address + behind * kRecord;
    push.counter = s.counter.address;
    push.seen = standsSeen();
    push.sway = plantsSway();
    push.wind = wind;
    push.eye[0] = eye.x;
    push.eye[1] = eye.y;
    push.eye[2] = eye.z;
    push.stand = static_cast<uint32_t>(i);
    push.from[0] = static_cast<int32_t>(std::floor((eye.x - reach) / kind.every));
    push.from[1] = static_cast<int32_t>(std::floor((eye.z - reach) / kind.every));
    const uint32_t across = std::min(static_cast<uint32_t>(2.0f * reach / kind.every) + 2, 4096u);
    push.stand |= across << 16;
    push.pixel = landPixel;
    push.most = most;
    vkCmdPushConstants(cmd, s.layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (across + 7) / 8, (across + 7) / 8, 1);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_TRANSFER_READ_BIT);
  const VkBufferCopy copy{0, 0, 16};
  vkCmdCopyBuffer(cmd, s.counter.buffer, s.counted[frameSlot].buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  return most;
}

} // namespace meridian
