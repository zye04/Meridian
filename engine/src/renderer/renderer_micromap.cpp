// Opacity micromaps (VK_EXT_opacity_micromap): what parts of a leaf's triangles are leaf, for
// the GPU's own ray tracing, so that only the parts in between need the shader's alpha test.
// The picture stays the same. GPUs without the extension go on testing every hit.
#include "pipeline_registry.h"
#include "renderer_impl.h"
#include "vulkan_util.h"

#include <cmath>

namespace meridian {
namespace {

struct MicromapPush { // must match micromap.comp
  VkDeviceAddress indices = 0, vertices = 0, states = 0, triangles = 0;
  float uvOffset[2] = {}, uvScale[2] = {};
  uint32_t firstIndex = 0;
  int32_t vertexOffset = 0;
  uint32_t count = 0, level = 0, map = 0;
  float cutoff = 0, factor = 1;
};

} // namespace

void Renderer::Impl::makeMicromaps(std::span<const uint32_t> meshIndices) {
  const MemoryOwner owner("ray structures of models");
  struct One {
    GpuMesh *mesh;
    VkMicromapBuildInfoEXT build{};
    MicromapPush push;
    VkDeviceSize states = 0, triangles = 0, scratch = 0; // where its own begin
  };
  std::vector<One> list;
  VkDeviceSize stateBytes = 0, triangleBytes = 0, scratchBytes = 0;
  const auto take = [](VkDeviceSize &all, VkDeviceSize bytes) {
    const VkDeviceSize at = all;
    all += (bytes + 255) & ~VkDeviceSize{255};
    return at;
  };
  constexpr VkBufferUsageFlags kInput = VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  const auto make = [&] { // what has gathered in `list`
    if (list.empty()) {
      return;
    }
    Buffer states = createBuffer(stateBytes, kInput, 0, 256), triangles = createBuffer(triangleBytes, kInput, 0, 256);
    Buffer scratch = createBuffer(scratchBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, 256);
    std::vector<VkMicromapBuildInfoEXT> builds;
    for (One &one : list) {
      one.push.indices = indexPool.address;
      one.push.vertices = vertexPool.address;
      one.push.states = one.build.data.deviceAddress = states.address + one.states;
      one.push.triangles = one.build.triangleArray.deviceAddress = triangles.address + one.triangles;
      one.build.scratchData.deviceAddress = scratch.address + one.scratch;
      builds.push_back(one.build);
    }
    submitNow([&](VkCommandBuffer cmd) {
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_READ_BIT);
      bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, micromapPipeline);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, micromapLayout, 0, 1, &materialSet, 0, nullptr);
      for (const One &one : list) {
        vkCmdPushConstants(cmd, micromapLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(one.push), &one.push);
        vkCmdDispatch(cmd, (one.push.count + 31) / 32, 1, 1);
      }
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_SHADER_READ_BIT);
      dispatch.cmdBuildMicromapsEXT(cmd, static_cast<uint32_t>(builds.size()), builds.data());
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT, VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_MICROMAP_READ_BIT_EXT);
    });
    destroyBuffer(scratch);
    destroyBuffer(states);
    destroyBuffer(triangles);
    list.clear();
    stateBytes = triangleBytes = scratchBytes = 0;
  };
  for (const uint32_t meshIndex : meshIndices) {
    GpuMesh &mesh = meshes.at(meshIndex);
    const MaterialData &material = materials.at(mesh.materialIndex);
    if (!micromaps || mesh.alphaMode != AlphaMode::Mask || !material.baseColorTexture || mesh.micromap != VK_NULL_HANDLE || mesh.indexCount < 3) {
      continue;
    }
    if (micromapPipeline == VK_NULL_HANDLE) {
      const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(MicromapPush)};
      VkPipelineLayoutCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
      info.setLayoutCount = 1;
      info.pSetLayouts = &materialSetLayout;
      info.pushConstantRangeCount = 1;
      info.pPushConstantRanges = &range;
      check(vkCreatePipelineLayout(device.device, &info, nullptr, &micromapLayout), "vkCreatePipelineLayout");
      micromapPipeline = createComputePipeline(device.device, "micromap.comp", micromapLayout);
    }
    const uint32_t count = mesh.indexCount / 3;
    // Parts some two texels wide.
    const float texels = mesh.uvTriangle * static_cast<float>(textureWidths.at(material.baseColorTexture->index));
    const auto level = static_cast<uint32_t>(std::clamp(std::lround(std::log2(std::max(texels / 2.0f, 1.0f))), 2l, 5l));
    One one{.mesh = &mesh};
    mesh.micromapUsage = {count, level, VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT};
    one.build.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT;
    one.build.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    one.build.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
    one.build.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
    one.build.usageCountsCount = 1;
    one.build.pUsageCounts = &mesh.micromapUsage;
    one.build.triangleArrayStride = sizeof(VkMicromapTriangleEXT);
    VkMicromapBuildSizesInfoEXT sizes{};
    sizes.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT;
    dispatch.getMicromapBuildSizesEXT(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &one.build, &sizes);
    mesh.micromapBuffer = createBuffer(sizes.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, 256);
    VkMicromapCreateInfoEXT create{};
    create.sType = VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT;
    create.buffer = mesh.micromapBuffer.buffer;
    create.size = sizes.micromapSize;
    create.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
    check(dispatch.createMicromapEXT(&create, nullptr, &mesh.micromap), "vkCreateMicromapEXT");
    one.build.dstMicromap = mesh.micromap;
    for (int k = 0; k < 2; ++k) {
      one.push.uvOffset[k] = mesh.uvOffset[k];
      one.push.uvScale[k] = mesh.uvScale[k];
    }
    one.push.firstIndex = mesh.firstIndex;
    one.push.vertexOffset = mesh.vertexOffset;
    one.push.count = count;
    one.push.level = level;
    one.push.map = material.baseColorTexture->index;
    one.push.cutoff = material.alphaCutoff;
    one.push.factor = material.baseColorFactor[3];
    one.states = take(stateBytes, VkDeviceSize{count} << (2 * level - 2));
    one.triangles = take(triangleBytes, VkDeviceSize{count} * sizeof(VkMicromapTriangleEXT));
    one.scratch = take(scratchBytes, std::max<VkDeviceSize>(sizes.buildScratchSize, 256));
    list.push_back(one);
    if (stateBytes + triangleBytes + scratchBytes > VkDeviceSize{128} << 20) {
      make();
    }
  }
  make();
}

bool Renderer::Impl::attachMicromap(uint32_t meshIndex, VkAccelerationStructureTrianglesOpacityMicromapEXT &link) const {
  const GpuMesh &mesh = meshes.at(meshIndex);
  if (mesh.micromap == VK_NULL_HANDLE) {
    return false;
  }
  link = {};
  link.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT;
  link.indexType = VK_INDEX_TYPE_NONE_KHR; // a triangle's own
  link.usageCountsCount = 1;
  link.pUsageCounts = &mesh.micromapUsage;
  link.micromap = mesh.micromap;
  return true;
}

void Renderer::Impl::destroyMicromaps() {
  for (GpuMesh &mesh : meshes) {
    if (mesh.micromap != VK_NULL_HANDLE) {
      dispatch.destroyMicromapEXT(mesh.micromap, nullptr);
      destroyBuffer(mesh.micromapBuffer);
      mesh.micromap = VK_NULL_HANDLE;
    }
  }
  if (micromapPipeline != VK_NULL_HANDLE) {
    destroyPipeline(device.device, micromapPipeline);
    vkDestroyPipelineLayout(device.device, micromapLayout, nullptr);
    micromapPipeline = VK_NULL_HANDLE;
  }
}

} // namespace meridian
