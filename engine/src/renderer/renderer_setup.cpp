#include "renderer_impl.h"
#include "pipeline_registry.h"
#include "taa_upscaler.h"

#include <meridian/core/window.h>

#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <imgui.h>

#include <bit>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace meridian {

void Renderer::Impl::createSwapchain() {
  const MemoryOwner owner("pictures");
  int width = 0;
  int height = 0;
  windowSize->framebufferSize(width, height);

  auto built =
      vkb::SwapchainBuilder{device}
          .set_desired_format({VK_FORMAT_B8G8R8A8_SRGB,
                               VK_COLOR_SPACE_SRGB_NONLINEAR_KHR})
          .set_desired_present_mode(VK_PRESENT_MODE_FIFO_KHR)
          .set_desired_extent(width, height)
          // Transfer source: frames can be copied out for captures.
          .add_image_usage_flags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                 VK_IMAGE_USAGE_TRANSFER_SRC_BIT)
          .build();
  if (!built) {
    throw std::runtime_error(built.error().message());
  }
  swapchain = built.value();
  swapchainImages = swapchain.get_images().value();
  swapchainImageViews = swapchain.get_image_views().value();

  VkSemaphoreCreateInfo semaphoreInfo{};
  semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  renderFinished.resize(swapchainImages.size());
  for (VkSemaphore &semaphore : renderFinished) {
    check(vkCreateSemaphore(device.device, &semaphoreInfo, nullptr, &semaphore),
          "vkCreateSemaphore");
  }

  const Extent display{swapchain.extent.width, swapchain.extent.height};
  // setAntiAliasing picks DLSS only when the provider supports it; if the
  // feature still can't be made at this size, TAA takes over.
  Extent render;
  if (aaSettings.method == AaMethod::Dlss) {
    try {
      render = upscalerProvider->renderExtent(aaSettings, display);
      submitNow([&](VkCommandBuffer cmd) {
        upscaler = upscalerProvider->create(aaSettings, render, display, cmd);
      });
    } catch (const std::runtime_error &error) {
      std::cout << "DLSS unavailable: " << error.what() << "; using TAA\n";
      aaSettings.method = AaMethod::Taa;
      aaSettings.rayReconstruction = false;
    }
  }
  const bool dlss = aaSettings.method == AaMethod::Dlss;
  if (!dlss) {
    render = scaledExtent(display, aaSettings.renderScale);
  }
  renderExtent = {render.width, render.height};
  depth = createRenderImage(kDepthFormat,
                            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, // --capture-surfaces
                            VK_IMAGE_ASPECT_DEPTH_BIT);
  createDepthPyramid();
  // Transfer source: the debug pick reads a texel.
  hdr = createRenderImage(kHdrFormat,
                    VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                        VK_IMAGE_USAGE_SAMPLED_BIT |
                        VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    VK_IMAGE_ASPECT_COLOR_BIT);
  // Transfer source, here and on the sun light: --capture-guides.
  motion = createRenderImage(kMotionFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                           VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT);
  transparencyMask = createRenderImage(kTransparencyMaskFormat,
                                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                           VK_IMAGE_USAGE_SAMPLED_BIT |
                                           VK_IMAGE_USAGE_STORAGE_BIT,
                                       VK_IMAGE_ASPECT_COLOR_BIT);
  sunLight = createRenderImage(kSunLightFormat,
                               VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
  if (visibilityBuffer) {
    visibilityId = createRenderImage(kVisibilityIdFormat,
                                     VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                         VK_IMAGE_USAGE_SAMPLED_BIT,
                                     VK_IMAGE_ASPECT_COLOR_BIT);
    createVisibilityResolve();
  }
  const VkDescriptorImageInfo contactInfos[3] = {
      {nearestSampler, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {nearestSampler, sunLight.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {VK_NULL_HANDLE, hdr.view, VK_IMAGE_LAYOUT_GENERAL}};
  VkWriteDescriptorSet contactWrites[3]{};
  for (uint32_t b = 0; b < 3; ++b) {
    contactWrites[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    contactWrites[b].dstSet = contactSet;
    contactWrites[b].dstBinding = b;
    contactWrites[b].descriptorCount = 1;
    contactWrites[b].descriptorType = b < 2 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                            : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    contactWrites[b].pImageInfo = &contactInfos[b];
  }
  vkUpdateDescriptorSets(device.device, 3, contactWrites, 0, nullptr);
  // DLSS clears the output when its history resets (TRANSFER_DST).
  output = createDisplayImage(kHdrFormat,
                              VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                              VK_IMAGE_ASPECT_COLOR_BIT);
  submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {output.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  });
  createBloomChain();
  if (!dlss) {
    upscaler = std::make_unique<TaaUpscaler>(*this, display);
  }
  constexpr VkImageUsageFlags kGuideUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                            VK_IMAGE_USAGE_SAMPLED_BIT |
                                            VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                            VK_IMAGE_USAGE_STORAGE_BIT; // path_trace.rgen
  // The GI's albedo feedback reads the diffuse albedo too.
  if (upscaler->wantsGuides() || giMode != GiMode::Off || albedoCapture) {
    diffuseAlbedo = createRenderImage(kAlbedoFormat, kGuideUsage,
                                      VK_IMAGE_ASPECT_COLOR_BIT);
  }
  // The GI near field traces against the normal.
  if (upscaler->wantsGuides() || giMode == GiMode::Hybrid) {
    normalRoughness = createRenderImage(kNormalRoughnessFormat, kGuideUsage,
                                        VK_IMAGE_ASPECT_COLOR_BIT);
  }
  if (upscaler->wantsGuides()) {
    specularAlbedo = createRenderImage(kAlbedoFormat, kGuideUsage,
                                       VK_IMAGE_ASPECT_COLOR_BIT);
    // Every specular lobe reflects the sky or the sun (no ray-traced
    // reflections), so the hit distance is the guide's "sky" value everywhere.
    specularHitDistance = createRenderImage(
        kHitDistanceFormat,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_IMAGE_ASPECT_COLOR_BIT);
    submitNow([&](VkCommandBuffer cmd) {
      transitionImage(cmd, {specularHitDistance.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_CLEAR_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT});
      const VkClearColorValue far{{65504.0f, 0.0f, 0.0f, 0.0f}};
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(cmd, specularHitDistance.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &far, 1, &range);
      transitionImage(cmd, {specularHitDistance.image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                            VK_PIPELINE_STAGE_2_CLEAR_BIT,
                            VK_ACCESS_2_TRANSFER_WRITE_BIT,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
    });
  }
  historyValid = false;

  // Safe because the device is idle whenever the swapchain is (re)created.
  const VkDescriptorImageInfo resolved{nearestSampler, output.view,
                                       VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet resolvedWrite{};
  resolvedWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  resolvedWrite.dstSet = postSet;
  resolvedWrite.dstBinding = 0;
  resolvedWrite.descriptorCount = 1;
  resolvedWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  resolvedWrite.pImageInfo = &resolved;
  const VkDescriptorImageInfo moved{nearestSampler, motion.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet postWrites[] = {resolvedWrite, resolvedWrite};
  postWrites[1].dstBinding = 6;
  postWrites[1].pImageInfo = &moved;
  vkUpdateDescriptorSets(device.device, 2, postWrites, 0, nullptr);

  createCloudTargets();
  if (giBuffer.buffer != VK_NULL_HANDLE) {
    writeGiAlbedoSet();
  }
  if (giMode == GiMode::Hybrid) {
    createGiScreenTargets();
  }
  swapchainOutOfDate = false;

  std::cout << "Swapchain: " << swapchainImages.size() << " images, "
            << swapchain.extent.width << "x" << swapchain.extent.height
            << "\n";
  std::cout << "Render " << render.width << "x" << render.height << ", display "
            << display.width << "x" << display.height << ", jitter phases "
            << jitterPhaseCount(render, display, aaSettings.rayReconstruction)
            << ", mip bias " << textureMipBias(render, display) << ", "
            << (dlss ? (aaSettings.rayReconstruction ? "DLSS Ray Reconstruction" : "DLSS")
                     : "TAA")
            << "\n";
  // A reference run restarts on the new output image and size.
  if (referencing) {
    resetReference();
  }
}

void Renderer::Impl::createDepthPyramid() {
  const MemoryOwner owner("raster: culling");
  pyramidValid = false;
  depthPyramidExtent = {std::bit_floor(renderExtent.width),
                        std::bit_floor(renderExtent.height)};
  const auto levels = static_cast<uint32_t>(std::bit_width(
      std::max(depthPyramidExtent.width, depthPyramidExtent.height)));
  if (levels > kMaxPyramidLevels) {
    throw std::runtime_error("screen too large for the depth pyramid");
  }
  depthPyramid = createImage(VK_FORMAT_R32_SFLOAT,
                             {depthPyramidExtent.width, depthPyramidExtent.height, 1},
                             VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                             VK_IMAGE_ASPECT_COLOR_BIT, levels);
  depthPyramidLevels.resize(levels);
  for (uint32_t level = 0; level < levels; ++level) {
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = depthPyramid.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R32_SFLOAT;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
    check(vkCreateImageView(device.device, &viewInfo, nullptr,
                            &depthPyramidLevels[level]),
          "vkCreateImageView");
  }
  submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {depthPyramid.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  });

  for (uint32_t level = 0; level < levels; ++level) {
    const VkDescriptorImageInfo source =
        level == 0 ? VkDescriptorImageInfo{nearestSampler, depth.view,
                                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}
                   : VkDescriptorImageInfo{minSampler, depthPyramidLevels[level - 1],
                                           VK_IMAGE_LAYOUT_GENERAL};
    const VkDescriptorImageInfo destination{VK_NULL_HANDLE, depthPyramidLevels[level],
                                            VK_IMAGE_LAYOUT_GENERAL};
    VkWriteDescriptorSet writes[2]{};
    for (uint32_t b = 0; b < 2; ++b) {
      writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[b].dstSet = pyramidSets[level];
      writes[b].dstBinding = b;
      writes[b].descriptorCount = 1;
      writes[b].descriptorType = b == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                        : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[b].pImageInfo = b == 0 ? &source : &destination;
    }
    vkUpdateDescriptorSets(device.device, 2, writes, 0, nullptr);
  }
  const VkDescriptorImageInfo pyramidInfo{minSampler, depthPyramid.view,
                                          VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet cullWrite{};
  cullWrite.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  cullWrite.dstSet = cullSet;
  cullWrite.descriptorCount = 1;
  cullWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  cullWrite.pImageInfo = &pyramidInfo;
  vkUpdateDescriptorSets(device.device, 1, &cullWrite, 0, nullptr);
}

void Renderer::Impl::createBloomChain() {
  const VkExtent2D display = swapchain.extent;
  VkExtent2D size{std::max(display.width / 2, 1u),
                  std::max(display.height / 2, 1u)};
  // Down to ~1/128 of the display: the widest level spans a good part of
  // the screen, which the sun's glare needs.
  uint32_t levels = 1;
  while (levels < kMaxBloomLevels &&
         std::min(size.width, size.height) >> levels >= 4) {
    ++levels;
  }
  bloomExtent = size;
  bloomImage = createImage(kHdrFormat, {size.width, size.height, 1},
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT, levels);
  bloomLevels.resize(levels);
  for (uint32_t level = 0; level < levels; ++level) {
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = bloomImage.image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = kHdrFormat;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
    check(vkCreateImageView(device.device, &viewInfo, nullptr, &bloomLevels[level]),
          "vkCreateImageView");
  }
  submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {bloomImage.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  });

  const uint32_t setCount = 2 * levels;
  const VkDescriptorPoolSize poolSizes[] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, setCount},
      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, setCount},
  };
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = setCount;
  poolInfo.poolSizeCount = 2;
  poolInfo.pPoolSizes = poolSizes;
  check(vkCreateDescriptorPool(device.device, &poolInfo, nullptr, &bloomPool),
        "vkCreateDescriptorPool");
  std::vector<VkDescriptorSetLayout> layouts(setCount, bloomSetLayout);
  std::vector<VkDescriptorSet> sets(setCount);
  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = bloomPool;
  allocInfo.descriptorSetCount = setCount;
  allocInfo.pSetLayouts = layouts.data();
  check(vkAllocateDescriptorSets(device.device, &allocInfo, sets.data()),
        "vkAllocateDescriptorSets");
  bloomDownSets.assign(sets.begin(), sets.begin() + levels);
  bloomUpSets.assign(sets.begin() + levels, sets.end() - 1);
  bloomCompositeSet = sets.back();

  auto write = [&](VkDescriptorSet set, VkImageView source,
                   VkImageView destination) {
    const VkDescriptorImageInfo images[2] = {
        {linearSampler, source, VK_IMAGE_LAYOUT_GENERAL},
        {VK_NULL_HANDLE, destination, VK_IMAGE_LAYOUT_GENERAL}};
    VkWriteDescriptorSet writes[2]{};
    for (uint32_t b = 0; b < 2; ++b) {
      writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[b].dstSet = set;
      writes[b].dstBinding = b;
      writes[b].descriptorCount = 1;
      writes[b].descriptorType = b == 0 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                        : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[b].pImageInfo = &images[b];
    }
    vkUpdateDescriptorSets(device.device, 2, writes, 0, nullptr);
  };
  for (uint32_t level = 0; level < levels; ++level) {
    write(bloomDownSets[level], level == 0 ? output.view : bloomLevels[level - 1],
          bloomLevels[level]);
  }
  for (uint32_t level = 0; level + 1 < levels; ++level) {
    write(bloomUpSets[level], bloomLevels[level + 1], bloomLevels[level]);
  }
  write(bloomCompositeSet, bloomLevels[0], output.view);
}

void Renderer::Impl::destroySwapchain() {
  destroyGiScreenTargets();
  destroyDebugTargets();
  destroyCloudTargets();
  upscaler.reset();
  vkDestroyDescriptorPool(device.device, bloomPool, nullptr);
  for (VkImageView view : bloomLevels) {
    vkDestroyImageView(device.device, view, nullptr);
  }
  bloomLevels.clear();
  destroyImage(bloomImage);
  destroyImage(specularHitDistance);
  destroyImage(normalRoughness);
  destroyImage(specularAlbedo);
  destroyImage(diffuseAlbedo);
  destroyImage(output);
  destroyImage(sunLight);
  destroyVisibilityResolve();
  destroyImage(visibilityId);
  destroyImage(transparencyMask);
  destroyImage(motion);
  destroyImage(hdr);
  for (VkImageView view : depthPyramidLevels) {
    vkDestroyImageView(device.device, view, nullptr);
  }
  depthPyramidLevels.clear();
  destroyImage(depthPyramid);
  destroyImage(depth);

  for (VkSemaphore semaphore : renderFinished) {
    vkDestroySemaphore(device.device, semaphore, nullptr);
  }
  renderFinished.clear();
  swapchain.destroy_image_views(swapchainImageViews);
  vkb::destroy_swapchain(swapchain);
}

void Renderer::Impl::createFrames() {
  const MemoryOwner owner("frames and tables");
  VkDevice dev = device.device;

  VkCommandPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  poolInfo.queueFamilyIndex = graphicsQueueFamily;

  VkCommandBufferAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocInfo.commandBufferCount = 1;

  VkFenceCreateInfo fenceInfo{};
  fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

  VkSemaphoreCreateInfo semaphoreInfo{};
  semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

  for (FrameData &frame : frames) {
    check(vkCreateCommandPool(dev, &poolInfo, nullptr, &frame.commandPool),
          "vkCreateCommandPool");
    allocInfo.commandPool = frame.commandPool;
    check(vkAllocateCommandBuffers(dev, &allocInfo, &frame.commandBuffer),
          "vkAllocateCommandBuffers");
    check(vkCreateFence(dev, &fenceInfo, nullptr, &frame.renderFence),
          "vkCreateFence");
    check(vkCreateSemaphore(dev, &semaphoreInfo, nullptr,
                            &frame.imageAvailable),
          "vkCreateSemaphore");
    frame.sceneBuffer = createBuffer(
        sizeof(SceneData),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.weatherHistory = createBuffer(
        kWeatherHistoryCapacity * sizeof(GpuWeatherHistorySample),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.grownClouds = createBuffer(
        sizeof(GpuGrownClouds) + kMaxCloudLayers * kCloudTileBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.windField = createBuffer(
        2 * sizeof(GpuWindField),
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
            VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.instanceStaging = createBuffer(
        kMaxInstances * sizeof(InstanceData), VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.drawCountReadback = createBuffer(
        (1 + 2 * kShadowCascades) * sizeof(DrawCounters), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
    frame.instanceBuffer = createBuffer(
        kMaxInstances * sizeof(VkAccelerationStructureInstanceKHR),
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }

  check(vkCreateCommandPool(dev, &poolInfo, nullptr, &uploadPool),
        "vkCreateCommandPool");
  allocInfo.commandPool = uploadPool;
  check(vkAllocateCommandBuffers(dev, &allocInfo, &uploadCommandBuffer),
        "vkAllocateCommandBuffers");
  fenceInfo.flags = 0;
  check(vkCreateFence(dev, &fenceInfo, nullptr, &uploadFence),
        "vkCreateFence");

  VkQueryPoolCreateInfo queryInfo{};
  queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  queryInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
  queryInfo.queryCount = kFramesInFlight * (kMaxPassTimes + 1);
  check(vkCreateQueryPool(dev, &queryInfo, nullptr, &timestampPool),
        "vkCreateQueryPool");
}

// Sized for `capacity` instances once, so rebuilds never allocate.
void Renderer::Impl::createTlas(uint32_t capacity) {
  const MemoryOwner owner("traced scene");
  destroyAccelerationStructure(tlas);
  destroyBuffer(tlasScratch);
  destroyBuffer(tlasRecords);
  VkAccelerationStructureGeometryKHR tlasGeometry{};
  tlasGeometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  tlasGeometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  tlasGeometry.geometry.instances.sType =
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;

  VkAccelerationStructureBuildGeometryInfoKHR tlasBuild{};
  tlasBuild.sType =
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
  tlasBuild.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  tlasBuild.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR; // as buildTlas()
  tlasBuild.geometryCount = 1;
  tlasBuild.pGeometries = &tlasGeometry;

  VkAccelerationStructureBuildSizesInfoKHR tlasSizes{};
  tlasSizes.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
  dispatch.getAccelerationStructureBuildSizesKHR(
      VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &tlasBuild,
      &capacity, &tlasSizes);

  tlas = createAccelerationStructure(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR,
                                     tlasSizes.accelerationStructureSize);
  tlasScratch = createBuffer(
      tlasSizes.buildScratchSize,
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0, scratchAlignment);
  tlasRecords = createBuffer(
      VkDeviceSize{capacity} * sizeof(VkAccelerationStructureInstanceKHR),
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
}

void Renderer::Impl::createVisibility() {
  destroyBuffer(visibility);
  const uint32_t cellCount = placementGrid.columns * placementGrid.rows;
  visibility = createBuffer(
      (VkDeviceSize{kPlacedBase} + placedCount + stream.ringCount + cellCount +
       stream.recordCount) *
          sizeof(uint32_t),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
  // New instances start invisible; the late culling phase picks them up.
  submitNow([&](VkCommandBuffer cmd) {
    vkCmdFillBuffer(cmd, visibility.buffer, 0, VK_WHOLE_SIZE, 0);
  });
}

void Renderer::Impl::createDescriptors() {
  VkDevice dev = device.device;

  VkSamplerCreateInfo samplerInfo{};
  samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  samplerInfo.magFilter = VK_FILTER_NEAREST;
  samplerInfo.minFilter = VK_FILTER_NEAREST;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &nearestSampler),
        "vkCreateSampler");
  samplerInfo.magFilter = VK_FILTER_LINEAR;
  samplerInfo.minFilter = VK_FILTER_LINEAR;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &linearSampler),
        "vkCreateSampler");
  VkSamplerReductionModeCreateInfo reduction{};
  reduction.sType = VK_STRUCTURE_TYPE_SAMPLER_REDUCTION_MODE_CREATE_INFO;
  reduction.reductionMode = VK_SAMPLER_REDUCTION_MODE_MIN;
  samplerInfo.pNext = &reduction;
  // Culling picks a pyramid level per instance with textureLod.
  samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &minSampler),
        "vkCreateSampler");
  samplerInfo.pNext = nullptr;
  samplerInfo.maxLod = 0.0f;
  // Reverse depth: the receiver is lit when it is at least as near the sun
  // (greater) as the stored caster.
  samplerInfo.compareEnable = VK_TRUE;
  samplerInfo.compareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &shadowSampler),
        "vkCreateSampler");

  VkDescriptorSetLayoutBinding pyramidBindings[2]{};
  for (uint32_t b = 0; b < 2; ++b) {
    pyramidBindings[b].binding = b;
    pyramidBindings[b].descriptorType = b == 0
                                            ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                            : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    pyramidBindings[b].descriptorCount = 1;
    pyramidBindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  VkDescriptorSetLayoutCreateInfo pyramidLayoutInfo{};
  pyramidLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  pyramidLayoutInfo.bindingCount = 2;
  pyramidLayoutInfo.pBindings = pyramidBindings;
  check(vkCreateDescriptorSetLayout(dev, &pyramidLayoutInfo, nullptr,
                                    &pyramidSetLayout),
        "vkCreateDescriptorSetLayout");
  VkDescriptorSetLayoutBinding cullBinding = pyramidBindings[0];
  pyramidLayoutInfo.bindingCount = 1;
  pyramidLayoutInfo.pBindings = &cullBinding;
  check(vkCreateDescriptorSetLayout(dev, &pyramidLayoutInfo, nullptr, &cullSetLayout),
        "vkCreateDescriptorSetLayout");

  VkDescriptorSetLayoutBinding contactBindings[3]{};
  for (uint32_t b = 0; b < 3; ++b) {
    contactBindings[b] = pyramidBindings[b == 2 ? 1 : 0];
    contactBindings[b].binding = b;
  }
  pyramidLayoutInfo.bindingCount = 3;
  pyramidLayoutInfo.pBindings = contactBindings;
  check(vkCreateDescriptorSetLayout(dev, &pyramidLayoutInfo, nullptr,
                                    &contactSetLayout),
        "vkCreateDescriptorSetLayout");

  // One set per pyramid level, plus the culling pass's and contact shadows'.
  VkDescriptorPoolSize pyramidPoolSizes[] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxPyramidLevels + 3},
      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kMaxPyramidLevels + 1},
  };
  VkDescriptorPoolCreateInfo pyramidPoolInfo{};
  pyramidPoolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pyramidPoolInfo.maxSets = kMaxPyramidLevels + 2;
  pyramidPoolInfo.poolSizeCount = 2;
  pyramidPoolInfo.pPoolSizes = pyramidPoolSizes;
  check(vkCreateDescriptorPool(dev, &pyramidPoolInfo, nullptr, &pyramidPool),
        "vkCreateDescriptorPool");
  std::array<VkDescriptorSetLayout, kMaxPyramidLevels> pyramidSetLayouts;
  pyramidSetLayouts.fill(pyramidSetLayout);
  VkDescriptorSetAllocateInfo pyramidAlloc{};
  pyramidAlloc.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  pyramidAlloc.descriptorPool = pyramidPool;
  pyramidAlloc.descriptorSetCount = kMaxPyramidLevels;
  pyramidAlloc.pSetLayouts = pyramidSetLayouts.data();
  check(vkAllocateDescriptorSets(dev, &pyramidAlloc, pyramidSets.data()),
        "vkAllocateDescriptorSets");
  pyramidAlloc.descriptorSetCount = 1;
  pyramidAlloc.pSetLayouts = &cullSetLayout;
  check(vkAllocateDescriptorSets(dev, &pyramidAlloc, &cullSet),
        "vkAllocateDescriptorSets");
  pyramidAlloc.pSetLayouts = &contactSetLayout;
  check(vkAllocateDescriptorSets(dev, &pyramidAlloc, &contactSet),
        "vkAllocateDescriptorSets");

  // Must match post.glsl.
  constexpr VkShaderStageFlags kPostStages =
      VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutBinding bindings[7]{};
  for (uint32_t b = 0; b < 7; ++b) {
    bindings[b].binding = b;
    bindings[b].descriptorType = b == 2 || b == 4 || b == 5
                                     ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE
                                     : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[b].descriptorCount = 1;
    bindings[b].stageFlags = kPostStages;
  }

  VkDescriptorSetLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layoutInfo.bindingCount = 7;
  layoutInfo.pBindings = bindings;
  check(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &postSetLayout),
        "vkCreateDescriptorSetLayout");

  // Must match bloom.comp: sampled source, storage destination.
  for (uint32_t b = 0; b < 2; ++b) {
    bindings[b].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  }
  bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  layoutInfo.bindingCount = 2;
  check(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr, &bloomSetLayout),
        "vkCreateDescriptorSetLayout");

  // Must match atmosphere.glsl and the *_lut.comp shaders: four sampled
  // LUTs, then the same four as storage images.
  VkDescriptorSetLayoutBinding atmosphereBindings[8]{};
  for (uint32_t b = 0; b < 8; ++b) {
    atmosphereBindings[b].binding = b;
    atmosphereBindings[b].descriptorType =
        b < 4 ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
              : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    atmosphereBindings[b].descriptorCount = 1;
    atmosphereBindings[b].stageFlags =
        VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | rayStage();
  }
  VkDescriptorSetLayoutCreateInfo atmosphereLayoutInfo{};
  atmosphereLayoutInfo.sType =
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  atmosphereLayoutInfo.bindingCount = 8;
  atmosphereLayoutInfo.pBindings = atmosphereBindings;
  check(vkCreateDescriptorSetLayout(dev, &atmosphereLayoutInfo, nullptr,
                                    &atmosphereSetLayout),
        "vkCreateDescriptorSetLayout");

  VkDescriptorPoolSize poolSizes[] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8},
      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 7},
  };
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = 2;
  poolInfo.poolSizeCount = 2;
  poolInfo.pPoolSizes = poolSizes;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &descriptorPool),
        "vkCreateDescriptorPool");

  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = descriptorPool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &postSetLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &postSet),
        "vkAllocateDescriptorSets");

  allocInfo.pSetLayouts = &atmosphereSetLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &atmosphereSet),
        "vkAllocateDescriptorSets");
}

