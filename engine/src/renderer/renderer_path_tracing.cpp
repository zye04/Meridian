// The real-time path tracer: path_trace.frag in place of the raster scene
// passes. It writes the same attachments and depth, so everything after the
// scene (clouds, the upscaler, exposure, debug views) is shared.
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <algorithm>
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
    // Attachment 2, the transparency mask, and 6, the raster sun light, keep
    // their clear values.
    const VkFormat formats[] = {kHdrFormat,    kMotionFormat, kTransparencyMaskFormat,
                                kAlbedoFormat, kAlbedoFormat, kNormalRoughnessFormat,
                                kSunLightFormat, kDebugIdFormat};
    for (const auto &[pipeline, shader] : {std::pair{&r.pathPipeline, r.micromaps ? "path_trace_maps.frag" : "path_trace.frag"},
                                           std::pair{&r.pathFirstPipeline, r.micromaps ? "path_trace_first_maps.frag" : "path_trace_first.frag"}}) {
      *pipeline = createGraphicsPipeline(r.device.device, {.vertexShader = "path_trace.vert",
                                                           .fragmentShader = shader,
                                                           .layout = r.sceneLayout,
                                                           .colorFormats = formats,
                                                           .depthFormat = kDepthFormat,
                                                           .colorWriteMaskBits = 0xBBu});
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
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(scenePush), &scenePush);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, radianceUpdatePipeline);
  const auto groups = [](uint32_t pixels) {
    return (pixels + 8 * kRadianceBlock - 1) / (8 * kRadianceBlock);
  };
  vkCmdDispatch(cmd, groups(renderExtent.width), groups(renderExtent.height), 1);
}

void Renderer::Impl::drawPathTraced(VkCommandBuffer cmd, const VkRenderingInfo &sceneRendering,
                                    const PushConstants &scenePush) {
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
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pathsCut() ? pathFirstPipeline : pathPipeline);
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 2, sets, 0,
                          nullptr);
  // path_trace.frag unpacks these.
  PushConstants push = scenePush;
  push.drawList = pathBounces | pathSamples << 8;
  push.value = pathCap;
  vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRendering(cmd);
}

} // namespace meridian
