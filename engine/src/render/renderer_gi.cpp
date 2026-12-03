#include "renderer_impl.h"

#include <meridian/gi.h>

namespace meridian {

static_assert(kGiVolumeBytes ==
              VkDeviceSize{kGiLevels} * kGiColumns * kGiColumns * kGiSlices * 3 * 8);

// The diffuse albedo the ground cache reads is created with the targets, so
// turning GI on after they exist recreates them (as setAntiAliasing does).
void Renderer::setGiMode(GiMode mode) {
  impl_->giReset = impl_->giReset || mode != impl_->giMode;
  impl_->giMode = mode;
  impl_->ensureDiffuseAlbedo();
}

void Renderer::setGiFreshBudget(uint32_t probes) { impl_->giFreshBudget = probes; }

uint32_t Renderer::giOverBudgetFrames() const { return impl_->giSkippedFrames; }

uint32_t Renderer::giHalfRayFrames() const { return impl_->giHalfRayFrames; }

void Renderer::enableAlbedoCapture() {
  impl_->albedoCapture = true;
  impl_->ensureDiffuseAlbedo();
}

void Renderer::Impl::ensureDiffuseAlbedo() {
  if (((giMode != GiMode::Off || albedoCapture) && diffuseAlbedo.image == VK_NULL_HANDLE) ||
      (giMode == GiMode::Hybrid && giScreenNear[0].image == VK_NULL_HANDLE)) {
    check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
    destroySwapchain();
    createSwapchain();
  }
}

// Created on the first frame with GI on: the probe table and the ground
// cache start zeroed (valid = 0, never lit), so everything is traced fresh.
void Renderer::Impl::createGi() {
  VkDevice dev = device.device;
  constexpr VkDeviceSize kProbes =
      VkDeviceSize{kGiLevels} * kGiColumns * kGiColumns * kGiSlices;
  constexpr VkDeviceSize kTexels =
      VkDeviceSize{kGiGroundLevels} * kGiGroundTexels * kGiGroundTexels;
  constexpr VkBufferUsageFlags kUsage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                        VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  giBuffer = createBuffer(sizeof(GpuGiHeader) + kProbes * kGiProbeBytes, kUsage, 0);
  giGroundBuffer = createBuffer(kTexels * (kGiGroundTexelBytes + kGiGroundAccumBytes), kUsage, 0);
  giVolumeBuffer = createBuffer(kGiVolumeBytes, kUsage, 0);
  submitNow([&](VkCommandBuffer cmd) {
    vkCmdFillBuffer(cmd, giBuffer.buffer, 0, VK_WHOLE_SIZE, 0);
    vkCmdFillBuffer(cmd, giGroundBuffer.buffer, 0, VK_WHOLE_SIZE, 0);
    vkCmdFillBuffer(cmd, giVolumeBuffer.buffer, 0, VK_WHOLE_SIZE, 0);
  });
  giProbesPipeline = createComputePipeline(dev, "gi_probes.comp", sceneLayout);
  giProbesHalfPipeline = createComputePipeline(dev, "gi_probes_half.comp", sceneLayout);
  giGroundPipeline = createComputePipeline(dev, "gi_ground.comp", sceneLayout);

  VkDescriptorSetLayoutBinding bindings[2]{};
  for (uint32_t b = 0; b < 2; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
  setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  setLayoutInfo.bindingCount = 2;
  setLayoutInfo.pBindings = bindings;
  check(vkCreateDescriptorSetLayout(dev, &setLayoutInfo, nullptr, &giAlbedoSetLayout),
        "vkCreateDescriptorSetLayout");
  const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = 1;
  poolInfo.poolSizeCount = 1;
  poolInfo.pPoolSizes = &poolSize;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &giAlbedoPool), "vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = giAlbedoPool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &giAlbedoSetLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &giAlbedoSet), "vkAllocateDescriptorSets");
  writeGiAlbedoSet();

  const VkDescriptorSetLayout setLayouts[] = {atmosphereSetLayout, materialSetLayout,
                                              giAlbedoSetLayout};
  const VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = 3;
  layoutInfo.pSetLayouts = setLayouts;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &pushRange;
  check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &giAlbedoLayout), "vkCreatePipelineLayout");
  giAlbedoScatterPipeline = createComputePipeline(dev, "gi_albedo_scatter.comp", giAlbedoLayout);
  giAlbedoResolvePipeline = createComputePipeline(dev, "gi_albedo_resolve.comp", giAlbedoLayout);
  giReset = true;
}