void Renderer::Impl::createAtmosphere() {
  constexpr VkFormat kLutFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
  constexpr VkImageUsageFlags kLutUsage =
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  // Sizes must match atmosphere.glsl. 32-bit floats: the reference notes
  // visible artifacts with 16-bit LUTs.
  transmittanceLut = createImage(kLutFormat, {256, 64, 1}, kLutUsage,
                                 VK_IMAGE_ASPECT_COLOR_BIT);
  multiScatteringLut = createImage(kLutFormat, {32, 32, 1}, kLutUsage,
                                   VK_IMAGE_ASPECT_COLOR_BIT);
  skyViewLut = createImage(kLutFormat, {kSkyViewSize[0], 2 * kSkyViewSize[1], 1}, kLutUsage,
                           VK_IMAGE_ASPECT_COLOR_BIT);
  aerialPerspectiveLut = createImage(kLutFormat, {32, 32, 64}, kLutUsage,
                                     VK_IMAGE_ASPECT_COLOR_BIT);
  // Zeroed: the sky capture reads last frame's clear irradiance.
  skyIrradianceBuffer = createBuffer(
      sizeof(SkyIrradiance), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
              VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT |
              VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
      0);

  const Image *luts[] = {&transmittanceLut, &multiScatteringLut, &skyViewLut,
                         &aerialPerspectiveLut};
  submitNow([&](VkCommandBuffer cmd) {
    for (const Image *lut : luts) {
      transitionImage(cmd, {lut->image, VK_IMAGE_ASPECT_COLOR_BIT,
                            VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                            VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    }
    vkCmdFillBuffer(cmd, skyIrradianceBuffer.buffer, 0, VK_WHOLE_SIZE, 0);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  });

  VkDescriptorImageInfo images[8]{};
  VkWriteDescriptorSet writes[8]{};
  for (uint32_t b = 0; b < 8; ++b) {
    const bool sampled = b < 4;
    images[b] = {sampled ? linearSampler : VK_NULL_HANDLE, luts[b % 4]->view,
                 VK_IMAGE_LAYOUT_GENERAL};
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = atmosphereSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = sampled ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                       : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[b].pImageInfo = &images[b];
  }
  vkUpdateDescriptorSets(device.device, 8, writes, 0, nullptr);
}

void Renderer::Impl::createGrade() {
  gradeLut = createImage(VK_FORMAT_R16G16B16A16_SFLOAT,
                         {kGradeLutSize, kGradeLutSize, kGradeLutSize},
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                             VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT);
  for (Image &grid : localLight) {
    grid = createImage(VK_FORMAT_R16G16_SFLOAT, kLocalLightSize,
                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
  }
  gradeBuffer = createBuffer(sizeof(GpuGrade),
                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                 VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                             0);
  submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {gradeLut.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    for (const Image &grid : localLight) {
      transitionImage(cmd, {grid.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    }
  });

  VkDescriptorImageInfo sampled{linearSampler, gradeLut.view,
                                VK_IMAGE_LAYOUT_GENERAL};
  VkDescriptorImageInfo storage{VK_NULL_HANDLE, gradeLut.view,
                                VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet writes[2]{};
  for (uint32_t i = 0; i < 2; ++i) {
    const bool isSampled = i == 0;
    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[i].dstSet = postSet;
    writes[i].dstBinding = isSampled ? 1 : 2;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = isSampled
                                   ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
                                   : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[i].pImageInfo = isSampled ? &sampled : &storage;
  }
  vkUpdateDescriptorSets(device.device, 2, writes, 0, nullptr);
  const VkDescriptorImageInfo grids[] = {{linearSampler, localLight[1].view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, localLight[0].view, VK_IMAGE_LAYOUT_GENERAL},
                                         {VK_NULL_HANDLE, localLight[1].view, VK_IMAGE_LAYOUT_GENERAL}};
  VkWriteDescriptorSet gridWrites[3]{};
  for (uint32_t i = 0; i < 3; ++i) {
    gridWrites[i] = writes[i == 0 ? 0 : 1];
    gridWrites[i].dstBinding = 3 + i;
    gridWrites[i].pImageInfo = &grids[i];
  }
  vkUpdateDescriptorSets(device.device, 3, gridWrites, 0, nullptr);
}

void Renderer::Impl::createExposureBuffers() {
  constexpr VkBufferUsageFlags kUsage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
      VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  histogramBuffer =
      createBuffer(kHistogramBins * sizeof(uint32_t), kUsage, 0);
  exposureBuffer = createBuffer(sizeof(ExposureState), kUsage, 0);
  resetExposure();
}

void Renderer::Impl::resetExposure() {
  ExposureState initial;
  initial.ev100 = kInitialEv100;
  initial.exposure = 1.0f / (1.2f * std::exp2(kInitialEv100));
  initial.previousExposure = initial.exposure;
  submitNow([&](VkCommandBuffer cmd) {
    vkCmdFillBuffer(cmd, histogramBuffer.buffer, 0, VK_WHOLE_SIZE, 0);
    vkCmdUpdateBuffer(cmd, exposureBuffer.buffer, 0, sizeof(initial),
                      &initial);

    VkMemoryBarrier2 barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    barrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                           VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
    barrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
    VkDependencyInfo dependency{};
    dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dependency.memoryBarrierCount = 1;
    dependency.pMemoryBarriers = &barrier;
    vkCmdPipelineBarrier2(cmd, &dependency);
  });
}

void Renderer::Impl::createMaterialSystem() {
  VkDevice dev = device.device;

  materialBuffer = createBuffer(
      kMaxMaterials * sizeof(GpuMaterial),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);

  // Trilinear with 16x anisotropy: textures stay sharp at grazing angles.
  VkSamplerCreateInfo samplerInfo{};
  samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  samplerInfo.magFilter = VK_FILTER_LINEAR;
  samplerInfo.minFilter = VK_FILTER_LINEAR;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  samplerInfo.anisotropyEnable = VK_TRUE;
  samplerInfo.maxAnisotropy = 16.0f;
  samplerInfo.maxLod = VK_LOD_CLAMP_NONE;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &textureSampler),
        "vkCreateSampler");
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
  check(vkCreateSampler(dev, &samplerInfo, nullptr, &terrainSampler),
        "vkCreateSampler");

  // Must match material.glsl and dfg_lut.comp.
  VkDescriptorSetLayoutBinding bindings[3]{};
  bindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT | rayStage(), nullptr};
  // The terrain mesh shader and the terrain normal map's generator read the
  // heightfield from it too.
  bindings[1] = {1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTextures,
                 VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_MESH_BIT_EXT |
                     VK_SHADER_STAGE_COMPUTE_BIT | rayStage(),
                 nullptr};
  bindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1,
                 VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  // Textures can be added while frames using the set are in flight, and
  // unused slots never need to be valid.
  VkDescriptorBindingFlags bindingFlags[3] = {
      0,
      VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT |
          VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT,
      0};
  VkDescriptorSetLayoutBindingFlagsCreateInfo flagsInfo{};
  flagsInfo.sType =
      VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
  flagsInfo.bindingCount = 3;
  flagsInfo.pBindingFlags = bindingFlags;

  VkDescriptorSetLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layoutInfo.pNext = &flagsInfo;
  layoutInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
  layoutInfo.bindingCount = 3;
  layoutInfo.pBindings = bindings;
  check(vkCreateDescriptorSetLayout(dev, &layoutInfo, nullptr,
                                    &materialSetLayout),
        "vkCreateDescriptorSetLayout");

  VkDescriptorPoolSize poolSizes[] = {
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, kMaxTextures + 1},
      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
  };
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.flags = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
  poolInfo.maxSets = 1;
  poolInfo.poolSizeCount = 2;
  poolInfo.pPoolSizes = poolSizes;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &materialPool),
        "vkCreateDescriptorPool");

  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = materialPool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &materialSetLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &materialSet),
        "vkAllocateDescriptorSets");

  dfgLut = createImage(VK_FORMAT_R16G16_SFLOAT, {kDfgLutSize, kDfgLutSize, 1},
                       VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                       VK_IMAGE_ASPECT_COLOR_BIT);
  VkDescriptorImageInfo dfgSampled{linearSampler, dfgLut.view,
                                   VK_IMAGE_LAYOUT_GENERAL};
  VkDescriptorImageInfo dfgStorage{VK_NULL_HANDLE, dfgLut.view,
                                   VK_IMAGE_LAYOUT_GENERAL};
  VkWriteDescriptorSet writes[2]{};
  writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  writes[0].dstSet = materialSet;
  writes[0].dstBinding = 0;
  writes[0].descriptorCount = 1;
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  writes[0].pImageInfo = &dfgSampled;
  writes[1] = writes[0];
  writes[1].dstBinding = 2;
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  writes[1].pImageInfo = &dfgStorage;
  vkUpdateDescriptorSets(dev, 2, writes, 0, nullptr);
}

