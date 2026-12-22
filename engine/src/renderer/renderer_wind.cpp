// The wind field on the GPU (wind_field.h, wind.glsl), and the plants moving
// in it (moving_parts.h) in the ray tracing structures.
// Every part of a plant has a BLAS that never changes; each frame,
// moving_pose.comp writes one TLAS record per part of the plants near the
// camera and one per plant beyond, and the TLAS is built anew. Triangles stay
// in the meshes' vertex pool, listed again part by part in movingIndices.
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <meridian/math/half.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace meridian {
namespace {

// Vulkan requires it of an acceleration structure's offset in its buffer.
constexpr VkDeviceSize kBlasAlignment = 256;
// Scratch memory of one batch of BLAS builds, about.
constexpr VkDeviceSize kBatchScratch = VkDeviceSize{128} << 20;

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize to) { return (value + to - 1) / to * to; }

} // namespace

void Renderer::setMovingParts(std::span<const MeshId> meshes, std::span<const MeshData> data,
                              std::span<const uint8_t> foliage,
                              const MovingParts &parts) {
  if (meshes.size() != data.size() || data.size() != parts.partOfTriangle.size() ||
      foliage.size() != data.size()) {
    throw std::runtime_error("setMovingParts: one mesh list per part list");
  }
  Impl::Plant plant;
  plant.parts = parts.parts;
  for (size_t m = 0; m < data.size(); ++m) {
    const std::vector<Vertex> &vertices = data[m].vertices;
    for (const Vertex &v : vertices) {
      plant.height = std::max(plant.height, v.position.y);
    }
    for (size_t i = 0; foliage[m] != 0 && i + 2 < data[m].indices.size(); i += 3) {
      const Vec3 a = vertices[data[m].indices[i]].position;
      plant.leafArea += 0.5f * length(cross(vertices[data[m].indices[i + 1]].position - a,
                                            vertices[data[m].indices[i + 2]].position - a));
    }
  }
  for (MeshId mesh : meshes) {
    plant.meshes.push_back(mesh.index);
  }
  // The triangles sorted by part, then by mesh.
  std::vector<std::vector<uint32_t>> counts(parts.parts.size(),
                                            std::vector<uint32_t>(data.size(), 0));
  for (size_t m = 0; m < data.size(); ++m) {
    for (uint16_t part : parts.partOfTriangle[m]) {
      ++counts[part][m];
    }
  }
  for (const MovingParts::Sleeve &s : parts.sleeves) {
    ++counts[s.part][s.mesh];
  }
  std::vector<std::vector<uint32_t>> next(parts.parts.size(),
                                          std::vector<uint32_t>(data.size(), 0));
  uint32_t first = 0;
  for (uint32_t p = 0; p < parts.parts.size(); ++p) {
    for (uint32_t m = 0; m < data.size(); ++m) {
      next[p][m] = first;
      if (counts[p][m] > 0) {
        plant.ranges.push_back({p, m, first, counts[p][m]});
      }
      first += 3 * counts[p][m];
    }
  }
  plant.indices.resize(first);
  for (size_t m = 0; m < data.size(); ++m) {
    for (size_t t = 0; t < parts.partOfTriangle[m].size(); ++t) {
      uint32_t &at = next[parts.partOfTriangle[m][t]][m];
      std::copy_n(data[m].indices.begin() + long(3 * t), 3, plant.indices.begin() + at);
      at += 3;
    }
  }
  for (const MovingParts::Sleeve &s : parts.sleeves) {
    uint32_t &at = next[s.part][s.mesh];
    std::copy_n(data[s.mesh].indices.begin() + long(3 * s.triangle), 3,
                plant.indices.begin() + at);
    at += 3;
  }
  impl_->plants.push_back(std::move(plant));
}

void Renderer::Impl::destroyMovingPlants() {
  for (VkAccelerationStructureKHR blas : partBlas) {
    dispatch.destroyAccelerationStructureKHR(blas, nullptr);
  }
  partBlas.clear();
  for (Buffer &buffer : partBlasBuffers) {
    destroyBuffer(buffer);
  }
  partBlasBuffers.clear();
  for (Buffer *buffer : {&moving, &movingParts, &movingPlants, &movingGeometries, &movingIndices,
                         &movingRecords, &movingCounter}) {
    destroyBuffer(*buffer);
    *buffer = {};
  }
  destroyPipeline(device.device, movingSelect);
  destroyPipeline(device.device, movingPose);
  vkDestroyPipelineLayout(device.device, movingLayout, nullptr);
  movingSelect = movingPose = VK_NULL_HANDLE;
  movingLayout = VK_NULL_HANDLE;
  plantsMoving = false;
}