// The scene depth and diffuse albedo change with the swapchain; the device
// is idle whenever it is recreated.
void Renderer::Impl::writeGiAlbedoSet() {
  const VkDescriptorImageInfo infos[2] = {
      {nearestSampler, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {nearestSampler, diffuseAlbedo.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2]{};
  for (uint32_t b = 0; b < 2; ++b) {
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = giAlbedoSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[b].pImageInfo = &infos[b];
  }
  vkUpdateDescriptorSets(device.device, 2, writes, 0, nullptr);
}

void Renderer::Impl::destroyGi() {
  VkDevice dev = device.device;
  if (giScreenLayout != VK_NULL_HANDLE) {
    vkDestroyPipeline(dev, giScreenTracePipeline, nullptr);
    vkDestroyPipeline(dev, giScreenFilterPipeline, nullptr);
    vkDestroyPipelineLayout(dev, giScreenLayout, nullptr);
    vkDestroyDescriptorPool(dev, giScreenPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, giScreenSetLayout, nullptr);
    giScreenLayout = VK_NULL_HANDLE;
  }
  for (VkPipeline *pipeline : {&giProbesPipeline, &giProbesHalfPipeline, &giGroundPipeline,
                               &giAlbedoScatterPipeline, &giAlbedoResolvePipeline}) {
    if (*pipeline != VK_NULL_HANDLE) {
      vkDestroyPipeline(dev, *pipeline, nullptr);
      *pipeline = VK_NULL_HANDLE;
    }
  }
  if (giAlbedoLayout != VK_NULL_HANDLE) {
    vkDestroyPipelineLayout(dev, giAlbedoLayout, nullptr);
    vkDestroyDescriptorPool(dev, giAlbedoPool, nullptr);
    vkDestroyDescriptorSetLayout(dev, giAlbedoSetLayout, nullptr);
    giAlbedoLayout = VK_NULL_HANDLE;
  }
  destroyBuffer(giVolumeBuffer);
  destroyBuffer(giGroundBuffer);
  destroyBuffer(giBuffer);
}

// The clipmap windows around the camera, then the probe trace. Expects the
// scene sets and push constants bound (as for sky_irradiance.comp).
void Renderer::Impl::drawGiProbes(VkCommandBuffer cmd, Vec3 cameraPosition,
                                  uint32_t frameIndex) {
  GpuGiHeader header{};
  uint32_t fresh = 0;
  for (uint32_t k = 0; k < kGiLevels; ++k) {
    const float spacing = giSpacing(k);
    const auto origin = giClipmapOrigin(spacing, kGiColumns, cameraPosition.x, cameraPosition.z);
    header.levels[k] = {origin[0], origin[1], spacing, giSliceBase(k)};
    fresh += giScrolledColumns(giOrigins[k], origin, kGiColumns) * kGiSlices;
    giOrigins[k] = origin;
  }
  // Lumen's rule for new probes without its histogram: past the budget the
  // frame's periodic share waits for the next frame within it (the phase
  // stands still); past twice the budget the fresh probes take half the
  // rays (the GI_HALF_RAYS pipeline: downsampled, never left empty). A reset
  // traces everything in full, and so does the frame after
  // kGiMaxOverBudgetRun over it in a row. Without a budget the phase is the
  // frame index.
  header.overBudget = giOverBudget(fresh, giFreshBudget, giReset, giOverBudgetRun);
  giOverBudgetRun = header.overBudget != 0 ? giOverBudgetRun + 1 : 0;
  giSkippedFrames += header.overBudget != 0 ? 1 : 0;
  giHalfRayFrames += header.overBudget == 2 ? 1 : 0;
  header.periodicPhase = frameIndex - giSkippedFrames;
  for (uint32_t k = 0; k < kGiGroundLevels; ++k) {
    const float texel = kGiGroundTexel0 * static_cast<float>(1u << k);
    const auto origin =
        giClipmapOrigin(texel, kGiGroundTexels, cameraPosition.x, cameraPosition.z);
    header.ground[k] = {origin[0], origin[1], texel, 0.0f};
  }
  header.frame = frameIndex;
  header.reset = giReset ? 1 : 0;
  header.groundBuffer = giGroundBuffer.address;
  header.volumeBuffer = giVolumeBuffer.address;
  giReset = false;
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, giBuffer.buffer, 0, sizeof(header), &header);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                    header.overBudget == 2 ? giProbesHalfPipeline : giProbesPipeline);
  constexpr uint32_t kRowGroups = kGiColumns * kGiColumns * kGiSlices / 8;
  vkCmdDispatch(cmd, kRowGroups, 8 * kGiLevels, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

// The ground relight, after drawGiProbes (same bindings): it reads this
// frame's probes, which every window probe has (the probe trace reads
// last frame's ground).
void Renderer::Impl::drawGiGround(VkCommandBuffer cmd) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giGroundPipeline);
  constexpr uint32_t kGroups = kGiGroundTexels / 8;
  vkCmdDispatch(cmd, kGroups, kGroups, kGiGroundLevels);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

// After the scene passes: scatter this frame's near-ground albedo into the
// ground cache's accumulator, then fold it into the texels. Needs depth and
// the diffuse albedo in SHADER_READ_ONLY.
void Renderer::Impl::drawGiAlbedo(VkCommandBuffer cmd, VkDeviceAddress sceneBuffer) {
  PushConstants push;
  push.sceneBuffer = sceneBuffer;
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet, giAlbedoSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giAlbedoLayout, 0, 3, sets, 0,
                          nullptr);
  vkCmdPushConstants(cmd, giAlbedoLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giAlbedoScatterPipeline);
  vkCmdDispatch(cmd, (renderExtent.width + 31) / 32, (renderExtent.height + 31) / 32, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giAlbedoResolvePipeline);
  constexpr uint32_t kGroups = kGiGroundTexels / 8;
  vkCmdDispatch(cmd, kGroups, kGroups, kGiGroundLevels);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
}