// The DFG LUT depends on nothing but the BRDF, so it's computed once.
void Renderer::Impl::computeDfgLut() {
  VkPipeline pipeline =
      createComputePipeline(device.device, "dfg_lut.comp", sceneLayout);
  submitNow([&](VkCommandBuffer cmd) {
    transitionImage(cmd, {dfgLut.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_NONE, 0,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sceneLayout,
                            1, 1, &materialSet, 0, nullptr);
    vkCmdDispatch(cmd, kDfgLutSize / 8, kDfgLutSize / 8, 1);
    transitionImage(cmd, {dfgLut.image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                              VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  });
  destroyPipeline(device.device, pipeline);
}

void Renderer::Impl::createScene() {
  const MemoryOwner owner("frames and tables");
  vertexPool = createBuffer(kMinPoolBytes, kVertexPoolUsage, 0);
  indexPool = createBuffer(kMinPoolBytes, kIndexPoolUsage, 0);
  clusterPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  clusterVertexPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  clusterTrianglePool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  clusterNodePool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  clusterLevelPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  voxelBrickPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  voxelPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  voxelAxisPool = createBuffer(kMinPoolBytes, kPoolUsage, 0);
  voxelPoolInfo = createBuffer(sizeof(GpuVoxelPools),
                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                   VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                   VMA_ALLOCATION_CREATE_MAPPED_BIT);
  writeVoxelPoolInfo();

  constexpr VkBufferUsageFlags kTableUsage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  meshTable = createBuffer(kMaxMeshes * sizeof(MeshInfo), kTableUsage, 0);
  instanceTable =
      createBuffer(kMaxInstances * sizeof(InstanceData), kTableUsage, 0);

  constexpr VkBufferUsageFlags kListUsage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  drawCounters = createBuffer(
      sizeof(DrawCounters),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
  createVisibility();
  terrainCounters = createBuffer(
      sizeof(TerrainCounters),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
  grassPatches = createBuffer(
      kGrassPatchesSize,
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
  // Nodes are two uints (terrain.glsl).
  constexpr VkDeviceSize kNodeSize = 2 * sizeof(uint32_t);
  terrainLists = createBuffer(VkDeviceSize{3} * kMaxTerrainNodes * kNodeSize, kListUsage, 0);
  terrain.nodes = terrainLists.address + VkDeviceSize{2} * kMaxTerrainNodes * kNodeSize;
}

// What only the raster path writes and reads, some 400 MiB and with voxels a gigabyte more: made
// before its first frame, never for a program that only traces paths.
void Renderer::Impl::createRasterLists() {
  const MemoryOwner owner("raster: lists");
  constexpr VkBufferUsageFlags kListUsage =
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  if (hasVoxels && voxelInstanceList.buffer == VK_NULL_HANDLE) {
    voxelInstanceList = createBuffer(2 * (VkDeviceSize{kMaxVoxelInstances} + kMaxVoxelQuads) * 8, kListUsage, 0);
  }
  if (chunks.buffer != VK_NULL_HANDLE) {
    return;
  }
  // Two phases of work items and draw lists (see cullInstances).
  chunks = createBuffer(VkDeviceSize{2} * kMaxChunks * 2 * sizeof(uint32_t), kListUsage, 0);
  nodeQueues = createBuffer(VkDeviceSize{3} * kMaxTraversalNodes * 2 * sizeof(uint32_t),
                           kListUsage, 0);
  workItems = createBuffer(VkDeviceSize{2} * kMaxWorkItems * 2 * sizeof(uint32_t),
                           kListUsage, 0);
  drawLists = createBuffer(VkDeviceSize{2 * kDrawBuckets} * kMaxDrawnClusters * 2 *
                               sizeof(uint32_t),
                           kListUsage, 0);
  retestClusters = createBuffer(VkDeviceSize{kMaxRetestClusters} * 2 * sizeof(uint32_t),
                                kListUsage, 0);
  retestBricks = createBuffer(VkDeviceSize{kMaxBrickRetests} * 4 * sizeof(uint32_t),
                              kListUsage, 0);
}

// The pipelines that draw into the scene attachments; with debugId, the set
// with attachment 7 and the DEBUG_ID shader variants; otherwise, with the
// visibility buffer on, the set whose cluster lists and voxel quads write
// only depth and the id (attachment 7), and whose forward pipelines write id
// 0 there (terrain, far field) or leave its clear value (sky, blended).
void Renderer::Impl::createScenePipelines(bool debugId) {
  VkDevice dev = device.device;
  const bool visibility = visibilityBuffer && !debugId;
  const VkFormat formats[] = {kHdrFormat,    kMotionFormat,
                              kTransparencyMaskFormat, kAlbedoFormat,
                              kAlbedoFormat, kNormalRoughnessFormat,
                              kSunLightFormat, visibility ? kVisibilityIdFormat : kDebugIdFormat};
  // Attachment 7 only in the debug set (debug_id.glsl) or with the
  // visibility buffer.
  const std::span<const VkFormat> sceneFormats(formats, debugId || visibility ? 8 : 7);
  constexpr uint32_t kWithoutId = 0x7Fu;
  // Opaque and masked geometry is drawn as culled clusters (mesh shader),
  // blended geometry as whole meshes from the CPU (vertex shader).
  PipelineDesc meshDesc{.meshShader = debugId ? "mesh_debug.mesh" : "mesh.mesh",
                        .fragmentShader = debugId ? "mesh_debug.frag" : "mesh.frag",
                        .layout = sceneLayout,
                        .colorFormats = sceneFormats,
                        .depthFormat = kDepthFormat,
                        .dynamicCullMode = true};
  if (visibility) {
    // The masked lists are drawn once, with the alpha test; nothing is
    // shaded until the resolve.
    meshDesc.meshShader = "mesh_visibility.mesh";
    meshDesc.fragmentShader = "visibility.frag";
    meshDesc.colorWriteMaskBits = 1u << 7;
    visibilityPipeline = createGraphicsPipeline(dev, meshDesc);
    meshDesc.fragmentShader = "visibility_masked.frag";
    visibilityMaskedPipeline = createGraphicsPipeline(dev, meshDesc);
    meshDesc.colorWriteMaskBits = ~0u;
  } else {
    meshPipeline = createGraphicsPipeline(dev, meshDesc);
    // Alpha testing (discard) disables early depth testing, so masked
    // materials are shaded after a depth-only alpha-test prepass and shade
    // only the fragments whose depth equals the prepass's.
    // The debug mesh shader applies solo/hide to the depth pre-pass too.
    meshDesc.meshShader = debugId ? "mesh_debug.mesh" : "mesh.mesh";
    meshDesc.fragmentShader = "mesh_masked_depth.frag";
    meshDesc.noColorWrites = true;
    maskedDepthPipeline = createGraphicsPipeline(dev, meshDesc);
    meshDesc.noColorWrites = false;
    meshDesc.depthEqualNoWrite = true;
    meshDesc.meshShader = debugId ? "mesh_debug.mesh" : "mesh.mesh";
    meshDesc.fragmentShader = debugId ? "mesh_masked_debug.frag" : "mesh_masked.frag";
    maskedMeshPipeline = createGraphicsPipeline(dev, meshDesc);
    meshDesc.depthEqualNoWrite = false;
  }
  meshDesc.meshShader = nullptr;
  meshDesc.vertexShader = "mesh.vert";
  meshDesc.fragmentShader = "mesh_blended.frag";
  meshDesc.alphaBlend = true;
  // With the visibility buffer, blended surfaces draw after the resolve, in
  // a rendering of attachments 0-6.
  if (visibility) {
    meshDesc.colorFormats = sceneFormats.first(7);
  }
  blendedMeshPipeline = createGraphicsPipeline(dev, meshDesc);
  meshDesc.colorFormats = sceneFormats;

  // The CDLOD terrain: opaque, back faces culled.
  meshDesc.vertexShader = nullptr;
  meshDesc.meshShader = debugId ? "terrain_debug.mesh" : "terrain.mesh";
  meshDesc.fragmentShader = debugId ? "terrain_debug.frag" : visibility ? "terrain_vt.frag" : "terrain.frag";
  meshDesc.alphaBlend = false;
  terrainPipeline = createGraphicsPipeline(dev, meshDesc);
  // The generator's blades: the terrain's interface, both sides (cull mode
  // is dynamic).
  meshDesc.meshShader = debugId ? "grass_debug.mesh" : "grass.mesh";
  meshDesc.fragmentShader = debugId ? "grass_debug.frag" : visibility ? "grass_vt.frag" : "grass.frag";
  grassPipeline = createGraphicsPipeline(dev, meshDesc);

  // Far cells' canopy boxes, back faces culled; voxel.frag writes the march's
  // depth behind the face (conservative depth_less).
  meshDesc.meshShader = "voxel.mesh";
  meshDesc.fragmentShader = debugId ? "voxel_debug.frag" : visibility ? "voxel_vt.frag" : "voxel.frag";
  voxelPipeline = createGraphicsPipeline(dev, meshDesc);
  // Voxel clusters: one camera-facing quad per voxel.
  // With the visibility buffer: depth and the voxel's id only, shaded in the
  // resolve.
  meshDesc.meshShader = debugId      ? "voxel_instance_debug.mesh"
                        : visibility ? "voxel_instance_visibility.mesh"
                                     : "voxel_instance.mesh";
  meshDesc.fragmentShader = debugId     ? "voxel_instance_debug.frag"
                            : visibility ? "visibility.frag"
                                         : "voxel_instance.frag";
  meshDesc.colorWriteMaskBits = visibility ? 1u << 7 : ~0u;
  voxelInstancePipeline = createGraphicsPipeline(dev, meshDesc);
  meshDesc.colorWriteMaskBits = ~0u;
  skyPipeline = createGraphicsPipeline(dev, {.vertexShader = "sky.vert",
                                             .fragmentShader =
                                                 debugId ? "sky_debug.frag" : "sky.frag",
                                             .layout = sceneLayout,
                                             .colorFormats = sceneFormats,
                                             .depthFormat = kDepthFormat,
                                             .depthTest = false,
                                             .colorWriteMaskBits = visibility ? kWithoutId : ~0u});
}

std::array<VkPipeline *, 11> Renderer::Impl::scenePipelineSlots() {
  return {&skyPipeline,       &meshPipeline,          &maskedMeshPipeline,
          &maskedDepthPipeline, &blendedMeshPipeline, &terrainPipeline,
          &grassPipeline,     &voxelPipeline,         &voxelInstancePipeline,
          &visibilityPipeline, &visibilityMaskedPipeline};
}

void Renderer::Impl::destroyScenePipelines() {
  for (VkPipeline *pipeline : scenePipelineSlots()) {
    destroyPipeline(device.device, *pipeline);
    *pipeline = VK_NULL_HANDLE;
  }
  for (VkPipeline &pipeline : otherScenePipelines) {
    destroyPipeline(device.device, pipeline);
    pipeline = VK_NULL_HANDLE;
  }
  otherScenePipelinesValid = false;
}

void Renderer::Impl::switchScenePipelines(bool debug) {
  if (debug == debugPipelines) {
    return;
  }
  const std::array<VkPipeline *, 11> slots = scenePipelineSlots();
  if (otherScenePipelinesValid && otherScenePipelinesDebug == debug) {
    for (size_t i = 0; i < slots.size(); ++i) {
      std::swap(*slots[i], otherScenePipelines[i]);
    }
  } else {
    for (VkPipeline &pipeline : otherScenePipelines) { // a stale kept set
      destroyPipeline(device.device, pipeline);
    }
    for (size_t i = 0; i < slots.size(); ++i) {
      otherScenePipelines[i] = *slots[i];
      *slots[i] = VK_NULL_HANDLE;
    }
    createScenePipelines(debug);
  }
  otherScenePipelinesDebug = debugPipelines;
  otherScenePipelinesValid = true;
  debugPipelines = debug;
}

namespace {

// $XDG_CACHE_HOME/meridian/pipelines.bin, else ~/.cache/meridian/pipelines.bin.
std::filesystem::path pipelineCachePath() {
  if (const char *cache = std::getenv("XDG_CACHE_HOME"); cache && *cache) {
    return std::filesystem::path(cache) / "meridian" / "pipelines.bin";
  }
  const char *home = std::getenv("HOME");
  return std::filesystem::path(home ? home : ".") / ".cache" / "meridian" / "pipelines.bin";
}

} // namespace

void Renderer::Impl::createPipelines() {
  VkDevice dev = device.device;

  VkPushConstantRange pushRange{};
  pushRange.stageFlags = kScenePushStages;
  pushRange.size = sizeof(PushConstants);

  VkPipelineLayoutCreateInfo sceneLayoutInfo{};
  sceneLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  const VkDescriptorSetLayout sceneSetLayouts[] = {atmosphereSetLayout,
                                                   materialSetLayout};
  sceneLayoutInfo.setLayoutCount = 2;
  sceneLayoutInfo.pSetLayouts = sceneSetLayouts;
  sceneLayoutInfo.pushConstantRangeCount = 1;
  sceneLayoutInfo.pPushConstantRanges = &pushRange;
  check(vkCreatePipelineLayout(dev, &sceneLayoutInfo, nullptr, &sceneLayout),
        "vkCreatePipelineLayout");

  createScenePipelines(false);

  VkPushConstantRange postPushRange{};
  postPushRange.stageFlags =
      VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  postPushRange.size = sizeof(PostConstants);

  VkPipelineLayoutCreateInfo postLayoutInfo{};
  postLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  postLayoutInfo.setLayoutCount = 1;
  postLayoutInfo.pSetLayouts = &postSetLayout;
  postLayoutInfo.pushConstantRangeCount = 1;
  postLayoutInfo.pPushConstantRanges = &postPushRange;
  check(vkCreatePipelineLayout(dev, &postLayoutInfo, nullptr, &postLayout),
        "vkCreatePipelineLayout");

  VkPushConstantRange gradePushRange{};
  gradePushRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
  gradePushRange.size = sizeof(GradeConstants);
  VkPipelineLayoutCreateInfo gradeLayoutInfo = postLayoutInfo;
  gradeLayoutInfo.pPushConstantRanges = &gradePushRange;
  check(vkCreatePipelineLayout(dev, &gradeLayoutInfo, nullptr, &gradeLayout),
        "vkCreatePipelineLayout");
  gradeLutPipeline = createComputePipeline(dev, "grade_lut.comp", gradeLayout);

  VkPushConstantRange cullPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                    sizeof(CullConstants)};
  VkPipelineLayoutCreateInfo cullLayoutInfo{};
  cullLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  // Set 1 (bindless) holds the height image cluster_cull.comp's terrain
  // march reads.
  const VkDescriptorSetLayout cullSetLayouts[] = {cullSetLayout, materialSetLayout};
  cullLayoutInfo.setLayoutCount = 2;
  cullLayoutInfo.pSetLayouts = cullSetLayouts;
  cullLayoutInfo.pushConstantRangeCount = 1;
  cullLayoutInfo.pPushConstantRanges = &cullPushRange;
  check(vkCreatePipelineLayout(dev, &cullLayoutInfo, nullptr, &cullLayout),
        "vkCreatePipelineLayout");
  cellCullPipeline = createComputePipeline(dev, "cell_cull.comp", cullLayout);
  cullPipeline = createComputePipeline(dev, "cull.comp", cullLayout);
  clusterTraversePipeline = createComputePipeline(dev, "cluster_traverse.comp", cullLayout);
  clusterCullPipeline = createComputePipeline(dev, "cluster_cull.comp", cullLayout);
  voxelBricksPipeline = createComputePipeline(dev, "voxel_bricks.comp", cullLayout);

  VkPushConstantRange terrainPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                       sizeof(TerrainSelectConstants)};
  VkPipelineLayoutCreateInfo terrainLayoutInfo{};
  terrainLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  terrainLayoutInfo.pushConstantRangeCount = 1;
  terrainLayoutInfo.pPushConstantRanges = &terrainPushRange;
  check(vkCreatePipelineLayout(dev, &terrainLayoutInfo, nullptr, &terrainSelectLayout),
        "vkCreatePipelineLayout");
  terrainSelectPipeline =
      createComputePipeline(dev, "terrain_select.comp", terrainSelectLayout);

  // The ground-cover generator's patch pass reads the sward bake (bindless,
  // set 1), bound with the cull set as set 0.
  VkPushConstantRange grassPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GrassConstants)};
  VkPipelineLayoutCreateInfo grassLayoutInfo = cullLayoutInfo;
  grassLayoutInfo.pPushConstantRanges = &grassPushRange;
  check(vkCreatePipelineLayout(dev, &grassLayoutInfo, nullptr, &grassPatchesLayout),
        "vkCreatePipelineLayout");
  grassPatchesPipeline = createComputePipeline(dev, "grass_patches.comp", grassPatchesLayout);

  VkPushConstantRange pyramidPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                       sizeof(PyramidConstants)};
  VkPipelineLayoutCreateInfo pyramidLayoutInfo{};
  pyramidLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pyramidLayoutInfo.setLayoutCount = 1;
  pyramidLayoutInfo.pSetLayouts = &pyramidSetLayout;
  pyramidLayoutInfo.pushConstantRangeCount = 1;
  pyramidLayoutInfo.pPushConstantRanges = &pyramidPushRange;
  check(vkCreatePipelineLayout(dev, &pyramidLayoutInfo, nullptr, &pyramidLayout),
        "vkCreatePipelineLayout");
  pyramidPipeline = createComputePipeline(dev, "depth_pyramid.comp", pyramidLayout);

  VkPushConstantRange contactPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                       sizeof(ContactShadowConstants)};
  VkPipelineLayoutCreateInfo contactLayoutInfo{};
  contactLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  contactLayoutInfo.setLayoutCount = 1;
  contactLayoutInfo.pSetLayouts = &contactSetLayout;
  contactLayoutInfo.pushConstantRangeCount = 1;
  contactLayoutInfo.pPushConstantRanges = &contactPushRange;
  check(vkCreatePipelineLayout(dev, &contactLayoutInfo, nullptr, &contactLayout),
        "vkCreatePipelineLayout");
  contactPipeline = createComputePipeline(dev, "contact_shadows.comp", contactLayout);
  histogramPipeline =
      createComputePipeline(dev, "histogram.comp", postLayout);
  exposurePipeline = createComputePipeline(dev, "exposure.comp", postLayout);
  localLightPipeline = createComputePipeline(dev, "local_light.comp", postLayout);
  localLightBlurPipeline = createComputePipeline(dev, "local_light_blur.comp", postLayout);

  VkPushConstantRange bloomPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                     sizeof(BloomConstants)};
  VkPipelineLayoutCreateInfo bloomLayoutInfo{};
  bloomLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  bloomLayoutInfo.setLayoutCount = 1;
  bloomLayoutInfo.pSetLayouts = &bloomSetLayout;
  bloomLayoutInfo.pushConstantRangeCount = 1;
  bloomLayoutInfo.pPushConstantRanges = &bloomPushRange;
  check(vkCreatePipelineLayout(dev, &bloomLayoutInfo, nullptr, &bloomLayout),
        "vkCreatePipelineLayout");
  bloomDownPipeline = createComputePipeline(dev, "bloom_down.comp", bloomLayout);
  bloomUpPipeline = createComputePipeline(dev, "bloom_up.comp", bloomLayout);
  bloomCompositePipeline =
      createComputePipeline(dev, "bloom_composite.comp", bloomLayout);

  transmittanceLutPipeline =
      createComputePipeline(dev, "transmittance_lut.comp", sceneLayout);
  multiScatteringLutPipeline =
      createComputePipeline(dev, "multiscattering_lut.comp", sceneLayout);
  skyViewLutPipeline =
      createComputePipeline(dev, "sky_view_lut.comp", sceneLayout);
  aerialPerspectiveLutPipeline =
      createComputePipeline(dev, "aerial_perspective_lut.comp", sceneLayout);
  skyIrradiancePipeline =
      createComputePipeline(dev, "sky_irradiance.comp", sceneLayout);

  const VkFormat swapchainFormat[] = {swapchain.image_format};
  tonemapPipeline =
      createGraphicsPipeline(dev, {.vertexShader = "fullscreen.vert",
                                   .fragmentShader = "tonemap.frag",
                                   .layout = postLayout,
                                   .colorFormats = swapchainFormat});
}