std::vector<uint32_t> Renderer::Impl::buildMovingPlants(std::span<const Prototype> prototypes) {
  destroyMovingPlants();
  std::vector<uint32_t> plantOf(prototypes.size(), 0);
  if (!rayTracing) {
    return plantOf;
  }
  const auto start = std::chrono::steady_clock::now();
  std::vector<uint32_t> gpuPlant(plants.size(), 0); // + 1
  std::vector<const Plant *> used;
  for (size_t p = 0; p < prototypes.size(); ++p) {
    for (size_t i = 0; i < plants.size(); ++i) {
      if (!std::equal(plants[i].meshes.begin(), plants[i].meshes.end(),
                      prototypes[p].meshes.begin(), prototypes[p].meshes.end(),
                      [](uint32_t a, MeshId b) { return a == b.index; })) {
        continue;
      }
      if (gpuPlant[i] == 0) {
        used.push_back(&plants[i]);
        gpuPlant[i] = static_cast<uint32_t>(used.size());
      }
      plantOf[p] = gpuPlant[i];
      break;
    }
  }
  if (used.empty()) {
    return plantOf;
  }

  // The tables.
  struct Range {
    uint32_t part, mesh, firstIndex, triangles; // part: in gpuParts
  };
  std::vector<GpuMovingPart> gpuParts;
  std::vector<GpuMovingPlant> gpuPlants;
  std::vector<std::array<uint32_t, 2>> geometries;
  std::vector<uint32_t> indices;
  std::vector<Range> ranges;
  for (const Plant *plant : used) {
    const uint32_t firstPart = static_cast<uint32_t>(gpuParts.size());
    const uint32_t firstIndex = static_cast<uint32_t>(indices.size());
    GpuMovingPlant &entry = gpuPlants.emplace_back();
    entry.firstPart = firstPart;
    entry.partCount = static_cast<uint32_t>(plant->parts.size()) - 1;
    uint32_t stems = 0;
    for (uint32_t p = 0; p < plant->parts.size(); ++p) {
      const MovingPart &part = plant->parts[p];
      gpuParts.push_back({.pivot = part.pivot, .parent = part.parent, .toLoad = part.toLoad,
                          .axis = part.axis, .compliance = part.compliance,
                          .frequency = part.frequency});
      if (p > 0 && part.parent == 0) {
        ++stems;
        entry.stem = p;
      }
    }
    // Several stems can't sway as one: from afar such a plant rests.
    entry.stem = stems == 1 ? entry.stem : 0;
    uint32_t before = ~0u;
    for (const Plant::Range &range : plant->ranges) {
      if (range.part != before) {
        gpuParts[firstPart + range.part].firstGeometry = static_cast<uint32_t>(geometries.size());
        before = range.part;
      }
      geometries.push_back({plant->meshes[range.mesh], firstIndex + range.firstIndex});
      ranges.push_back({firstPart + range.part, plant->meshes[range.mesh],
                        firstIndex + range.firstIndex, range.triangles});
    }
    indices.insert(indices.end(), plant->indices.begin(), plant->indices.end());
  }

  constexpr VkBufferUsageFlags kStorage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  constexpr VkBufferUsageFlags kBuildInput =
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  constexpr VmaAllocationCreateFlags kStaging =
      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  const VkDeviceSize indexBytes = indices.size() * sizeof(uint32_t);
  movingIndices =
      createBuffer(indexBytes, kStorage | kBuildInput | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  {
    Buffer staging = createBuffer(indexBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, kStaging);
    std::copy(indices.begin(), indices.end(), static_cast<uint32_t *>(staging.mapped));
    check(vmaFlushAllocation(allocator, staging.allocation, 0, VK_WHOLE_SIZE),
          "vmaFlushAllocation");
    submitNow([&](VkCommandBuffer cmd) {
      const VkBufferCopy copy{0, 0, indexBytes};
      vkCmdCopyBuffer(cmd, staging.buffer, movingIndices.buffer, 1, &copy);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_SHADER_READ_BIT);
    });
    destroyBuffer(staging);
  }

  // One BLAS per part, in batches.
  VkDeviceSize blasBytes = 0;
  Buffer transforms = createBuffer(ranges.size() * sizeof(VkTransformMatrixKHR), kBuildInput,
                                   kStaging, 16);
  auto *transformData = static_cast<VkTransformMatrixKHR *>(transforms.mapped);
  std::vector<VkAccelerationStructureGeometryKHR> blasGeometries;
  std::vector<VkAccelerationStructureBuildRangeInfoKHR> buildRanges;
  for (size_t i = 0; i < ranges.size(); ++i) {
    blasGeometries.push_back(blasGeometry(
        meshes.at(ranges[i].mesh),
        movingIndices.address + VkDeviceSize{ranges[i].firstIndex} * sizeof(uint32_t),
        transformData[i], transforms.address + i * sizeof(VkTransformMatrixKHR)));
    buildRanges.push_back({ranges[i].triangles, 0, 0, 0});
  }
  check(vmaFlushAllocation(allocator, transforms.allocation, 0, VK_WHOLE_SIZE),
        "vmaFlushAllocation");
  const auto createIn = [&](const Buffer &buffer, VkDeviceSize offset, VkDeviceSize size) {
    VkAccelerationStructureCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    info.buffer = buffer.buffer;
    info.offset = offset;
    info.size = size;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    check(dispatch.createAccelerationStructureKHR(&info, nullptr, &handle),
          "vkCreateAccelerationStructureKHR");
    return handle;
  };
  constexpr VkBufferUsageFlags kBlasUsage =
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  for (size_t next = 0; next < ranges.size();) {
    struct Build {
      uint32_t part;
      size_t range;
      VkDeviceSize offset, size, scratch;
    };
    std::vector<Build> builds;
    std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
    std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> rangePointers;
    VkDeviceSize bytes = 0, scratchBytes = 0;
    while (next < ranges.size() && (builds.empty() || scratchBytes < kBatchScratch)) {
      size_t end = next;
      std::vector<uint32_t> triangles;
      while (end < ranges.size() && ranges[end].part == ranges[next].part) {
        triangles.push_back(ranges[end++].triangles);
      }
      VkAccelerationStructureBuildGeometryInfoKHR info{};
      info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
      info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
      info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR |
                   VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
      info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
      info.geometryCount = static_cast<uint32_t>(end - next);
      info.pGeometries = &blasGeometries[next];
      VkAccelerationStructureBuildSizesInfoKHR sizes{};
      sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
      dispatch.getAccelerationStructureBuildSizesKHR(
          VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, triangles.data(), &sizes);
      builds.push_back(
          {ranges[next].part, next, bytes, sizes.accelerationStructureSize, scratchBytes});
      infos.push_back(info);
      rangePointers.push_back(&buildRanges[next]);
      bytes = alignUp(bytes + sizes.accelerationStructureSize, kBlasAlignment);
      scratchBytes = alignUp(scratchBytes + sizes.buildScratchSize, scratchAlignment);
      next = end;
    }
    Buffer built = createBuffer(bytes, kBlasUsage, 0);
    Buffer scratch = createBuffer(scratchBytes, kStorage, 0, scratchAlignment);
    const uint32_t count = static_cast<uint32_t>(builds.size());
    std::vector<VkAccelerationStructureKHR> handles;
    for (uint32_t i = 0; i < count; ++i) {
      handles.push_back(createIn(built, builds[i].offset, builds[i].size));
      infos[i].dstAccelerationStructure = handles[i];
      infos[i].scratchData.deviceAddress = scratch.address + builds[i].scratch;
    }
    VkQueryPoolCreateInfo queryInfo{};
    queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    queryInfo.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
    queryInfo.queryCount = count;
    VkQueryPool query = VK_NULL_HANDLE;
    check(vkCreateQueryPool(device.device, &queryInfo, nullptr, &query), "vkCreateQueryPool");
    submitNow([&](VkCommandBuffer cmd) {
      vkCmdResetQueryPool(cmd, query, 0, count);
      {
        [[maybe_unused]] DriverLeakScope driverLeak;
        dispatch.cmdBuildAccelerationStructuresKHR(cmd, count, infos.data(), rangePointers.data());
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
      dispatch.cmdWriteAccelerationStructuresPropertiesKHR(
          cmd, count, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR,
          query, 0);
    });
    std::vector<VkDeviceSize> compacted(count);
    check(vkGetQueryPoolResults(device.device, query, 0, count, count * sizeof(VkDeviceSize),
                                compacted.data(), sizeof(VkDeviceSize),
                                VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT),
          "vkGetQueryPoolResults");
    vkDestroyQueryPool(device.device, query, nullptr);
    destroyBuffer(scratch);

    VkDeviceSize total = 0;
    std::vector<VkDeviceSize> offsets;
    for (VkDeviceSize size : compacted) {
      offsets.push_back(total);
      total = alignUp(total + size, kBlasAlignment);
    }
    partBlasBuffers.push_back(createBuffer(total, kBlasUsage, 0));
    blasBytes += total;
    const size_t firstBlas = partBlas.size();
    for (uint32_t i = 0; i < count; ++i) {
      partBlas.push_back(createIn(partBlasBuffers.back(), offsets[i], compacted[i]));
      VkAccelerationStructureDeviceAddressInfoKHR addressInfo{};
      addressInfo.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
      addressInfo.accelerationStructure = partBlas.back();
      gpuParts[builds[i].part].blas =
          dispatch.getAccelerationStructureDeviceAddressKHR(&addressInfo);
    }
    submitNow([&](VkCommandBuffer cmd) {
      for (uint32_t i = 0; i < count; ++i) {
        VkCopyAccelerationStructureInfoKHR copy{};
        copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
        copy.src = handles[i];
        copy.dst = partBlas[firstBlas + i];
        copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
        dispatch.cmdCopyAccelerationStructureKHR(cmd, &copy);
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    });
    for (VkAccelerationStructureKHR handle : handles) {
      dispatch.destroyAccelerationStructureKHR(handle, nullptr);
    }
    destroyBuffer(built);
  }
  destroyBuffer(transforms);

  movingParts = uploadStorage(gpuParts.data(), gpuParts.size() * sizeof(GpuMovingPart));
  movingPlants = uploadStorage(gpuPlants.data(), gpuPlants.size() * sizeof(GpuMovingPlant));
  movingGeometries = uploadStorage(geometries.data(), geometries.size() * sizeof(geometries[0]));
  movingRecords = createBuffer(VkDeviceSize{kMaxPartRecords} * 2 * sizeof(uint32_t), kStorage, 0);
  moving = createBuffer(sizeof(GpuMoving), kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  movingCounter = createBuffer(2 * sizeof(uint32_t), kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                   VMA_ALLOCATION_CREATE_MAPPED_BIT);

  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(MovingPoseConstants)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(device.device, &layoutInfo, nullptr, &movingLayout),
        "vkCreatePipelineLayout");
  movingSelect = createComputePipeline(device.device, "moving_select.comp", movingLayout);
  movingPose = createComputePipeline(device.device, "moving_pose.comp", movingLayout);

  std::printf("Moving plants: %zu plants, %zu parts, %.1f M triangles, BLAS %.0f MiB, indices "
              "%.0f MiB, %.0f ms\n",
              used.size(), partBlas.size(), double(indices.size()) / 3e6,
              double(blasBytes) / (1 << 20), double(indexBytes) / (1 << 20),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                  .count());
  return plantOf;
}

void Renderer::Impl::recordMovingPlants(VkCommandBuffer cmd, FrameData &frame, bool move,
                                        Vec3 camera) {
  if (moving.buffer == VK_NULL_HANDLE) {
    return;
  }
  // Both frames in flight share the records: earlier frames' rays and builds
  // must be done with them.
  memoryBarrier(cmd,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                    VK_ACCESS_2_TRANSFER_WRITE_BIT);
  const GpuMoving table{movingParts.address,   movingPlants.address, movingGeometries.address,
                        movingIndices.address, movingRecords.address,
                        move ? plantReach : 0.0f, move ? plantWind : 0.0f};
  vkCmdUpdateBuffer(cmd, moving.buffer, 0, sizeof(table), &table);
  vkCmdFillBuffer(cmd, movingCounter.buffer, 0, VK_WHOLE_SIZE, 0);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);

  MovingPoseConstants push;
  push.moving = moving.address;
  push.placed = placedInstances.address;
  push.prototypes = prototypeTable.address;
  push.records = tlasRecords.address;
  push.counter = movingCounter.address;
  push.count = placedCount;
  push.capacity = kMaxPartRecords;
  push.camera[0] = camera.x;
  push.camera[1] = camera.y;
  push.camera[2] = camera.z;
  push.wind = wind;
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, movingSelect);
  vkCmdPushConstants(cmd, movingLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, (placedCount + 63) / 64, 1, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                    VK_PIPELINE_STAGE_2_HOST_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
  if (move) {
    push.records = tlasRecords.address + (VkDeviceSize{placedCount} + instances.size()) *
                                             sizeof(VkAccelerationStructureInstanceKHR);
    push.count = kMaxPartRecords;
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, movingPose);
    vkCmdPushConstants(cmd, movingLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (kMaxPartRecords + 63) / 64, 1, 1);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_SHADER_READ_BIT);
  plantsMoving = move;
  buildTlas(cmd, frame);
}

