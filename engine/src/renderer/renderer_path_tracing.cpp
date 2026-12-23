// The real-time path tracer: path_trace.frag in place of the raster scene
// passes. It writes the same attachments and depth, so everything after the
// scene (clouds, the upscaler, exposure, debug views) is shared.
#include "pipeline_registry.h"
#include "renderer_impl.h"
#include "vulkan_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace meridian {

void Renderer::setPathTracing(bool on) {
  Impl &r = *impl_;
  if (on == r.pathTracing) {
    return;
  }
  if (on && !r.rayTracing) {
    if (!r.pathTracingRefused) {
      std::printf("path tracing needs --ray-tracing on at launch\n");
    }
    r.pathTracingRefused = true;
    return;
  }
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  if (on && !r.pathPipeline) {
    r.pathPipeline = r.createPathPipeline(r.micromaps ? "path_trace_maps.frag" : "path_trace.frag");
    r.pathFirstPipeline = r.createPathPipeline(r.micromaps ? "path_trace_first_maps.frag" : "path_trace_first.frag");
    if (r.rayPrograms) {
      r.createRayProgram();
    }
  }
  AaSettings aa = r.aaSettings;
  if (on) {
    r.rasterAa = aa;
    aa.rayReconstruction = true;
    aa.preset = 0; // a Super Resolution preset means nothing to it
  } else {
    aa = r.rasterAa;
  }
  r.pathTracing = on;
  setAntiAliasing(aa);
  if (on && !r.aaSettings.rayReconstruction) {
    std::printf("path tracing without DLSS Ray Reconstruction: the image stays noisy\n");
  }
  // The raster path's shadow maps, probes and culling history stood still
  // meanwhile, and the two renderers' exposures differ.
  cut();
}

VkPipeline Renderer::Impl::createPathPipeline(const char *shader) {
  // Attachment 2, the transparency mask, and 6, the raster sun light, keep
  // their clear values.
  const VkFormat formats[] = {kHdrFormat,    kMotionFormat, kTransparencyMaskFormat,
                              kAlbedoFormat, kAlbedoFormat, kNormalRoughnessFormat,
                              kSunLightFormat, kDebugIdFormat};
  return createGraphicsPipeline(device.device, {.vertexShader = "path_trace.vert",
                                                .fragmentShader = shader,
                                                .layout = sceneLayout,
                                                .colorFormats = formats,
                                                .depthFormat = kDepthFormat,
                                                .colorWriteMaskBits = 0xBBu});
}

GpuRadianceCache Renderer::Impl::radianceCacheNow() {
  if (!pathMemory || clouds.grownLayers == 0) { // its programs know grown clouds only
    radianceStale = true;
    return {};
  }
  if (radianceUpdatePipeline == VK_NULL_HANDLE) {
    constexpr VkDeviceSize kBytes[] = {4, 16, 16};
    for (size_t i = 0; i < radianceCache.size(); ++i) {
      radianceCache[i] = createBuffer(kRadianceCells * kBytes[i],
                                      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                      0);
    }
    radianceUpdatePipeline =
        createComputePipeline(device.device, micromaps ? "radiance_cache_update_maps.comp" : "radiance_cache_update.comp", sceneLayout);
    radianceResolvePipeline =
        createComputePipeline(device.device, "radiance_cache_resolve.comp", sceneLayout);
    pathBouncePipeline = createComputePipeline(device.device, micromaps ? "path_bounce_maps.comp" : "path_bounce.comp", cloudMarchLayout);
  }
  const VkDeviceSize rays = VkDeviceSize{renderExtent.width} * renderExtent.height * kPathRayBytes;
  if (pathsCut() && pathRays.size < rays) { // the picture grew
    check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
    if (pathRays.buffer != VK_NULL_HANDLE) {
      destroyBuffer(pathRays);
    }
    pathRays = createBuffer(
        rays, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0);
  }
  GpuRadianceCache now;
  now.keys = radianceCache[0].address;
  now.sums = radianceCache[1].address;
  now.cells = radianceCache[2].address;
  now.on = 1;
  now.rays = pathRays.address;
  return now;
}