Renderer::Renderer(Window &window, UpscalerProvider *provider,
                   const AaSettings &aa)
    : impl_(std::make_unique<Impl>()) {
  impl_->window = window.handle();
  impl_->windowSize = &window;
  impl_->upscalerProvider = provider;

  vkb::InstanceBuilder instanceBuilder;
  instanceBuilder.set_app_name("Meridian").require_api_version(1, 3, 0);
  if (provider) {
    instanceBuilder.enable_extensions(provider->instanceExtensions());
  }
  if (kEnableValidation) {
    instanceBuilder.request_validation_layers()
        .add_validation_feature_enable(
            VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT)
        .set_debug_callback(debugCallback)
        .set_debug_messenger_severity(
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT);
  }
  auto instance = instanceBuilder.build();
  if (!instance) {
    throw std::runtime_error(instance.error().message());
  }
  impl_->instance = instance.value();

  check(glfwCreateWindowSurface(impl_->instance.instance, impl_->window,
                                nullptr, &impl_->surface),
        "glfwCreateWindowSurface");

  VkPhysicalDeviceFeatures features{};
  features.samplerAnisotropy = VK_TRUE;
  // Blended surfaces blend color and the transparency mask differently
  // from the other attachments, which they leave untouched.
  features.independentBlend = VK_TRUE;
  // The terrain normal map (RG16_SNORM) is written from a compute shader.
  features.shaderStorageImageExtendedFormats = VK_TRUE;
  // The debug shader variants' light split is a fragment shader store.
  features.fragmentStoresAndAtomics = VK_TRUE;

  VkPhysicalDeviceVulkan12Features features12{};
  features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  features12.bufferDeviceAddress = VK_TRUE;
  // Min-reduction sampling builds the occlusion depth pyramid.
  features12.samplerFilterMinmax = VK_TRUE;
  // Bindless textures: one large, partially filled array indexed per pixel.
  features12.descriptorIndexing = VK_TRUE;
  features12.runtimeDescriptorArray = VK_TRUE;
  features12.shaderSampledImageArrayNonUniformIndexing = VK_TRUE;
  features12.descriptorBindingPartiallyBound = VK_TRUE;
  features12.descriptorBindingVariableDescriptorCount = VK_TRUE;
  features12.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;

  VkPhysicalDeviceVulkan13Features features13{};
  features13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
  features13.dynamicRendering = VK_TRUE;
  features13.synchronization2 = VK_TRUE;
  // discard (alpha masking) compiles to demote-to-helper in SPIR-V 1.6.
  features13.shaderDemoteToHelperInvocation = VK_TRUE;
  // glslc declares mesh shader workgroup sizes with LocalSizeId.
  features13.maintenance4 = VK_TRUE;

  // Hardware ray tracing is required: shadows (and later reflections and GI)
  // are traced with ray queries.
  VkPhysicalDeviceAccelerationStructureFeaturesKHR accelerationFeatures{};
  accelerationFeatures.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
  accelerationFeatures.accelerationStructure = VK_TRUE;

  VkPhysicalDeviceMeshShaderFeaturesEXT meshShaderFeatures{};
  meshShaderFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
  meshShaderFeatures.meshShader = VK_TRUE;

  VkPhysicalDeviceRayQueryFeaturesKHR rayQueryFeatures{};
  rayQueryFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
  rayQueryFeatures.rayQuery = VK_TRUE;

  // The scene pass binds null views for the guide attachments when the
  // upscaler wants no guides; their writes are discarded.
  // The debug shader variants order their light split writes per pixel
  // (debug_id.glsl); the main shaders don't use it.
  VkPhysicalDeviceFragmentShaderInterlockFeaturesEXT interlockFeatures{};
  interlockFeatures.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_INTERLOCK_FEATURES_EXT;
  interlockFeatures.fragmentShaderPixelInterlock = VK_TRUE;

  VkPhysicalDeviceDynamicRenderingUnusedAttachmentsFeaturesEXT unusedFeatures{};
  unusedFeatures.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_FEATURES_EXT;
  unusedFeatures.dynamicRenderingUnusedAttachments = VK_TRUE;

  auto physical =
      vkb::PhysicalDeviceSelector{impl_->instance}
          .set_minimum_version(1, 3)
          .set_required_features(features)
          .set_required_features_12(features12)
          .set_required_features_13(features13)
          .add_required_extension(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)
          .add_required_extension(VK_KHR_RAY_QUERY_EXTENSION_NAME)
          .add_required_extension(
              VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)
          .add_required_extension_features(accelerationFeatures)
          .add_required_extension_features(rayQueryFeatures)
          .add_required_extension(
              VK_EXT_DYNAMIC_RENDERING_UNUSED_ATTACHMENTS_EXTENSION_NAME)
          .add_required_extension_features(unusedFeatures)
          .add_required_extension(VK_EXT_FRAGMENT_SHADER_INTERLOCK_EXTENSION_NAME)
          .add_required_extension_features(interlockFeatures)
          .add_required_extension(VK_EXT_MESH_SHADER_EXTENSION_NAME)
          .add_required_extension_features(meshShaderFeatures)
          .set_surface(impl_->surface)
          .select();
  if (!physical) {
    throw std::runtime_error(physical.error().message());
  }
  {
    // voxel_bricks.comp's prefix sums.
    VkPhysicalDeviceSubgroupProperties subgroup{};
    subgroup.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &subgroup;
    vkGetPhysicalDeviceProperties2(physical.value().physical_device, &properties);
    const VkSubgroupFeatureFlags needed =
        VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT;
    if ((subgroup.supportedStages & VK_SHADER_STAGE_COMPUTE_BIT) == 0 ||
        (subgroup.supportedOperations & needed) != needed) {
      throw std::runtime_error("GPU lacks subgroup arithmetic in compute shaders");
    }
  }
  { // rays pass through leaves faster where the GPU can be told what is leaf
    VkPhysicalDeviceOpacityMicromapFeaturesEXT feature{};
    feature.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT;
    feature.micromap = VK_TRUE;
    impl_->micromaps = std::getenv("MERIDIAN_NO_MICROMAPS") == nullptr && physical.value().is_extension_present(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME) &&
                       physical.value().enable_extension_features_if_present(feature) &&
                       physical.value().enable_extension_if_present(VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME);
#if defined(VK_KHR_OPACITY_MICROMAP_EXTENSION_NAME) && defined(MERIDIAN_MICROMAPS) // inline rays use them only where a shader may say so
    VkPhysicalDeviceOpacityMicromapFeaturesKHR inlineRays{};
    inlineRays.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_KHR;
    inlineRays.micromap = VK_TRUE;
    VkPhysicalDeviceDeviceAddressCommandsFeaturesKHR addresses{}; // it depends on these
    addresses.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEVICE_ADDRESS_COMMANDS_FEATURES_KHR;
    addresses.deviceAddressCommands = VK_TRUE;
    impl_->micromaps = impl_->micromaps && physical.value().is_extension_present(VK_KHR_OPACITY_MICROMAP_EXTENSION_NAME) &&
                       physical.value().enable_extension_features_if_present(addresses) &&
                       physical.value().enable_extension_if_present(VK_KHR_DEVICE_ADDRESS_COMMANDS_EXTENSION_NAME) &&
                       physical.value().enable_extension_features_if_present(inlineRays) &&
                       physical.value().enable_extension_if_present(VK_KHR_OPACITY_MICROMAP_EXTENSION_NAME);
#else
    impl_->micromaps = false;
#endif
    std::printf("Opacity micromaps: %s\n", impl_->micromaps ? "on" : "not available; every leaf is tested");
  }
  { // programs of rays (path_trace.rgen), and gathering them by what they have met
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR programs{};
    programs.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    programs.rayTracingPipeline = VK_TRUE;
    VkPhysicalDeviceRayTracingInvocationReorderFeaturesNV sorts{};
    sorts.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_NV;
    sorts.rayTracingInvocationReorder = VK_TRUE;
    impl_->rayPrograms = std::getenv("MERIDIAN_NO_RAY_PROGRAMS") == nullptr && physical.value().is_extension_present(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME) &&
                         physical.value().enable_extension_features_if_present(programs) && physical.value().enable_extension_if_present(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME);
    impl_->sortsRays = impl_->rayPrograms && physical.value().is_extension_present(VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME) &&
                       physical.value().enable_extension_features_if_present(sorts) && physical.value().enable_extension_if_present(VK_NV_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME);
    std::printf("Ray programs: %s\n", impl_->sortsRays ? "on, sorted" : impl_->rayPrograms ? "on" : "not available; the eye's rays are a pixel shader's");
  }
  if (provider) {
    for (const char *extension : provider->deviceExtensions(
             impl_->instance.instance, physical.value().physical_device)) {
      physical.value().enable_extension_if_present(extension);
    }
  }

  auto device = [&] {
    DriverLeakScope driverLeak;
    return vkb::DeviceBuilder{physical.value()}.build();
  }();
  if (!device) {
    throw std::runtime_error(device.error().message());
  }
  impl_->device = device.value();
  impl_->dispatch = impl_->device.make_table();
  if (provider) {
    provider->init({impl_->instance.instance, physical.value().physical_device,
                    impl_->device.device, impl_->instance.fp_vkGetInstanceProcAddr,
                    impl_->device.fp_vkGetDeviceProcAddr});
  }

  VkPhysicalDeviceAccelerationStructurePropertiesKHR accelerationProperties{};
  accelerationProperties.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
  VkPhysicalDeviceMeshShaderPropertiesEXT meshProperties{};
  meshProperties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_PROPERTIES_EXT;
  accelerationProperties.pNext = &meshProperties;
  VkPhysicalDeviceVulkan13Properties properties13{};
  properties13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_PROPERTIES;
  meshProperties.pNext = &properties13;
  VkPhysicalDeviceProperties2 properties{};
  properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  properties.pNext = &accelerationProperties;
  vkGetPhysicalDeviceProperties2(physical.value().physical_device, &properties);
  // The voxel passes' dispatches stay within the limits checked here: one
  // voxel_bricks.comp workgroup per voxel cluster, one voxel_instance.mesh
  // workgroup per 64 voxel quads.
  static_assert(kMaxVoxelInstances <= kMaxWorkItems);
  static_assert((kMaxVoxelQuads + 63) / 64 <= kMaxDrawnClusters);
  if (meshProperties.maxMeshWorkGroupCount[0] < kMaxDrawnClusters ||
      meshProperties.maxMeshWorkGroupTotalCount < kMaxDrawnClusters ||
      properties.properties.limits.maxComputeWorkGroupCount[0] < kMaxWorkItems) {
    throw std::runtime_error("GPU dispatch limits are below the culling list sizes");
  }
  impl_->scratchAlignment =
      accelerationProperties.minAccelerationStructureScratchOffsetAlignment;
  impl_->maxBufferSize = properties13.maxBufferSize;

  impl_->graphicsQueue =
      impl_->device.get_queue(vkb::QueueType::graphics).value();
  impl_->graphicsQueueFamily =
      impl_->device.get_queue_index(vkb::QueueType::graphics).value();

  VmaAllocatorCreateInfo allocatorInfo{};
  allocatorInfo.flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT;
  allocatorInfo.physicalDevice = physical.value().physical_device;
  allocatorInfo.device = impl_->device.device;
  allocatorInfo.instance = impl_->instance.instance;
  allocatorInfo.vulkanApiVersion = VK_API_VERSION_1_3;
  check(vmaCreateAllocator(&allocatorInfo, &impl_->allocator),
        "vmaCreateAllocator");

  {
    // The driver checks the data's header (device, driver version) and
    // starts empty on a mismatch.
    std::vector<char> data;
    if (std::ifstream file(pipelineCachePath(), std::ios::binary); file) {
      data.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    }
    VkPipelineCacheCreateInfo cacheInfo{};
    cacheInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    cacheInfo.initialDataSize = data.size();
    cacheInfo.pInitialData = data.data();
    if (vkCreatePipelineCache(impl_->device.device, &cacheInfo, nullptr, &impl_->pipelineCache) !=
        VK_SUCCESS) {
      cacheInfo.initialDataSize = 0;
      check(vkCreatePipelineCache(impl_->device.device, &cacheInfo, nullptr,
                                  &impl_->pipelineCache),
            "vkCreatePipelineCache");
    }
    setPipelineCache(impl_->pipelineCache);
  }

  impl_->timestampPeriodNs = physical.value().properties.limits.timestampPeriod;
  impl_->createFrames();
  impl_->createDescriptors();
  impl_->setAaSettings(aa);
  impl_->createSwapchain();
  impl_->createMaterialSystem();
  impl_->createPipelines();
  impl_->computeDfgLut();
  impl_->createExposureBuffers();
  impl_->createGrade();
  impl_->createAtmosphere();
  impl_->createClouds();
  impl_->createReference();
  impl_->createSunShadows();
  impl_->createScene();

  ImGui::CreateContext();
  ImGui::GetIO().IniFilename = nullptr;
  // Panels can dock into each other and into the editor's dockspace
  // (editor/editor.h).
  ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_DockingEnable;
  ImGui::StyleColorsDark();
  // The backend's default 13 px font is tiny on a 1440p fullscreen window.
  ImGui::GetStyle().FontSizeBase = 18.0f;
  // The overlay draws into the sRGB swapchain, which encodes on write, but
  // ImGui colours are already sRGB: linearize them so they come out as set.
  for (ImVec4 &color : ImGui::GetStyle().Colors) {
    for (float *channel : {&color.x, &color.y, &color.z}) {
      *channel = *channel <= 0.04045f ? *channel / 12.92f
                                      : std::pow((*channel + 0.055f) / 1.055f, 2.4f);
    }
  }
  ImGui_ImplGlfw_InitForVulkan(impl_->window, true);
  const VkFormat overlayFormat[] = {impl_->swapchain.image_format};
  ImGui_ImplVulkan_InitInfo imguiInfo{};
  imguiInfo.ApiVersion = VK_API_VERSION_1_3;
  imguiInfo.Instance = impl_->instance.instance;
  imguiInfo.PhysicalDevice = physical.value().physical_device;
  imguiInfo.Device = impl_->device.device;
  imguiInfo.QueueFamily = impl_->graphicsQueueFamily;
  imguiInfo.Queue = impl_->graphicsQueue;
  imguiInfo.DescriptorPoolSize = IMGUI_IMPL_VULKAN_MINIMUM_SAMPLED_IMAGE_POOL_SIZE;
  imguiInfo.MinImageCount = 2;
  imguiInfo.ImageCount = static_cast<uint32_t>(impl_->swapchainImages.size());
  imguiInfo.UseDynamicRendering = true;
  VkPipelineRenderingCreateInfo &rendering =
      imguiInfo.PipelineInfoMain.PipelineRenderingCreateInfo;
  rendering.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
  rendering.colorAttachmentCount = 1;
  rendering.pColorAttachmentFormats = overlayFormat;
  ImGui_ImplVulkan_Init(&imguiInfo);

  std::cout << "GPU: " << physical.value().name << "\n";
}