void Renderer::setWindSources(std::span<const WindSource> sources) {
  const size_t count = std::min<size_t>(sources.size(), kMaxWindSources);
  impl_->windField.sources.assign(sources.begin(), sources.begin() + ptrdiff_t(count));
}

Vec3 Renderer::windAt(Vec3 position) const {
  const float ground = impl_->heightfield.samples.empty()
                           ? 0.0f
                           : impl_->heightfield.heightAt(position.x, position.z);
  return impl_->windField.at(impl_->air, position, std::max(position.y - ground, 0.0f));
}

void Renderer::Impl::uploadWindLand(const Heightfield &field) {
  const auto start = std::chrono::steady_clock::now();
  destroyBuffer(windLand);
  destroyBuffer(windCover);
  windField.cover = {};
  windField.land = field.samples.empty() ? WindLand{} : bakeWindLand(field);
  gpuWindField = {};
  const WindLand &land = windField.land;
  if (land.size == 0) {
    return;
  }
  const auto halves = [](float a, float b) {
    return uint32_t(floatToHalf(a)) | uint32_t(floatToHalf(b)) << 16;
  };
  std::vector<GpuWindLand> texels(land.flow.size());
  for (size_t i = 0; i < texels.size(); ++i) {
    texels[i].flowXX = halves(land.flow[i][0], land.flow[i][1]);
    texels[i].flowZZ = halves(land.flow[i][2], land.flow[i][3]);
    texels[i].slope = halves(land.slope[i][0], land.slope[i][1]);
    for (uint32_t d = 0; d < 8; ++d) {
      texels[i].open[d / 4] |= uint32_t(std::lround(land.open[i][d] * 255.0f)) << (8 * (d % 4));
    }
  }
  windLand = uploadStorage(texels.data(), texels.size() * sizeof(GpuWindLand));
  gpuWindField.landPeriod[0] = land.periodX;
  gpuWindField.landPeriod[1] = land.periodZ;
  gpuWindField.landSize = land.size;
  gpuWindField.land = windLand.address;
  std::printf("Wind over the land: %u x %u cells of %.1f m, %.0f ms\n", land.size, land.size,
              land.periodX / float(land.size),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                  .count());
}