// The near field's targets, with the swapchain (GiMode::Hybrid): the pipelines
// and the two texture table slots are made once. The targets start zeroed,
// which the shading reads as "no near field" (view depth 0 matches nothing).
void Renderer::Impl::createGiScreenTargets() {
  VkDevice dev = device.device;
  constexpr uint32_t kBindings = 7;
  if (giScreenLayout == VK_NULL_HANDLE) {
    VkDescriptorSetLayoutBinding bindings[kBindings]{};
    for (uint32_t b = 0; b < kBindings; ++b) {
      bindings[b].binding = b;
      bindings[b].descriptorType = b < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                         : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      bindings[b].descriptorCount = 1;
      bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
    setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    setLayoutInfo.bindingCount = kBindings;
    setLayoutInfo.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(dev, &setLayoutInfo, nullptr, &giScreenSetLayout),
          "vkCreateDescriptorSetLayout");
    const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3},
                                              {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 4}};
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.maxSets = 1;
    poolInfo.poolSizeCount = 2;
    poolInfo.pPoolSizes = poolSizes;
    check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &giScreenPool),
          "vkCreateDescriptorPool");
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = giScreenPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &giScreenSetLayout;
    check(vkAllocateDescriptorSets(dev, &allocInfo, &giScreenSet), "vkAllocateDescriptorSets");
    const VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                        sizeof(GiScreenConstants)};
    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &giScreenSetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pushRange;
    check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &giScreenLayout),
          "vkCreatePipelineLayout");
    giScreenTracePipeline = createComputePipeline(dev, "gi_screen.comp", giScreenLayout);
    giScreenFilterPipeline = createComputePipeline(dev, "gi_screen_filter.comp", giScreenLayout);
    if (textures.size() + 2 > kMaxTextures) {
      throw std::runtime_error("texture table is full");
    }
    giScreenTexture = static_cast<uint32_t>(textures.size());
    textures.resize(textures.size() + 2);
  }
  const VkExtent3D half{(renderExtent.width + 1) / 2, (renderExtent.height + 1) / 2, 1};
  constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                       VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  for (uint32_t i = 0; i < 2; ++i) {
    giScreenRaw[i] = createImage(kHdrFormat, half, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
    giScreenNear[i] = createImage(kHdrFormat, half, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
  }
  submitNow([&](VkCommandBuffer cmd) {
    for (const Image *image : {&giScreenRaw[0], &giScreenRaw[1], &giScreenNear[0], &giScreenNear[1]}) {
      transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
      const VkClearColorValue zero{};
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(cmd, image->image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  });
  const VkDescriptorImageInfo infos[kBindings] = {
      {nearestSampler, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {nearestSampler, normalRoughness.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {nearestSampler, hdr.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {VK_NULL_HANDLE, giScreenRaw[0].view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, giScreenRaw[1].view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, giScreenNear[0].view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, giScreenNear[1].view, VK_IMAGE_LAYOUT_GENERAL}};
  VkWriteDescriptorSet writes[kBindings]{};
  for (uint32_t b = 0; b < kBindings; ++b) {
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = giScreenSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = b < 3 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                     : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[b].pImageInfo = &infos[b];
  }
  vkUpdateDescriptorSets(dev, kBindings, writes, 0, nullptr);
  writeTexture(giScreenTexture, giScreenNear[0].view, nearestSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(giScreenTexture + 1, giScreenNear[1].view, nearestSampler, VK_IMAGE_LAYOUT_GENERAL);
}

void Renderer::Impl::destroyGiScreenTargets() {
  for (uint32_t i = 0; i < 2; ++i) {
    destroyImage(giScreenRaw[i]);
    destroyImage(giScreenNear[i]);
  }
}

// After contact shadows (depth, normal and HDR in SHADER_READ_ONLY): trace
// the near field at half size, then filter it into the targets the next
// frame's shading reads.
void Renderer::Impl::drawGiScreen(VkCommandBuffer cmd, VkDeviceAddress sceneBuffer) {
  GiScreenConstants push;
  push.sceneBuffer = sceneBuffer;
  push.size[0] = static_cast<int32_t>(renderExtent.width);
  push.size[1] = static_cast<int32_t>(renderExtent.height);
  push.halfSize[0] = static_cast<int32_t>((renderExtent.width + 1) / 2);
  push.halfSize[1] = static_cast<int32_t>((renderExtent.height + 1) / 2);
  const bool reach = effects.nearReach > 0.0f;
  push.radius = reach ? effects.nearReach : 1.5f;
  push.maxRadiusPixels = static_cast<float>(renderExtent.height) / (reach ? 3.0f : 8.0f);
  push.falloff = reach ? 0.5f : 0.0f;
  // Cubic over 12 steps keeps the first samples as close as today's
  // quadratic 8 over the shorter radius: the contact scale is not traded
  // for the reach.
  push.spacing = reach ? 3.0f : 2.0f;
  push.steps = reach ? 12 : 8;
  // This frame's shading read the filtered pair (and the last filter the raw).
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giScreenLayout, 0, 1,
                          &giScreenSet, 0, nullptr);
  vkCmdPushConstants(cmd, giScreenLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  const uint32_t groupsX = (static_cast<uint32_t>(push.halfSize[0]) + 7) / 8;
  const uint32_t groupsY = (static_cast<uint32_t>(push.halfSize[1]) + 7) / 8;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giScreenTracePipeline);
  vkCmdDispatch(cmd, groupsX, groupsY, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, giScreenFilterPipeline);
  vkCmdDispatch(cmd, groupsX, groupsY, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

} // namespace meridian