Renderer::~Renderer() {
  VkDevice dev = impl_->device.device;
  vkDeviceWaitIdle(dev);
  impl_->destroyFilm();
  impl_->stands.reset();

  // Saved whole, through a temporary file, so a crash mid-write never leaves
  // a torn cache.
  if (size_t size = 0;
      vkGetPipelineCacheData(dev, impl_->pipelineCache, &size, nullptr) == VK_SUCCESS && size) {
    std::vector<char> data(size);
    if (vkGetPipelineCacheData(dev, impl_->pipelineCache, &size, data.data()) == VK_SUCCESS) {
      const std::filesystem::path path = pipelineCachePath();
      std::error_code error;
      std::filesystem::create_directories(path.parent_path(), error);
      const std::filesystem::path temporary = path.string() + ".tmp";
      if (std::ofstream file(temporary, std::ios::binary);
          file && file.write(data.data(), static_cast<std::streamsize>(size))) {
        file.close();
        std::filesystem::rename(temporary, path, error);
      }
    }
  }
  setPipelineCache(VK_NULL_HANDLE);
  vkDestroyPipelineCache(dev, impl_->pipelineCache, nullptr);

  ImGui_ImplVulkan_Shutdown();
  ImGui_ImplGlfw_Shutdown();
  ImGui::DestroyContext();

  for (GpuMesh &mesh : impl_->meshes) {
    impl_->destroyAccelerationStructure(mesh.blas);
  }
  impl_->destroyMicromaps();
  for (AccelerationStructure &blas : impl_->prototypeBlas) {
    impl_->destroyAccelerationStructure(blas);
  }
  impl_->destroyMovingPlants();
  impl_->land.reset();
  impl_->destroyFarField();
  for (Buffer *buffer :
       {&impl_->vertexPool, &impl_->indexPool, &impl_->meshTable,
        &impl_->instanceTable, &impl_->workItems, &impl_->drawLists, &impl_->drawCounters,
        &impl_->retestClusters, &impl_->retestBricks,
        &impl_->clusterPool, &impl_->clusterVertexPool, &impl_->clusterTrianglePool,
        &impl_->clusterNodePool, &impl_->clusterLevelPool, &impl_->nodeQueues,
        &impl_->voxelBrickPool, &impl_->voxelPool, &impl_->voxelAxisPool, &impl_->voxelPoolInfo,
        &impl_->voxelInstanceList,
        &impl_->visibility, &impl_->terrainCounters, &impl_->terrainLists, &impl_->grassPatches,
        &impl_->terrainPyramid, &impl_->geoBuffer, &impl_->placedInstances, &impl_->cells, &impl_->chunks,
        &impl_->prototypeTable, &impl_->prototypeMeshTable, &impl_->tlasRecords}) {
    impl_->destroyBuffer(*buffer);
  }

  impl_->destroySunShadows();
  impl_->destroyCloudVolume();
  impl_->destroyClouds();
  impl_->destroyReference();
  destroyPipeline(impl_->device.device, impl_->pathPipeline);
  destroyPipeline(impl_->device.device, impl_->pathFirstPipeline);
  destroyPipeline(impl_->device.device, impl_->pathManyPipeline);
  destroyPipeline(impl_->device.device, impl_->pathFirstManyPipeline);
  impl_->destroyRayProgram();
  impl_->destroyGi();
  impl_->destroyTerrainShadow();
  impl_->destroyRadianceCache();
  destroyPipeline(dev, impl_->tonemapPipeline);
  destroyPipeline(dev, impl_->localLightPipeline);
  destroyPipeline(dev, impl_->localLightBlurPipeline);
  destroyPipeline(dev, impl_->gradeLutPipeline);
  destroyPipeline(dev, impl_->skyIrradiancePipeline);
  destroyPipeline(dev, impl_->aerialPerspectiveLutPipeline);
  destroyPipeline(dev, impl_->skyViewLutPipeline);
  destroyPipeline(dev, impl_->multiScatteringLutPipeline);
  destroyPipeline(dev, impl_->transmittanceLutPipeline);
  destroyPipeline(dev, impl_->exposurePipeline);
  destroyPipeline(dev, impl_->bloomDownPipeline);
  destroyPipeline(dev, impl_->bloomUpPipeline);
  destroyPipeline(dev, impl_->bloomCompositePipeline);
  vkDestroyPipelineLayout(dev, impl_->bloomLayout, nullptr);
  destroyPipeline(dev, impl_->histogramPipeline);
  destroyPipeline(dev, impl_->contactPipeline);
  vkDestroyPipelineLayout(dev, impl_->contactLayout, nullptr);
  destroyPipeline(dev, impl_->pyramidPipeline);
  vkDestroyPipelineLayout(dev, impl_->pyramidLayout, nullptr);
  destroyPipeline(dev, impl_->cellCullPipeline);
  destroyPipeline(dev, impl_->cullPipeline);
  destroyPipeline(dev, impl_->clusterTraversePipeline);
  destroyPipeline(dev, impl_->clusterCullPipeline);
  destroyPipeline(dev, impl_->voxelBricksPipeline);
  vkDestroyPipelineLayout(dev, impl_->cullLayout, nullptr);
  vkDestroyPipelineLayout(dev, impl_->postLayout, nullptr);
  vkDestroyPipelineLayout(dev, impl_->gradeLayout, nullptr);
  // Destroyed here whichever set is in use; destroySwapchain mustn't remake them.
  impl_->debugPipelines = false;
  impl_->destroyScenePipelines();
  destroyPipeline(dev, impl_->terrainSelectPipeline);
  vkDestroyPipelineLayout(dev, impl_->terrainSelectLayout, nullptr);
  destroyPipeline(dev, impl_->grassPatchesPipeline);
  vkDestroyPipelineLayout(dev, impl_->grassPatchesLayout, nullptr);
  vkDestroyPipelineLayout(dev, impl_->sceneLayout, nullptr);

  vkDestroyQueryPool(dev, impl_->timestampPool, nullptr);
  vkDestroyFence(dev, impl_->uploadFence, nullptr);
  vkDestroyCommandPool(dev, impl_->uploadPool, nullptr);
  impl_->destroyAccelerationStructure(impl_->tlas);
  impl_->destroyBuffer(impl_->tlasScratch);
  impl_->destroyStream();
  for (FrameData &frame : impl_->frames) {
    impl_->destroyBuffer(frame.instanceBuffer);
    impl_->destroyBuffer(frame.instanceStaging);
    impl_->destroyBuffer(frame.sceneBuffer);
    impl_->destroyBuffer(frame.weatherHistory);
    impl_->destroyBuffer(frame.grownClouds);
    impl_->destroyBuffer(frame.windField);
    impl_->destroyBuffer(frame.drawCountReadback);
    vkDestroySemaphore(dev, frame.imageAvailable, nullptr);
    vkDestroyFence(dev, frame.renderFence, nullptr);
    vkDestroyCommandPool(dev, frame.commandPool, nullptr);
  }

  for (Image &texture : impl_->textures) {
    impl_->destroyImage(texture);
  }
  impl_->destroyImage(impl_->dfgLut);
  impl_->destroyImage(impl_->terrainHeightImage);
  impl_->destroyImage(impl_->forestFloorImage);
  impl_->destroyImage(impl_->swardImage);
  impl_->destroyImage(impl_->terrainNormalImage);
  vkDestroySampler(dev, impl_->terrainSampler, nullptr);
  impl_->destroyBuffer(impl_->windLand);
  impl_->destroyBuffer(impl_->windCover);
  impl_->destroyBuffer(impl_->materialBuffer);
  vkDestroyDescriptorPool(dev, impl_->materialPool, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->materialSetLayout, nullptr);
  vkDestroySampler(dev, impl_->textureSampler, nullptr);
  impl_->destroyBuffer(impl_->skyIrradianceBuffer);
  impl_->destroyImage(impl_->aerialPerspectiveLut);
  impl_->destroyImage(impl_->skyViewLut);
  impl_->destroyImage(impl_->multiScatteringLut);
  impl_->destroyImage(impl_->transmittanceLut);
  impl_->destroyImage(impl_->gradeLut);
  for (Image &grid : impl_->localLight) {
    impl_->destroyImage(grid);
  }
  impl_->destroyBuffer(impl_->gradeBuffer);
  impl_->destroyBuffer(impl_->exposureBuffer);
  impl_->destroyBuffer(impl_->histogramBuffer);
  impl_->destroySwapchain();
  if (impl_->upscalerProvider) {
    impl_->upscalerProvider->shutdown();
  }
  vkDestroyDescriptorPool(dev, impl_->pyramidPool, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->pyramidSetLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->cullSetLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->contactSetLayout, nullptr);
  vkDestroySampler(dev, impl_->minSampler, nullptr);
  vkDestroyDescriptorPool(dev, impl_->descriptorPool, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->atmosphereSetLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->postSetLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, impl_->bloomSetLayout, nullptr);
  vkDestroySampler(dev, impl_->linearSampler, nullptr);
  vkDestroySampler(dev, impl_->shadowSampler, nullptr);
  vkDestroySampler(dev, impl_->nearestSampler, nullptr);
  vmaDestroyAllocator(impl_->allocator);

  vkb::destroy_device(impl_->device);
  vkb::destroy_surface(impl_->instance, impl_->surface);
  vkb::destroy_instance(impl_->instance);
}

} // namespace meridian