void Renderer::Impl::destroyRadianceCache() {
  if (radianceUpdatePipeline == VK_NULL_HANDLE) {
    return;
  }
  destroyPipeline(device.device, radianceUpdatePipeline);
  destroyPipeline(device.device, radianceResolvePipeline);
  destroyPipeline(device.device, pathBouncePipeline);
  radianceUpdatePipeline = radianceResolvePipeline = pathBouncePipeline = VK_NULL_HANDLE;
  if (pathRays.buffer != VK_NULL_HANDLE) {
    destroyBuffer(pathRays);
    pathRays = {};
  }
  for (Buffer &buffer : radianceCache) {
    destroyBuffer(buffer);
    buffer = {};
  }
}

// Takes what the last frame's paths found into the means, before this one's read
// them.
void Renderer::Impl::resolveRadianceCache(VkCommandBuffer cmd, const PushConstants &scenePush) {
  constexpr VkPipelineStageFlags2 kUsers =
      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
  constexpr VkAccessFlags2 kUse =
      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  // The first frames after a jump still read the old sky's light here and there; one
  // sample of noon would glow in the night for as long as it is remembered.
  constexpr uint64_t kSettling = 12; // frames
  if (radianceStale) {
    radianceSettled = frameNumber + kSettling;
  }
  if (radianceStale || frameNumber < radianceSettled) {
    memoryBarrier(cmd, kUsers, kUse, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (const Buffer &buffer : radianceCache) {
      vkCmdFillBuffer(cmd, buffer.buffer, 0, VK_WHOLE_SIZE, 0);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kUsers, kUse);
    radianceStale = false;
    return;
  }
  memoryBarrier(cmd, kUsers, kUse, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kUse);
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sceneLayout, 0, 2, sets, 0, nullptr);
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(scenePush), &scenePush);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, radianceResolvePipeline);
  vkCmdDispatch(cmd, 1024, kRadianceCells / (64 * 1024), 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, kUse, kUsers, kUse);
}

// Follows a few whole paths, for the next frame. Beside the picture's own, which
// may read a cell's key as this claims it: it finds the cell or doesn't.
void Renderer::Impl::updateRadianceCache(VkCommandBuffer cmd, const PushConstants &scenePush) {
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, sceneLayout, 0, 2, sets, 0, nullptr);
  // As many paths a second at any frame rate, as 30 whole frames would follow.
  constexpr float kWholeASecond = 30.0f;
  const uint32_t rows = (renderExtent.height + kRadianceBlock - 1) / kRadianceBlock;
  const uint32_t now = std::clamp(static_cast<uint32_t>(std::ceil(static_cast<float>(rows) * kWholeASecond * cloudFrameSeconds)), rows / 6, rows);
  PushConstants push = scenePush;
  push.drawList = now;
  push.value = static_cast<float>(radianceRow % rows);
  radianceRow = (radianceRow + now) % rows;
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, radianceUpdatePipeline);
  const auto groups = [](uint32_t pixels) {
    return (pixels + 8 * kRadianceBlock - 1) / (8 * kRadianceBlock);
  };
  vkCmdDispatch(cmd, groups(renderExtent.width), (now + 7) / 8, 1);
}

