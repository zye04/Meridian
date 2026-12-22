// Clouds grown ahead of time (cloud_volume.h) on the GPU: their bricks in one
// 3D texture, the index in a buffer, and the light inside them in a grid that
// cloud_light.comp keeps refining (cloud_volume.glsl reads them all).
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace meridian {
namespace {

// Most bricks along a side of the atlas: 3D textures reach 2048 texels.
constexpr uint32_t kMaxAtlasBricks = 2048 / kCloudBrickSamples;
// A fresh light grid gets this many whole passes a frame until it has
// kFirstLight of them; the most the running mean remembers, and how many
// passes count once the sun has moved.
constexpr uint32_t kFirstLightPasses = 4;
constexpr uint32_t kFirstLight = 128;
constexpr uint32_t kLightMemory = 512;
constexpr uint32_t kMovedLightMemory = 128;
// Frames a pass over the whole grid is spread over, after the first ones.
constexpr uint32_t kLightFrames = 8;
constexpr uint32_t kLightGroup = 4;

// World height (m); a sample here and there is plenty.
float meanHeight(const Heightfield &field) {
  if (field.width == 0 || field.height == 0) {
    return 0.0f;
  }
  constexpr int kAcross = 64;
  double sum = 0.0;
  for (int j = 0; j < kAcross; ++j) {
    for (int i = 0; i < kAcross; ++i) {
      const float x = (static_cast<float>(i) + 0.5f) / kAcross - 0.5f;
      const float z = (static_cast<float>(j) + 0.5f) / kAcross - 0.5f;
      sum += double{field.heightAt(x * static_cast<float>(field.width) * field.spacing,
                                   z * static_cast<float>(field.height) * field.spacing)};
    }
  }
  return static_cast<float>(sum / (kAcross * kAcross));
}

} // namespace

void Renderer::setCloudVolume(const CloudVolume &volume) {
  Impl &r = *impl_;
  const float ground = meanHeight(r.heightfield);
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  const bool first = r.clouds.volumeLevels == 0;
  GpuCloudVolume gpu;
  if (first) {
    if (r.textures.size() + 4 > kMaxTextures) {
      throw std::runtime_error("texture table is full");
    }
    gpu.atlas = static_cast<uint32_t>(r.textures.size());
    r.textures.resize(r.textures.size() + 4);
    r.cloudVolumeFirstTexture = gpu.atlas;
  } else {
    r.destroyCloudVolume();
    gpu.atlas = r.cloudVolumeFirstTexture;
  }
  gpu.sunDepth = gpu.atlas + 1;
  gpu.sunScattered = gpu.atlas + 2;
  gpu.skyScattered = gpu.atlas + 3;

  const auto bricks = static_cast<uint32_t>(volume.samples.size() / kCloudBrickBytes);
  const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(std::cbrt(double(bricks)))),
                                   1u, kMaxAtlasBricks);
  gpu.atlasBricks[0] = gpu.atlasBricks[1] = side;
  gpu.atlasBricks[2] = std::max((bricks + side * side - 1) / (side * side), 1u);
  if (gpu.atlasBricks[2] > kMaxAtlasBricks) {
    throw std::runtime_error("cloud volume: too many bricks for one texture");
  }
  const VkExtent3D atlas{gpu.atlasBricks[0] * kCloudBrickSamples,
                         gpu.atlasBricks[1] * kCloudBrickSamples,
                         gpu.atlasBricks[2] * kCloudBrickSamples};
  r.cloudBricks = r.createImage(VK_FORMAT_R8_UNORM, atlas,
                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_IMAGE_ASPECT_COLOR_BIT);

  // The light grid is as fine as level 1, over the heights that hold cloud.
  gpu.lightLevel = std::min<uint32_t>(1, static_cast<uint32_t>(volume.levels.size()) - 1);
  const CloudVolumeLevel &level = volume.levels[gpu.lightLevel];
  gpu.lightAcross = level.across * kCloudBrickCells;
  gpu.lightCell = level.cell;
  gpu.lightCellUp = level.cellUp;
  gpu.ground = ground;
  gpu.bottom = std::max(volume.bottom() - level.cellUp, 0.0f);
  gpu.top = volume.top() + level.cellUp;
  gpu.lightUp = static_cast<uint32_t>(std::ceil((gpu.top - gpu.bottom) / level.cellUp));
  gpu.peak = volume.peak;
  std::copy(volume.levels.begin(), volume.levels.end(), gpu.levels);
  r.cloudLightExtent = {gpu.lightAcross, gpu.lightAcross, gpu.lightUp};
  for (size_t i = 0; i < r.cloudLight.size(); ++i) {
    r.cloudLight[i] =
        r.createImage(i == 0 ? VK_FORMAT_R16_SFLOAT : VK_FORMAT_R16G16B16A16_SFLOAT,
                      r.cloudLightExtent,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
  }

  std::vector<uint8_t> head(sizeof(gpu) + volume.index.size() * sizeof(uint32_t));
  std::memcpy(head.data(), &gpu, sizeof(gpu));
  std::memcpy(head.data() + sizeof(gpu), volume.index.data(),
              volume.index.size() * sizeof(uint32_t));
  r.cloudVolumeBuffer = r.uploadStorage(head.data(), head.size());

  // The bricks laid out as the texture's rows.
  Buffer staging = r.createBuffer(VkDeviceSize{atlas.width} * atlas.height * atlas.depth,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                  VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
                                      VMA_ALLOCATION_CREATE_MAPPED_BIT);
  auto *texels = static_cast<uint8_t *>(staging.mapped);
  std::memset(texels, 0, size_t{atlas.width} * atlas.height * atlas.depth);
  for (uint32_t b = 0; b < bricks; ++b) {
    const size_t x = size_t{b % side} * kCloudBrickSamples;
    const size_t y = size_t{b / side % side} * kCloudBrickSamples;
    const size_t z = size_t{b / (side * side)} * kCloudBrickSamples;
    const uint8_t *brick = volume.samples.data() + size_t{b} * kCloudBrickBytes;
    for (uint32_t k = 0; k < kCloudBrickSamples; ++k) {
      for (uint32_t j = 0; j < kCloudBrickSamples; ++j) {
        std::memcpy(texels + ((z + k) * atlas.height + y + j) * atlas.width + x,
                    brick + (k * kCloudBrickSamples + j) * size_t{kCloudBrickSamples},
                    kCloudBrickSamples);
      }
    }
  }
  check(vmaFlushAllocation(r.allocator, staging.allocation, 0, VK_WHOLE_SIZE),
        "vmaFlushAllocation");
  r.submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {r.cloudBricks.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = atlas;
    vkCmdCopyBufferToImage(cmd, staging.buffer, r.cloudBricks.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    constexpr VkPipelineStageFlags2 kReaders =
        VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
    transitionImage(cmd, {r.cloudBricks.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
    for (const Image &image : r.cloudLight) {
      transitionImage(cmd, {image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
      const VkClearColorValue zero{};
      const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  });
  r.destroyBuffer(staging);
  r.writeTexture(gpu.atlas, r.cloudBricks.view, r.linearSampler);
  constexpr uint32_t kRead[] = {0, 3, 4}; // the sun depth and the filtered light
  for (uint32_t i = 0; i < 3; ++i) {
    r.writeTexture(gpu.sunDepth + i, r.cloudLight[kRead[i]].view, r.textureSampler,
                   VK_IMAGE_LAYOUT_GENERAL);
  }

  VkDevice dev = r.device.device;
  constexpr uint32_t kBindings = 5;
  if (r.cloudLightPipeline == VK_NULL_HANDLE) {
    VkDescriptorSetLayoutBinding bindings[kBindings]{};
    for (uint32_t b = 0; b < kBindings; ++b) {
      bindings[b] = {b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    }
    VkDescriptorSetLayoutCreateInfo setInfo{};
    setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setInfo.bindingCount = kBindings;
    setInfo.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &r.cloudLightSetLayout),
          "vkCreateDescriptorSetLayout");
    const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kBindings};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &r.cloudLightPool),
          "vkCreateDescriptorPool");
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = r.cloudLightPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &r.cloudLightSetLayout;
    check(vkAllocateDescriptorSets(dev, &allocInfo, &r.cloudLightSet), "vkAllocateDescriptorSets");
    const VkDescriptorSetLayout sets[] = {r.cloudLightSetLayout, r.materialSetLayout};
    const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(CloudLightConstants)};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 2;
    layoutInfo.pSetLayouts = sets;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &range;
    check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &r.cloudLightLayout),
          "vkCreatePipelineLayout");
    r.cloudLightPipeline = createComputePipeline(dev, "cloud_light.comp", r.cloudLightLayout);
    r.cloudLightFilterPipeline =
        createComputePipeline(dev, "cloud_light_filter.comp", r.cloudLightLayout);
  }
  VkDescriptorImageInfo images[kBindings]{};
  VkWriteDescriptorSet writes[kBindings]{};
  for (uint32_t b = 0; b < kBindings; ++b) {
    images[b] = {VK_NULL_HANDLE, r.cloudLight[b].view, VK_IMAGE_LAYOUT_GENERAL};
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = r.cloudLightSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[b].pImageInfo = &images[b];
  }
  vkUpdateDescriptorSets(dev, kBindings, writes, 0, nullptr);

  GpuClouds &clouds = r.clouds;
  clouds.volume = r.cloudVolumeBuffer.address;
  clouds.volumeLevels = static_cast<uint32_t>(volume.levels.size());
  clouds.stratusBottom = clouds.cumulusBottom = ground + gpu.bottom;
  clouds.stratusTop = clouds.cumulusTop = ground + gpu.top;
  r.cloudVolumeSize = volume.size();
  r.cloudVolumeShade = volume.shade;
  r.cloudLightCount = 0;
  std::printf("Clouds: %.1f km block, %.0f-%.0f m, %u bricks (%.1f MB), light grid %u x %u x %u\n",
              volume.size() / 1000.0f, clouds.stratusBottom, clouds.cumulusTop, bricks,
              double(volume.samples.size()) / 1e6, gpu.lightAcross, gpu.lightAcross, gpu.lightUp);
}