// The plants placed at load; streamed ones and what the game adds count as
// the ground's roughness.
void Renderer::Impl::buildWindCover(std::span<const Prototype> prototypes) {
  const auto start = std::chrono::steady_clock::now();
  destroyBuffer(windCover);
  windField.cover = {};
  gpuWindField.cover = 0;
  gpuWindField.coverWidth = gpuWindField.coverHeight = 0;
  std::vector<std::array<float, 2>> covers;
  bool any = false;
  for (const Prototype &prototype : prototypes) {
    std::array<float, 2> &cover = covers.emplace_back();
    for (const Plant &plant : plants) {
      if (std::equal(plant.meshes.begin(), plant.meshes.end(), prototype.meshes.begin(),
                     prototype.meshes.end(),
                     [](uint32_t a, MeshId b) { return a == b.index; })) {
        cover = {plant.height, plant.leafArea};
        any = true;
        break;
      }
    }
  }
  if (!any || placedCount == 0) {
    return;
  }
  // Cells of 8 m, or as many as 1024 a side.
  const float extentX = float(heightfield.width - 1) * heightfield.spacing;
  const float extentZ = float(heightfield.height - 1) * heightfield.spacing;
  WindCoverConstants push;
  push.cell = std::max(8.0f, std::max(extentX, extentZ) / 1024.0f);
  push.width = uint32_t(std::ceil(extentX / push.cell));
  push.height = uint32_t(std::ceil(extentZ / push.cell));
  push.origin[0] = -0.5f * extentX;
  push.origin[1] = -0.5f * extentZ;
  const size_t cellCount = size_t{push.width} * push.height;
  Buffer table = uploadStorage(covers.data(), covers.size() * sizeof(covers[0]));
  Buffer sums = createBuffer(cellCount * 2 * sizeof(uint32_t),
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                             VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                 VMA_ALLOCATION_CREATE_MAPPED_BIT);
  push.placed = placedInstances.address;
  push.plants = table.address;
  push.cells = sums.address;
  push.count = placedCount;
  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &range;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  check(vkCreatePipelineLayout(device.device, &layoutInfo, nullptr, &layout),
        "vkCreatePipelineLayout");
  VkPipeline pipeline = createComputePipeline(device.device, "wind_cover.comp", layout);
  constexpr uint32_t kGroups = 65535; // per dispatch, at least (Vulkan's limit)
  submitNow([&](VkCommandBuffer cmd) {
    vkCmdFillBuffer(cmd, sums.buffer, 0, VK_WHOLE_SIZE, 0);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    for (uint32_t first = 0; first < placedCount; first += kGroups * 64) {
      WindCoverConstants batch = push;
      batch.placed = placedInstances.address + VkDeviceSize{first} * sizeof(PlacedInstance);
      batch.count = std::min(placedCount - first, kGroups * 64);
      vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(batch), &batch);
      vkCmdDispatch(cmd, (batch.count + 63) / 64, 1, 1);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT,
                  VK_ACCESS_2_HOST_READ_BIT);
  });
  check(vmaInvalidateAllocation(allocator, sums.allocation, 0, VK_WHOLE_SIZE),
        "vmaInvalidateAllocation");
  const auto *data = static_cast<const uint32_t *>(sums.mapped);
  std::vector<Canopy> canopy(cellCount);
  uint32_t covered = 0;
  double leaves = 0.0, heights = 0.0;
  for (size_t i = 0; i < cellCount; ++i) {
    const float area = float(data[2 * i]) / 16.0f;
    if (area > 0.0f) {
      canopy[i] = {float(data[2 * i + 1]) / 16.0f / area, area / (push.cell * push.cell)};
      ++covered;
      leaves += canopy[i].leafArea;
      heights += canopy[i].height;
    }
  }
  destroyBuffer(sums);
  destroyBuffer(table);
  destroyPipeline(device.device, pipeline);
  vkDestroyPipelineLayout(device.device, layout, nullptr);

  windField.cover = bakeWindCover(canopy, push.width, push.height, push.cell, push.origin[0],
                                  push.origin[1]);
  const WindCover &cover = windField.cover;
  windCover = uploadStorage(cover.air.data(), cover.air.size() * sizeof(uint32_t));
  gpuWindField.coverOrigin[0] = cover.originX;
  gpuWindField.coverOrigin[1] = cover.originZ;
  gpuWindField.coverWidth = cover.width;
  gpuWindField.coverHeight = cover.height;
  gpuWindField.coverCell = cover.cell;
  gpuWindField.cover = windCover.address;
  std::printf("Wind in the cover: %u x %u cells of %.1f m, %.0f %% covered (mean height %.1f m, "
              "leaf area %.1f), %.0f ms\n",
              cover.width, cover.height, cover.cell, 100.0 * covered / double(cellCount),
              heights / std::max(covered, 1u), leaves / std::max(covered, 1u),
              std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                  .count());
}