void Renderer::Impl::drawPathTraced(VkCommandBuffer cmd, const VkRenderingInfo &sceneRendering,
                                    const PushConstants &scenePush) {
  // path_picture.glsl unpacks these.
  PushConstants push = scenePush;
  push.drawList = pathBounces | pathSamples << 8;
  push.value = pathCap;
  const bool many = pathSamples > 1; // rarely asked for, and slower: a program of its own
  if (rayProgram.pipeline != VK_NULL_HANDLE && !many && pathsCut() && debugId.image == VK_NULL_HANDLE && specularAlbedo.image != VK_NULL_HANDLE) {
    traceFirstSurfaces(cmd, sceneRendering, push);
    return;
  }
  VkRenderingAttachmentInfo attachments[8];
  std::copy_n(sceneRendering.pColorAttachments, 7, attachments);
  attachments[7] = attachments[0];
  attachments[7].imageView = debugId.view; // null unless a debug view is on
  VkRenderingInfo rendering = sceneRendering;
  rendering.colorAttachmentCount = static_cast<uint32_t>(std::size(attachments));
  rendering.pColorAttachments = attachments;
  vkCmdBeginRendering(cmd, &rendering);

  const VkViewport viewport{0.0f, 0.0f, float(renderExtent.width), float(renderExtent.height),
                            0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, renderExtent};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
  VkPipeline &pipeline = many ? (pathsCut() ? pathFirstManyPipeline : pathManyPipeline) : pathsCut() ? pathFirstPipeline : pathPipeline;
  if (pipeline == VK_NULL_HANDLE) {
    pipeline = createPathPipeline(pathsCut() ? (micromaps ? "path_trace_first_many_maps.frag" : "path_trace_first_many.frag") : (micromaps ? "path_trace_many_maps.frag" : "path_trace_many.frag"));
  }
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 2, sets, 0,
                          nullptr);
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRendering(cmd);
}

