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
    r.pathPipeline = createGraphicsPipeline(r.device.device, {.vertexShader = "path_trace.vert",
                                                              .fragmentShader = "path_trace.frag",
                                                              .layout = r.sceneLayout,
                                                              .colorFormats = formats,
                                                              .depthFormat = kDepthFormat,
                                                              .colorWriteMaskBits = 0xBBu});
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
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pathPipeline);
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