void Renderer::Impl::updateWind(FrameData &frame, Vec3 sunDirection) {
  air.heating = slopeHeating(sunDirection.y, weather.coverage);
  wind.heating = air.heating;
  gpuWindField.sourceCount = uint32_t(windField.sources.size());
  for (size_t i = 0; i < windField.sources.size(); ++i) {
    const WindSource &s = windField.sources[i];
    gpuWindField.sources[i] = {{s.position.x, s.position.y, s.position.z, s.radius},
                               {s.velocity.x, s.velocity.y, s.velocity.z, s.outward},
                               {s.swirl, 0.0f, 0.0f, 0.0f}};
  }
  // Land and cover are the same for both; a replaced one's buffer is gone.
  previousWindField.land = gpuWindField.land;
  previousWindField.cover = gpuWindField.cover;
  if (previousWindField.landSize != gpuWindField.landSize ||
      previousWindField.coverWidth != gpuWindField.coverWidth || !historyValid) {
    previousWindField = gpuWindField;
  }
  auto *fields = static_cast<GpuWindField *>(frame.windField.mapped);
  fields[0] = gpuWindField;
  fields[1] = previousWindField;
  check(vmaFlushAllocation(allocator, frame.windField.allocation, 0, VK_WHOLE_SIZE),
        "vmaFlushAllocation");
  previousWindField = gpuWindField;
  wind.field = frame.windField.address;
  previousWind.field = frame.windField.address + sizeof(GpuWindField);
}

} // namespace meridian