void Renderer::Impl::createRayProgram() {
  VkDevice dev = device.device;
  RayProgram &p = rayProgram;
  std::array<VkDescriptorSetLayoutBinding, 5> bindings{};
  for (uint32_t b = 0; b < bindings.size(); ++b) {
    bindings[b] = {b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_RAYGEN_BIT_KHR, nullptr};
  }
  VkDescriptorSetLayoutCreateInfo setInfo{};
  setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  setInfo.bindingCount = static_cast<uint32_t>(bindings.size());
  setInfo.pBindings = bindings.data();
  check(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &p.setLayout), "vkCreateDescriptorSetLayout");
  const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, static_cast<uint32_t>(bindings.size())};
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = 1;
  poolInfo.poolSizeCount = 1;
  poolInfo.pPoolSizes = &size;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &p.pool), "vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = p.pool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &p.setLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &p.set), "vkAllocateDescriptorSets");
  const VkDescriptorSetLayout layouts[] = {atmosphereSetLayout, materialSetLayout, p.setLayout};
  const VkPushConstantRange range{VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(PushConstants)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = static_cast<uint32_t>(std::size(layouts));
  layoutInfo.pSetLayouts = layouts;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &p.layout), "vkCreatePipelineLayout");
  p.pipeline = createRayPipeline(device, dispatch, sortsRays ? (micromaps ? "path_trace_sorted_maps.rgen" : "path_trace_sorted.rgen") : (micromaps ? "path_trace_maps.rgen" : "path_trace.rgen"), p.layout);

  // The one program there is: rays are followed within it, nothing is called when they meet something.
  VkPhysicalDeviceRayTracingPipelinePropertiesKHR rays{};
  rays.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
  VkPhysicalDeviceProperties2 properties{};
  properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  properties.pNext = &rays;
  vkGetPhysicalDeviceProperties2(device.physical_device, &properties);
  p.table = createBuffer(std::max(rays.shaderGroupHandleSize, rays.shaderGroupBaseAlignment), VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, rays.shaderGroupBaseAlignment);
  check(dispatch.getRayTracingShaderGroupHandlesKHR(p.pipeline, 0, 1, rays.shaderGroupHandleSize, p.table.mapped), "vkGetRayTracingShaderGroupHandlesKHR");
  check(vmaFlushAllocation(allocator, p.table.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");

  const VkFormat formats[] = {kHdrFormat,    kMotionFormat, kTransparencyMaskFormat, kAlbedoFormat,
                              kAlbedoFormat, kNormalRoughnessFormat, kSunLightFormat, kDebugIdFormat};
  p.depth = createGraphicsPipeline(dev, {.vertexShader = "path_trace.vert", .fragmentShader = "path_depth.frag", .layout = sceneLayout, .colorFormats = formats, .depthFormat = kDepthFormat, .colorWriteMaskBits = 0});
}

void Renderer::Impl::destroyRayProgram() {
  if (rayProgram.pipeline == VK_NULL_HANDLE) {
    return;
  }
  vkDestroyPipeline(device.device, rayProgram.pipeline, nullptr);
  destroyPipeline(device.device, rayProgram.depth);
  vkDestroyPipelineLayout(device.device, rayProgram.layout, nullptr);
  vkDestroyDescriptorPool(device.device, rayProgram.pool, nullptr);
  vkDestroyDescriptorSetLayout(device.device, rayProgram.setLayout, nullptr);
  destroyBuffer(rayProgram.table);
  rayProgram = {};
}

// The scene's pictures as the pixel shader would write them, and left as it leaves them.
void Renderer::Impl::traceFirstSurfaces(VkCommandBuffer cmd, const VkRenderingInfo &sceneRendering, const PushConstants &push) {
  RayProgram &p = rayProgram;
  const std::array<const Image *, 5> targets{&hdr, &motion, &diffuseAlbedo, &specularAlbedo, &normalRoughness};
  std::array<VkImageView, 5> views{};
  std::ranges::transform(targets, views.begin(), &Image::view);
  if (views != p.views) { // new ones are made with the GPU at rest
    std::array<VkDescriptorImageInfo, 5> images{};
    std::array<VkWriteDescriptorSet, 5> writes{};
    for (uint32_t b = 0; b < writes.size(); ++b) {
      images[b] = {VK_NULL_HANDLE, views[b], VK_IMAGE_LAYOUT_GENERAL};
      writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      writes[b].dstSet = p.set;
      writes[b].dstBinding = b;
      writes[b].descriptorCount = 1;
      writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
      writes[b].pImageInfo = &images[b];
    }
    vkUpdateDescriptorSets(device.device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
    p.views = views;
  }
  constexpr VkPipelineStageFlags2 kRays = VK_PIPELINE_STAGE_2_RAY_TRACING_SHADER_BIT_KHR;
  for (const Image *target : targets) {
    transitionImage(cmd, {target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kRays, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
  }
  // What was made for the pixel shader before: the traced scene, tables, maps.
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_WRITE_BIT, kRays, VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT);
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet, p.set};
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, p.pipeline);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, p.layout, 0, static_cast<uint32_t>(std::size(sets)), sets, 0, nullptr);
  vkCmdPushConstants(cmd, p.layout, VK_SHADER_STAGE_RAYGEN_BIT_KHR, 0, sizeof(push), &push);
  const VkStridedDeviceAddressRegionKHR program{p.table.address, p.table.size, p.table.size}, none{};
  dispatch.cmdTraceRaysKHR(cmd, &program, &none, &none, &none, renderExtent.width, renderExtent.height, 1);
  memoryBarrier(cmd, kRays, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  for (const Image *target : targets) {
    transitionImage(cmd, {target->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kRays, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT});
  }

  // Depth, and the two attachments the paths leave at their clear values.
  VkRenderingAttachmentInfo attachments[8];
  std::copy_n(sceneRendering.pColorAttachments, 7, attachments);
  attachments[7] = attachments[0];
  for (const int written : {0, 1, 3, 4, 5, 7}) {
    attachments[written].imageView = VK_NULL_HANDLE;
  }
  VkRenderingInfo rendering = sceneRendering;
  rendering.colorAttachmentCount = static_cast<uint32_t>(std::size(attachments));
  rendering.pColorAttachments = attachments;
  vkCmdBeginRendering(cmd, &rendering);
  const VkViewport viewport{0.0f, 0.0f, float(renderExtent.width), float(renderExtent.height), 0.0f, 1.0f};
  const VkRect2D scissor{{0, 0}, renderExtent};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p.depth);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 2, sets, 0, nullptr);
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRendering(cmd);
}

} // namespace meridian