void Renderer::Impl::destroyCloudVolume() {
  if (clouds.volumeLevels == 0) {
    return;
  }
  destroyImage(cloudBricks);
  for (Image &image : cloudLight) {
    destroyImage(image);
  }
  destroyBuffer(cloudVolumeBuffer);
  destroyPipeline(device.device, cloudLightPipeline);
  destroyPipeline(device.device, cloudLightFilterPipeline);
  vkDestroyPipelineLayout(device.device, cloudLightLayout, nullptr);
  vkDestroyDescriptorPool(device.device, cloudLightPool, nullptr);
  vkDestroyDescriptorSetLayout(device.device, cloudLightSetLayout, nullptr);
  cloudLightPipeline = VK_NULL_HANDLE;
  clouds.volumeLevels = 0;
}

// Before anything that reads the clouds' light; ends with it readable.
void Renderer::Impl::drawCloudLight(VkCommandBuffer cmd, const FrameData &frame,
                                    Vec3 sunDirection) {
  if (clouds.volumeLevels == 0) {
    return;
  }
  // A sun that jumped (cosine of 2 degrees) leaves nothing worth keeping.
  if (dot(sunDirection, cloudLightSun) < 0.9994f) {
    cloudLightCount = 0;
  }
  const bool starting = cloudLightCount < kFirstLight;
  if (dot(sunDirection, cloudLightSun) < 0.9999995f) { // 0.06 degrees
    cloudLightCount = std::min(cloudLightCount, kMovedLightMemory);
    cloudLightSun = sunDirection;
  }
  if (cloudLightCount >= kLightMemory) {
    return; // settled: nothing changes until the sun moves
  }
  const VkDescriptorSet sets[] = {cloudLightSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLightLayout, 0, 2, sets, 0,
                          nullptr);
  const auto groups = [](uint32_t cells) { return (cells + kLightGroup - 1) / kLightGroup; };
  for (uint32_t i = 0; i < (starting ? kFirstLightPasses : 1u); ++i) {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.pass = cloudLightPass++;
    push.share = starting ? 1 : kLightFrames;
    if (starting || cloudLightPass % kLightFrames == 0) {
      ++cloudLightCount;
    }
    // Later passes hold more bounces, so they count for more than an even mean.
    push.weight = 2.0f / static_cast<float>(cloudLightCount + (starting ? 1 : 2));
    vkCmdPushConstants(cmd, cloudLightLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    for (VkPipeline pipeline : {cloudLightPipeline, cloudLightFilterPipeline}) {
      bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
      vkCmdDispatch(cmd, groups(cloudLightExtent.width), groups(cloudLightExtent.height),
                    groups(cloudLightExtent.depth));
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    }
  }
}

} // namespace meridian
