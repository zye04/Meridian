#include "renderer_impl.h"

#include <bit>
#include <meridian/core/log.h>
#include <meridian/geometry/vertex_pack.h>

#include <algorithm>
#include <cstring>
#include <numbers>
#include <stdexcept>

namespace meridian {

Buffer Renderer::Impl::createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                    VmaAllocationCreateFlags flags,
                                    VkDeviceSize alignment) {
  VkBufferCreateInfo bufferInfo{};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = size;
  bufferInfo.usage = usage;

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
  allocInfo.flags = flags;

  Buffer buffer;
  VmaAllocationInfo info{};
  check(vmaCreateBufferWithAlignment(allocator, &bufferInfo, &allocInfo,
                                     alignment, &buffer.buffer,
                                     &buffer.allocation, &info),
        "vmaCreateBufferWithAlignment");
  buffer.mapped = info.pMappedData;
  buffer.size = size;
  memory.take(allocator, buffer.allocation);
  if (flags == 0) {
    // Past the device-local budget VMA silently falls back to system memory,
    // which every later GPU read then pays for over PCIe.
    VkMemoryPropertyFlags properties = 0;
    vmaGetMemoryTypeProperties(allocator, info.memoryType, &properties);
    if (!(properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
      std::fprintf(stderr, "warning: a %.0f MiB GPU buffer is outside device memory\n",
                   static_cast<double>(size) / (1 << 20));
    }
  }

  if (usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) {
    VkBufferDeviceAddressInfo addressInfo{};
    addressInfo.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    addressInfo.buffer = buffer.buffer;
    buffer.address = vkGetBufferDeviceAddress(device.device, &addressInfo);
  }
  return buffer;
}

std::vector<MemoryShare> Renderer::memoryShares() const { return impl_->memory.shares(); }

void Renderer::Impl::destroyBuffer(Buffer &buffer) {
  memory.giveBack(allocator, buffer.allocation);
  vmaDestroyBuffer(allocator, buffer.buffer, buffer.allocation);
  buffer = {};
}

Buffer Renderer::Impl::grownPool(const Buffer &pool, VkDeviceSize bytes,
                                 VkBufferUsageFlags usage) {
  if (bytes <= pool.size) {
    return {};
  }
  return createBuffer(std::min(std::max(bytes, pool.size + pool.size / 2), maxBufferSize),
                      usage, 0);
}

Renderer::Impl::MemoryUse Renderer::Impl::memoryUse() const {
  VmaTotalStatistics stats;
  vmaCalculateStatistics(allocator, &stats);
  const VkPhysicalDeviceMemoryProperties *properties = nullptr;
  vmaGetMemoryProperties(allocator, &properties);
  MemoryUse use;
  use.all = stats.total.statistics.blockBytes;
  for (uint32_t h = 0; h < properties->memoryHeapCount; ++h) {
    if (properties->memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
      use.deviceLocal += stats.memoryHeap[h].statistics.blockBytes;
    }
  }
  return use;
}

AccelerationStructure
Renderer::Impl::createAccelerationStructure(VkAccelerationStructureTypeKHR type,
                                            VkDeviceSize size) {
  AccelerationStructure as;
  as.buffer = createBuffer(size,
                           VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR |
                               VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           0);

  VkAccelerationStructureCreateInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
  info.buffer = as.buffer.buffer;
  info.size = size;
  info.type = type;
  check(dispatch.createAccelerationStructureKHR(&info, nullptr, &as.handle),
        "vkCreateAccelerationStructureKHR");

  VkAccelerationStructureDeviceAddressInfoKHR addressInfo{};
  addressInfo.sType =
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
  addressInfo.accelerationStructure = as.handle;
  as.address = dispatch.getAccelerationStructureDeviceAddressKHR(&addressInfo);
  as.size = size;
  return as;
}

void Renderer::Impl::destroyAccelerationStructure(AccelerationStructure &as) {
  dispatch.destroyAccelerationStructureKHR(as.handle, nullptr);
  destroyBuffer(as.buffer);
  as = {};
}

// A mesh's triangles for a BLAS: `indices` holds the address of its first
// index; its dequantization (vertex_pack.h) goes to `transform`, which the
// GPU reads at `transformAddress`.
VkAccelerationStructureGeometryKHR
Renderer::Impl::blasGeometry(const GpuMesh &mesh, VkDeviceAddress indices,
                             VkTransformMatrixKHR &transform, VkDeviceAddress transformAddress) {
  VkAccelerationStructureGeometryKHR geometry{};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  // Alpha-masked geometry must reach the shader's alpha test.
  geometry.flags = mesh.alphaMode == AlphaMode::Mask ? 0 : VK_GEOMETRY_OPAQUE_BIT_KHR;
  auto &triangles = geometry.geometry.triangles;
  triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
  triangles.vertexFormat = VK_FORMAT_R16G16B16A16_SNORM;
  triangles.vertexData.deviceAddress =
      vertexPool.address + VkDeviceSize(mesh.vertexOffset) * sizeof(PackedVertex);
  triangles.vertexStride = sizeof(PackedVertex);
  transform = {{{mesh.halfExtent.x, 0.0f, 0.0f, mesh.boundsCenter.x},
                {0.0f, mesh.halfExtent.y, 0.0f, mesh.boundsCenter.y},
                {0.0f, 0.0f, mesh.halfExtent.z, mesh.boundsCenter.z}}};
  triangles.transformData.deviceAddress = transformAddress;
  triangles.maxVertex = mesh.vertexCount - 1;
  triangles.indexType = VK_INDEX_TYPE_UINT32;
  triangles.indexData.deviceAddress = indices;
  return geometry;
}

AccelerationStructure Renderer::Impl::buildBlas(std::span<const uint32_t> meshIndices, VkDeviceSize *builtBytes) { return buildTogether(std::span(&meshIndices, 1), builtBytes).front(); }

void Renderer::Impl::buildBlases(std::span<const uint32_t> meshIndices) {
  std::vector<uint32_t> missing;
  for (const uint32_t index : meshIndices) {
    if (meshes.at(index).blas.handle == VK_NULL_HANDLE) {
      missing.push_back(index);
    }
  }
  std::ranges::sort(missing);
  missing.erase(std::ranges::unique(missing).begin(), missing.end());
  constexpr uint32_t kTriangles = 2u << 20, kTogether = 1024; // so many at once, or one: they are waited for
  for (size_t first = 0; first < missing.size();) {
    std::vector<std::span<const uint32_t>> each;
    for (uint32_t triangles = 0; first + each.size() < missing.size() && each.size() < kTogether;) {
      const uint32_t &index = missing[first + each.size()];
      triangles += meshes.at(index).indexCount / 3;
      if (!each.empty() && triangles > kTriangles) {
        break;
      }
      each.emplace_back(&index, 1);
    }
    const std::vector<AccelerationStructure> built = buildTogether(each);
    for (size_t k = 0; k < built.size(); ++k) {
      meshes.at(missing[first + k]).blas = built[k];
    }
    first += built.size();
  }
}

std::vector<AccelerationStructure> Renderer::Impl::buildTogether(std::span<const std::span<const uint32_t>> groups, VkDeviceSize *builtBytes) {
  const MemoryOwner owner("ray structures of models");
  struct Group {
    std::vector<VkAccelerationStructureGeometryKHR> geometries;
    std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
    std::vector<uint32_t> triangleCounts;
    std::vector<VkAccelerationStructureTrianglesOpacityMicromapEXT> links;
    VkDeviceSize scratch = 0; // where its own begins
  };
  const auto count = static_cast<uint32_t>(groups.size());
  std::vector<Group> of(count);
  size_t all = 0;
  std::vector<uint32_t> every;
  for (const std::span<const uint32_t> meshIndices : groups) {
    all += meshIndices.size();
    every.insert(every.end(), meshIndices.begin(), meshIndices.end());
  }
  makeMicromaps(every);
  // Each geometry's transform dequantizes its mesh's snorm16 positions
  // (vertex_pack.h); a BLAS holds several meshes, so the TLAS instance
  // transform can't.
  Buffer transforms = createBuffer(all * sizeof(VkTransformMatrixKHR), VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, 16);
  auto *transformData = static_cast<VkTransformMatrixKHR *>(transforms.mapped);
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> builds(count);
  std::vector<AccelerationStructure> built(count);
  std::vector<VkAccelerationStructureKHR> handles(count);
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> ranges(count);
  VkDeviceSize scratchBytes = 0, structureBytes = 0;
  size_t t = 0;
  for (uint32_t k = 0; k < count; ++k) {
    Group &group = of[k];
    group.links.resize(groups[k].size());
    for (const uint32_t index : groups[k]) {
      const GpuMesh &mesh = meshes.at(index);
      const size_t g = group.geometries.size();
      group.geometries.push_back(blasGeometry(mesh, indexPool.address + VkDeviceSize{mesh.firstIndex} * sizeof(uint32_t), transformData[t], transforms.address + t * sizeof(VkTransformMatrixKHR)));
      ++t;
      if (attachMicromap(index, group.links[g])) {
        group.geometries.back().geometry.triangles.pNext = &group.links[g];
      }
      group.triangleCounts.push_back(mesh.indexCount / 3);
      group.ranges.push_back({mesh.indexCount / 3, 0, 0, 0});
    }
    VkAccelerationStructureBuildGeometryInfoKHR &build = builds[k];
    build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    build.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    build.geometryCount = static_cast<uint32_t>(group.geometries.size());
    build.pGeometries = group.geometries.data();
    VkAccelerationStructureBuildSizesInfoKHR sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    dispatch.getAccelerationStructureBuildSizesKHR(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, group.triangleCounts.data(), &sizes);
    built[k] = createAccelerationStructure(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sizes.accelerationStructureSize);
    handles[k] = build.dstAccelerationStructure = built[k].handle;
    ranges[k] = group.ranges.data();
    const VkDeviceSize step = std::max<VkDeviceSize>(scratchAlignment, 1);
    group.scratch = (scratchBytes + step - 1) / step * step;
    scratchBytes = group.scratch + sizes.buildScratchSize;
    structureBytes += sizes.accelerationStructureSize;
  }
  check(vmaFlushAllocation(allocator, transforms.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  Buffer scratch = createBuffer(scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, scratchAlignment);
  for (uint32_t k = 0; k < count; ++k) {
    builds[k].scratchData.deviceAddress = scratch.address + of[k].scratch;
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
      DriverLeakScope driverLeak;
      dispatch.cmdBuildAccelerationStructuresKHR(cmd, count, builds.data(), ranges.data());
    }
    // Property queries and copies run in the build stage too (without
    // VK_KHR_ray_tracing_maintenance1).
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
    dispatch.cmdWriteAccelerationStructuresPropertiesKHR(cmd, count, handles.data(), VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, query, 0);
  });
  std::vector<VkDeviceSize> bytes(count);
  check(vkGetQueryPoolResults(device.device, query, 0, count, bytes.size() * sizeof(bytes[0]), bytes.data(), sizeof(bytes[0]), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT), "vkGetQueryPoolResults");
  vkDestroyQueryPool(device.device, query, nullptr);
  destroyBuffer(scratch);
  destroyBuffer(transforms);

  std::vector<AccelerationStructure> compacted;
  for (const VkDeviceSize one : bytes) {
    compacted.push_back(createAccelerationStructure(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, one));
  }
  submitNow([&](VkCommandBuffer cmd) {
    for (uint32_t k = 0; k < count; ++k) {
      VkCopyAccelerationStructureInfoKHR copy{};
      copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
      copy.src = built[k].handle;
      copy.dst = compacted[k].handle;
      copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
      dispatch.cmdCopyAccelerationStructureKHR(cmd, &copy);
    }
    // Later TLAS builds and ray queries reference them.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  });
  if (builtBytes) {
    *builtBytes = structureBytes;
  }
  for (AccelerationStructure &one : built) {
    destroyAccelerationStructure(one);
  }
  return compacted;
}

// A GPU-only 2D image, or 3D when extent.depth > 1.
Image Renderer::Impl::createImage(VkFormat format, VkExtent3D extent,
                                  VkImageUsageFlags usage,
                                  VkImageAspectFlags aspect,
                                  uint32_t mipLevels) {
  const bool is3d = extent.depth > 1;
  VkImageCreateInfo imageInfo{};
  imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageInfo.imageType = is3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
  imageInfo.format = format;
  imageInfo.extent = extent;
  imageInfo.mipLevels = mipLevels;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = usage;

  VmaAllocationCreateInfo allocInfo{};
  allocInfo.usage = VMA_MEMORY_USAGE_AUTO;
  // Render targets get their own allocation, which drivers handle best;
  // sampled textures share larger blocks.
  if (usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
               VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
    allocInfo.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
  }

  Image image;
  check(vmaCreateImage(allocator, &imageInfo, &allocInfo, &image.image,
                       &image.allocation, nullptr),
        "vmaCreateImage");
  memory.take(allocator, image.allocation);

  VkImageViewCreateInfo viewInfo{};
  viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  viewInfo.image = image.image;
  viewInfo.viewType = is3d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = format;
  viewInfo.subresourceRange.aspectMask = aspect;
  viewInfo.subresourceRange.levelCount = mipLevels;
  viewInfo.subresourceRange.layerCount = 1;
  check(vkCreateImageView(device.device, &viewInfo, nullptr, &image.view),
        "vkCreateImageView");
  return image;
}

Image Renderer::Impl::createRenderImage(VkFormat format,
                                        VkImageUsageFlags usage,
                                        VkImageAspectFlags aspect) {
  return createImage(format, {renderExtent.width, renderExtent.height, 1}, usage,
                     aspect);
}

Image Renderer::Impl::createDisplayImage(VkFormat format,
                                         VkImageUsageFlags usage,
                                         VkImageAspectFlags aspect) {
  return createImage(format,
                     {swapchain.extent.width, swapchain.extent.height, 1},
                     usage, aspect);
}

void Renderer::Impl::destroyImage(Image &image) {
  vkDestroyImageView(device.device, image.view, nullptr);
  memory.giveBack(allocator, image.allocation);
  vmaDestroyImage(allocator, image.image, image.allocation);
  image = {};
}

bool Renderer::hasTexture(uint64_t contentKey) const {
  return impl_->texturesByContent.contains(contentKey);
}

TextureId Renderer::uploadTexture(uint64_t contentKey,
                                  const std::function<TextureData()> &load) {
  if (auto it = impl_->texturesByContent.find(contentKey); it != impl_->texturesByContent.end()) {
    return it->second;
  }
  const TextureId id = uploadTexture(load());
  impl_->texturesByContent.emplace(contentKey, id);
  return id;
}

TextureId Renderer::uploadTexture(const TextureData &texture) {
  const MemoryOwner owner("textures");
  if (impl_->textures.size() == kMaxTextures) {
    throw std::runtime_error("texture table is full");
  }
  const VkFormat format = texture.colorSpace == ColorSpace::Srgb
                              ? VK_FORMAT_BC7_SRGB_BLOCK
                              : VK_FORMAT_BC7_UNORM_BLOCK;
  const auto mipCount = static_cast<uint32_t>(texture.mips.size());
  Image image = impl_->createImage(
      format, {texture.width, texture.height, 1},
      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
      VK_IMAGE_ASPECT_COLOR_BIT, mipCount);

  VkDeviceSize totalBytes = 0;
  for (const auto &mip : texture.mips) {
    totalBytes += mip.size();
  }
  Buffer staging = impl_->createBuffer(
      totalBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
      VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
          VMA_ALLOCATION_CREATE_MAPPED_BIT);

  std::vector<VkBufferImageCopy> regions(mipCount);
  VkDeviceSize offset = 0;
  for (uint32_t level = 0; level < mipCount; ++level) {
    std::memcpy(static_cast<char *>(staging.mapped) + offset,
                texture.mips[level].data(), texture.mips[level].size());
    VkBufferImageCopy &region = regions[level];
    region.bufferOffset = offset;
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
    region.imageExtent = {std::max(1u, texture.width >> level),
                          std::max(1u, texture.height >> level), 1};
    offset += texture.mips[level].size();
  }
  check(vmaFlushAllocation(impl_->allocator, staging.allocation, 0,
                           VK_WHOLE_SIZE),
        "vmaFlushAllocation");

  impl_->submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {image.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_WRITE_BIT});
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipCount,
                           regions.data());
    transitionImage(cmd, {image.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  });
  impl_->destroyBuffer(staging);

  const auto index = static_cast<uint32_t>(impl_->textures.size());
  VkDescriptorImageInfo imageInfo{impl_->textureSampler, image.view,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = impl_->materialSet;
  write.dstBinding = 1;
  write.dstArrayElement = index;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &imageInfo;
  vkUpdateDescriptorSets(impl_->device.device, 1, &write, 0, nullptr);

  impl_->textures.push_back(image);
  impl_->textureWidths.resize(impl_->textures.size());
  impl_->textureWidths.back() = texture.width;
  return {index};
}

MaterialId Renderer::createMaterial(const MaterialData &material) {
  if (impl_->materialCount == kMaxMaterials) {
    throw std::runtime_error("material table is full");
  }
  const uint32_t index = impl_->materialCount++;
  impl_->materials.push_back(material);
  const GpuMaterial gpu = toGpu(material);
  impl_->submitNow([&](VkCommandBuffer cmd) {
    vkCmdUpdateBuffer(cmd, impl_->materialBuffer.buffer,
                      index * sizeof(GpuMaterial), sizeof(gpu), &gpu);
    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
  });
  return {index};
}

MeshId Renderer::uploadMesh(const MeshData &data, MaterialId material) { return uploadMeshes(std::span(&data, 1), std::span(&material, 1)).front(); }

std::vector<MeshId> Renderer::uploadMeshes(std::span<const MeshData> list, std::span<const MaterialId> materials) {
  MERIDIAN_ASSERT(list.size() == materials.size(), "every mesh has a material");
  // As many together as this holds, or one: each such load is waited for.
  constexpr VkDeviceSize kTogether = VkDeviceSize{128} << 20;
  std::vector<MeshId> made;
  for (size_t first = 0; first < list.size();) {
    size_t last = first;
    for (VkDeviceSize bytes = 0; last < list.size(); ++last) {
      bytes += list[last].vertices.size() * sizeof(PackedVertex) + list[last].indices.size() * sizeof(uint32_t);
      if (last > first && bytes > kTogether) {
        break;
      }
    }
    impl_->uploadTogether(list.subspan(first, last - first), materials.subspan(first, last - first), made);
    first = last;
  }
  return made;
}

void Renderer::Impl::uploadTogether(std::span<const MeshData> list, std::span<const MaterialId> of, std::vector<MeshId> &made) {
  uint64_t vertexSum = 0, indexSum = 0;
  for (const MeshData &data : list) {
    vertexSum += data.vertices.size();
    indexSum += data.indices.size();
  }
  if (vertexCount + vertexSum > INT32_MAX || indexCount + indexSum > UINT32_MAX) {
    throw std::runtime_error("geometry pool offsets exceed 32 bits");
  }
  if (meshes.size() + list.size() > kMaxMeshes) {
    throw std::runtime_error("mesh table is full (kMaxMeshes)");
  }
  if (std::max((vertexCount + vertexSum) * sizeof(PackedVertex), (indexCount + indexSum) * sizeof(uint32_t)) > maxBufferSize) {
    throw std::runtime_error("a geometry pool would exceed the device's maxBufferSize");
  }
  const VkDeviceSize vertexBytes = vertexSum * sizeof(PackedVertex), indexBytes = indexSum * sizeof(uint32_t), infoBytes = list.size() * sizeof(MeshInfo);
  const VkDeviceSize vertexPoolOffset = VkDeviceSize{vertexCount} * sizeof(PackedVertex), indexPoolOffset = VkDeviceSize{indexCount} * sizeof(uint32_t);
  // GPU-only memory is fastest to read but the CPU can't write it, so the
  // data goes through a temporary CPU-visible staging buffer.
  Buffer staging = createBuffer(vertexBytes + indexBytes + infoBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  auto *stagingBytes = static_cast<char *>(staging.mapped);
  auto *packed = reinterpret_cast<PackedVertex *>(stagingBytes);
  char *indexTo = stagingBytes + vertexBytes, *infoTo = indexTo + indexBytes;
  std::vector<GpuMesh> added;
  uint32_t nextVertex = vertexCount, nextIndex = indexCount;
  for (size_t m = 0; m < list.size(); ++m) {
    const MeshData &data = list[m];
    const MaterialData &materialData = materials[of[m].index];
    GpuMesh &mesh = added.emplace_back();
    mesh.firstIndex = nextIndex;
    mesh.indexCount = static_cast<uint32_t>(data.indices.size());
    mesh.vertexCount = static_cast<uint32_t>(data.vertices.size());
    mesh.vertexOffset = static_cast<int32_t>(nextVertex);
    mesh.materialIndex = of[m].index;
    mesh.alphaMode = materialData.alphaMode;
    mesh.doubleSided = materialData.doubleSided;
    nextVertex += mesh.vertexCount;
    nextIndex += mesh.indexCount;

    // Bounding sphere around the bounding box: cheap and good enough for
    // culling. The box also quantizes the vertices.
    const VertexQuantization quantization = vertexQuantization(data.vertices);
    MeshInfo info;
    { // what a leaf's texture level is found from (alphaTestCandidate)
      double surface = 0.0, picture = 0.0;
      for (size_t i = 0; i + 2 < data.indices.size(); i += 3) {
        const Vertex &a = data.vertices[data.indices[i]], &b = data.vertices[data.indices[i + 1]], &c = data.vertices[data.indices[i + 2]];
        surface += length(cross(b.position - a.position, c.position - a.position));
        picture += std::abs((b.uvX - a.uvX) * (c.uvY - a.uvY) - (b.uvY - a.uvY) * (c.uvX - a.uvX));
      }
      info.uvPerMetre = static_cast<float>(std::sqrt(picture / std::max(surface, 1e-12)));
      mesh.uvTriangle = static_cast<float>(std::sqrt(picture / std::max<double>(static_cast<double>(data.indices.size()) / 3.0, 1.0)));
    }
    info.boundsCenter = quantization.center;
    info.halfExtent = quantization.halfExtent;
    for (int k = 0; k < 2; ++k) {
      info.uvOffset[k] = quantization.uvOffset[k];
      info.uvScale[k] = quantization.uvScale[k];
      mesh.uvOffset[k] = info.uvOffset[k];
      mesh.uvScale[k] = info.uvScale[k];
    }
    for (const Vertex &v : data.vertices) {
      info.boundsRadius = std::max(info.boundsRadius, length(v.position - info.boundsCenter));
      *packed++ = packVertex(v, quantization);
    }
    mesh.boundsCenter = info.boundsCenter;
    mesh.boundsRadius = info.boundsRadius;
    mesh.halfExtent = info.halfExtent;
    info.firstIndex = mesh.firstIndex;
    info.indexCount = mesh.indexCount;
    info.vertexOffset = mesh.vertexOffset;
    info.materialIndex = mesh.materialIndex;
    std::memcpy(indexTo, data.indices.data(), data.indices.size() * sizeof(uint32_t));
    indexTo += data.indices.size() * sizeof(uint32_t);
    std::memcpy(infoTo, &info, sizeof(info));
    infoTo += sizeof(info);
  }
  check(vmaFlushAllocation(allocator, staging.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");

  // Grown pools are allocated before recording and swapped in only after
  // the submit, so a failure leaves every pool as it was.
  struct PoolUpload {
    Buffer &pool;
    VkDeviceSize offset;
    VkDeviceSize stagingOffset;
    VkDeviceSize bytes;
    VkBufferUsageFlags usage;
    Buffer grown{};
  };
  PoolUpload uploads[] = {
      {vertexPool, vertexPoolOffset, 0, vertexBytes, kVertexPoolUsage},
      {indexPool, indexPoolOffset, vertexBytes, indexBytes, kIndexPoolUsage},
  };
  bool grows = false;
  for (PoolUpload &upload : uploads) {
    const MemoryOwner owner("models' triangles");
    upload.grown = grownPool(upload.pool, upload.offset + upload.bytes, upload.usage);
    grows |= upload.grown.buffer != VK_NULL_HANDLE;
  }
  if (grows) {
    const MemoryUse use = memoryUse();
    loadPeak.deviceLocal = std::max(loadPeak.deviceLocal, use.deviceLocal);
    loadPeak.all = std::max(loadPeak.all, use.all);
  }

  submitNow([&](VkCommandBuffer cmd) {
    if (grows) { // Earlier uploads wrote the old pools by copies too.
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    }
    for (const PoolUpload &upload : uploads) {
      if (upload.grown.buffer != VK_NULL_HANDLE && upload.offset > 0) {
        const VkBufferCopy copy{0, 0, upload.offset};
        vkCmdCopyBuffer(cmd, upload.pool.buffer, upload.grown.buffer, 1, &copy);
      }
      if (upload.bytes > 0) {
        const VkBufferCopy copy{upload.stagingOffset, upload.offset, upload.bytes};
        vkCmdCopyBuffer(cmd, staging.buffer, upload.grown.buffer != VK_NULL_HANDLE ? upload.grown.buffer : upload.pool.buffer, 1, &copy);
      }
    }
    if (infoBytes > 0) {
      const VkBufferCopy copy{vertexBytes + indexBytes, meshes.size() * sizeof(MeshInfo), infoBytes};
      vkCmdCopyBuffer(cmd, staging.buffer, meshTable.buffer, 1, &copy);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDEX_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT);
  });

  destroyBuffer(staging);
  if (grows) {
    // Frames still in flight may read the old pools.
    check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
    for (PoolUpload &upload : uploads) {
      if (upload.grown.buffer != VK_NULL_HANDLE) {
        destroyBuffer(upload.pool);
        upload.pool = upload.grown;
      }
    }
  }
  vertexCount = nextVertex;
  indexCount = nextIndex;
  for (const GpuMesh &mesh : added) {
    made.push_back({static_cast<uint32_t>(meshes.size())});
    meshes.push_back(mesh);
  }
}

InstanceId Renderer::addInstance(MeshId mesh, const Mat4 &transform) {
  if (impl_->instances.size() == kMaxInstances - 1) {
    throw std::runtime_error("instance table is full");
  }
  GpuMesh &gpuMesh = impl_->meshes.at(mesh.index);
  if (gpuMesh.blas.handle == VK_NULL_HANDLE) {
    gpuMesh.blas = impl_->buildBlas(std::span(&mesh.index, 1));
  }
  InstanceData instance;
  instance.transform = transform;
  instance.meshIndex = mesh.index;
  impl_->instances.push_back(instance);
  impl_->instancesDirty = true;
  return {static_cast<uint32_t>(impl_->instances.size() - 1)};
}

// The diffuse albedo is made with the targets, so asking for it after they exist recreates them.
void Renderer::enableAlbedoCapture() {
  impl_->albedoCapture = true;
  if (impl_->diffuseAlbedo.image == VK_NULL_HANDLE) {
    check(vkDeviceWaitIdle(impl_->device.device), "vkDeviceWaitIdle");
    impl_->destroySwapchain();
    impl_->createSwapchain();
  }
}

} // namespace meridian
