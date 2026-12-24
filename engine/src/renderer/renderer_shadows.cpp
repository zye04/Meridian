// Raster sun shadows: cascaded depth maps of the placed and hand-placed
// geometry, rendered through the cluster cull chain from the sun and cached
// until the camera leaves a cascade's window, the sun moves or the geometry
// changes. See docs/history/designs/2026-11-20-raster-sun-shadows-design.md.
#include "renderer_impl.h"
#include "pipeline_registry.h"

#include <cmath>
#include <cstring>

namespace meridian {
namespace {

// Reverse depth: a negative slope bias pushes the casters away from the sun.
constexpr float kShadowDepthBiasConstant = 0.0f;
constexpr float kShadowDepthBiasSlope = -1.5f;

DVec3 toDouble(Vec3 v) { return {v.x, v.y, v.z}; }

void toFloat3(float out[3], DVec3 v) {
  out[0] = static_cast<float>(v.x);
  out[1] = static_cast<float>(v.y);
  out[2] = static_cast<float>(v.z);
}

} // namespace

void Renderer::setShadowMode(ShadowMode mode) { impl_->shadowMode = mode; }

void Renderer::setRayTracing(bool enabled) {
  if (!impl_->instances.empty() || impl_->placedCount > 0) {
    throw std::runtime_error("setRayTracing must come before addInstance and setPlacement");
  }
  impl_->rayTracing = enabled;
}

void Renderer::setShadowRefresh(bool refresh) { impl_->shadowRefresh = refresh; }

void Renderer::setShadowScroll(bool scroll) {
  impl_->shadowScroll = scroll;
  // The windows' depth boxes differ between the modes.
  impl_->shadowStale = true;
  if (scroll && impl_->shadowScratch.image == VK_NULL_HANDLE) {
    impl_->shadowScratch = impl_->createImage(
        VK_FORMAT_D32_SFLOAT, {kShadowMapSize, kShadowMapSize, 1},
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
        VK_IMAGE_ASPECT_DEPTH_BIT);
  }
}

uint32_t Renderer::sunShadowRenderCount() const { return impl_->shadowRenderCount; }

uint32_t Renderer::sunShadowStripCount() const { return impl_->shadowStripCount; }

float Renderer::sunShadowMaxMs() const { return impl_->shadowMaxMs; }

void Renderer::setCascadeLadder(bool ladder) {
  if (ladder && kLadderCascades.count > kShadowCascades) {
    throw std::runtime_error("--cascade-ladder needs kShadowCascades >= 8");
  }
  impl_->cascadeLayout = ladder ? kLadderCascades : kQuadCascades;
  impl_->createShadowMaps();
  impl_->shadowStale = true;
  impl_->shadowRendered.fill(false);
}

// A map for every cascade of the layout that has none yet (the ladder's
// extra three only once it is turned on: 48 MiB).
void Renderer::Impl::createShadowMaps() {
  const MemoryOwner owner("raster: shadows");
  for (uint32_t i = 0; i < cascadeLayout.count; ++i) {
    if (shadowMaps[i].image != VK_NULL_HANDLE) {
      continue;
    }
    if (textures.size() + 1 > kMaxTextures) {
      throw std::runtime_error("texture table is full");
    }
    shadowMaps[i] = createImage(VK_FORMAT_D32_SFLOAT, {kShadowMapSize, kShadowMapSize, 1},
                                VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                    VK_IMAGE_USAGE_SAMPLED_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                VK_IMAGE_ASPECT_DEPTH_BIT);
    shadowTextures[i] = static_cast<uint32_t>(textures.size());
    textures.emplace_back();
    writeTexture(shadowTextures[i], shadowMaps[i].view, shadowSampler,
                 VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
}

void Renderer::Impl::createSunShadows() {
  VkDevice dev = device.device;
  createShadowMaps();
  for (auto &slot : shadowScenes) {
    for (Buffer &buffer : slot) {
      buffer = createBuffer(sizeof(SceneData),
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                            VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT |
                                VMA_ALLOCATION_CREATE_MAPPED_BIT);
    }
  }
  shadowCounters = createBuffer(
      sizeof(DrawCounters),
      VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
          VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
          VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      0);
  shadowDrawLists = createBuffer(VkDeviceSize{kDrawBuckets} * kMaxDrawnClusters * 2 *
                                     sizeof(uint32_t),
                                 VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                     VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                 0);
  PipelineDesc desc{.meshShader = "shadow.mesh",
                    .layout = sceneLayout,
                    .depthFormat = kDepthFormat,
                    .dynamicDepthBias = true};
  shadowPipeline = createGraphicsPipeline(dev, desc);
  desc.fragmentShader = "shadow_masked.frag";
  shadowMaskedPipeline = createGraphicsPipeline(dev, desc);
  desc.meshShader = "voxel.mesh";
  desc.fragmentShader = "voxel_shadow.frag";
  farShadowCasterPipeline = createGraphicsPipeline(dev, desc);
  desc.meshShader = "voxel_instance.mesh";
  desc.fragmentShader = nullptr;
  voxelShadowCasterPipeline = createGraphicsPipeline(dev, desc);
}

void Renderer::Impl::destroySunShadows() {
  VkDevice dev = device.device;
  destroyPipeline(dev, voxelShadowCasterPipeline);
  destroyPipeline(dev, farShadowCasterPipeline);
  destroyPipeline(dev, shadowMaskedPipeline);
  destroyPipeline(dev, shadowPipeline);
  destroyBuffer(shadowDrawLists);
  destroyBuffer(shadowCounters);
  for (auto &slot : shadowScenes) {
    for (Buffer &buffer : slot) {
      destroyBuffer(buffer);
    }
  }
  for (Image &image : shadowMaps) {
    if (image.image != VK_NULL_HANDLE) {
      destroyImage(image);
    }
  }
  if (shadowScratch.image != VK_NULL_HANDLE) {
    destroyImage(shadowScratch);
  }
}

// Every cascade that needs it is rendered this frame, so each one always
// covers the camera.
void Renderer::Impl::planSunShadows(SceneData &scene, uint32_t frameSlot, Vec3 camera,
                                    Vec3 sunDirection) {
  shadowPlanned.fill(false);
  if (shadowMode == ShadowMode::Rt && !rayTracing) {
    throw std::runtime_error("ShadowMode::Rt needs setRayTracing(true)");
  }
  scene.shadowMode = shadowMode == ShadowMode::Rt ? 1 : 0;
  if (shadowMode == ShadowMode::Rt) {
    shadowRendered.fill(false);
    // crown.glsl crownFootprintWeight reads cascade 0's texel per meter of
    // radius and the ratio to cascade 1 in every mode (--voxel-leaf-ambient
    // crown); valid stays 0.
    scene.sunShadows.cascades[0].radius = static_cast<float>(cascadeRadius(0, cascadeLayout));
    scene.sunShadows.cascades[1].radius = static_cast<float>(cascadeRadius(1, cascadeLayout));
    scene.sunShadows.cascades[0].texel =
        static_cast<float>(2.0 * cascadeHalfSize(0, cascadeLayout) / kShadowMapSize);
    return;
  }
  const bool sunMoved = sunDirection.x != shadowSun.x || sunDirection.y != shadowSun.y ||
                        sunDirection.z != shadowSun.z;
  const bool full = shadowStale || sunMoved;
  shadowSun = sunDirection;
  shadowStale = false;
  shadowBasis = lightBasis(sunDirection);
  const DVec3 eye = toDouble(camera);
  GpuSunShadows &out = scene.sunShadows;
  toFloat3(out.u, shadowBasis.u);
  toFloat3(out.v, shadowBasis.v);
  toFloat3(out.d, shadowBasis.d);
  const CascadeLayout &layout = cascadeLayout;
  for (uint32_t i = layout.count; i < kShadowCascades; ++i) {
    out.cascades[i].valid = 0;
    shadowPlanned[i] = false;
  }
  for (uint32_t i = 0; i < layout.count; ++i) {
    // None before placement; never a far-cells cascade.
    const bool scrolling = shadowScroll && !castsFarCells(i, layout) && placedCount > 0;
    bool recenter = full || !shadowRendered[i];
    CascadeScroll scroll;
    if (!recenter && scrolling) {
      scroll = cascadeScroll(i, shadowWindows[i], shadowBasis, eye, shadowCasterTop,
                             sunDirection, layout);
      recenter = scroll.full;
    } else if (!recenter) {
      recenter = needsRecenter(i, shadowWindows[i], shadowBasis, eye, layout);
    }
    const bool scrolls = !recenter && (scroll.du != 0 || scroll.dv != 0);
    shadowStrips[i] = 0;
    // --shadow-refresh re-renders every cascade in its current window.
    if (recenter || scrolls || shadowRefresh) {
      if (recenter) {
        shadowWindows[i] =
            cascadeWindow(i, shadowBasis, eye, shadowCasterTop, sunDirection, layout);
        if (scrolling) {
          widenDepth(shadowWindows[i]);
        }
      } else if (scrolls && !shadowRefresh) {
        shadowWindows[i] = scrolledWindow(shadowWindows[i], shadowBasis, scroll);
        shadowShift[i] = {scroll.du, scroll.dv};
        // The texels that enter: a column for du and a row for dv (without
        // the column), counted from the map's -u, -v corner.
        const int32_t size = static_cast<int32_t>(kShadowMapSize);
        const auto span = [size](int32_t shift) {
          return shift > 0 ? std::pair{size - shift, size} : std::pair{0, -shift};
        };
        int32_t x0 = 0, x1 = size;
        if (scroll.du != 0) {
          const auto [a, b] = span(scroll.du);
          shadowStripAreas[i][shadowStrips[i]++] = {
              {a, 0}, {static_cast<uint32_t>(b - a), kShadowMapSize}};
          x0 = scroll.du > 0 ? 0 : b;
          x1 = scroll.du > 0 ? a : size;
        }
        if (scroll.dv != 0) {
          const auto [a, b] = span(scroll.dv);
          shadowStripAreas[i][shadowStrips[i]++] = {
              {x0, a}, {static_cast<uint32_t>(x1 - x0), static_cast<uint32_t>(b - a)}};
        }
      } else if (scrolls) {
        shadowWindows[i] = scrolledWindow(shadowWindows[i], shadowBasis, scroll);
      }
      shadowRendered[i] = true;
      shadowPlanned[i] = true;
      if (shadowStrips[i] > 0) {
        shadowStripCount += shadowStrips[i];
      } else {
        ++shadowRenderCount;
      }
    }
    for (uint32_t r = 0; shadowPlanned[i] && r < std::max(shadowStrips[i], 1u); ++r) {
      const CascadeWindow &window = shadowWindows[i];
      SceneData copy = scene;
      copy.cameraPosition = {static_cast<float>(window.center.x),
                             static_cast<float>(window.center.y),
                             static_cast<float>(window.center.z)};
      auto planes = cascadePlanes(window, shadowBasis);
      if (shadowStrips[i] > 0) {
        // Cull to the strip, a texel wider each side (the scissor clips).
        const VkRect2D &area = shadowStripAreas[i][r];
        const double t = window.texel, h = window.halfSize;
        planes[0][3] = static_cast<float>(h - (area.offset.x - 1) * t);
        planes[1][3] = static_cast<float>((area.offset.x + area.extent.width + 1) * t - h);
        planes[2][3] = static_cast<float>(h - (area.offset.y - 1) * t);
        planes[3][3] = static_cast<float>((area.offset.y + area.extent.height + 1) * t - h);
      }
      for (size_t p = 0; p < 6; ++p) {
        std::copy(planes[p].begin(), planes[p].end(), copy.frustumPlanes[p]);
      }
      copy.viewProjection = cascadeProjection(window, shadowBasis);
      copy.drawLists = shadowDrawLists.address;
      // voxel_instance.mesh reads its quad count from the cascade's counters.
      copy.drawCounters = shadowCounters.address;
      copy.shadowView = 1;
      copy.shadowFarCells = castsFarCells(i, layout) ? 1 : 0;
      copy.orthoPixelsPerMeter = static_cast<float>(1.0 / window.texel);
      // One texel of caster error in every cascade: at 0.25 in cascades 0-1
      // their casters outnumbered the texels several times over and overflowed
      // the cull lists, and the shadows matched the ray-traced truth no better
      // (decisions.md "Caster LOD of one texel in every cascade").
      copy.lodErrorPixels = 1.0f;
      copy.shadowDrawMargin =
          static_cast<float>(0.5 * (cascadeHalfSize(i, layout) - cascadeRadius(i, layout)) *
                             std::sqrt(3.0));
      // A scrolling cascade's kept texels must not depend on where they were
      // rendered from, so its draw-distance casters are chosen by size, not
      // distance (scrollCasterRadius).
      copy.shadowCasterRadius = scrolling ? static_cast<float>(scrollCasterRadius(i, layout)) : 0.0f;
      Buffer &buffer = shadowScenes[frameSlot][2 * i + r];
      std::memcpy(buffer.mapped, &copy, sizeof(copy));
      check(vmaFlushAllocation(allocator, buffer.allocation, 0, VK_WHOLE_SIZE),
            "vmaFlushAllocation");
    }
    const CascadeWindow &window = shadowWindows[i];
    GpuSunShadowCascade &cascade = out.cascades[i];
    toFloat3(cascade.origin, window.center - eye);
    cascade.halfSize = static_cast<float>(window.halfSize);
    cascade.texel = static_cast<float>(window.texel);
    cascade.depthNear = static_cast<float>(window.depthNear);
    cascade.depthFar = static_cast<float>(window.depthFar);
    cascade.texture = shadowTextures[i];
    cascade.radius = static_cast<float>(cascadeRadius(i, layout));
    cascade.valid = 1;
  }
}

void Renderer::Impl::recordSunShadows(VkCommandBuffer cmd, const FrameData &frame) {
  const uint32_t frameSlot = static_cast<uint32_t>(&frame - frames.data());
  const VkExtent2D extent{kShadowMapSize, kShadowMapSize};
  VkViewport viewport{};
  viewport.width = viewport.height = static_cast<float>(kShadowMapSize);
  viewport.maxDepth = 1.0f;
  const VkRect2D whole{{0, 0}, extent};
  for (uint32_t i = 0; i < kShadowCascades; ++i) {
    if (!shadowPlanned[i]) {
      continue;
    }
    const bool strips = shadowStrips[i] > 0;
    if (strips) {
      shiftShadowMap(cmd, i);
    }
    for (uint32_t r = 0; r < std::max(shadowStrips[i], 1u); ++r) {
      const VkRect2D scissor = strips ? shadowStripAreas[i][r] : whole;
      const Buffer &sceneBuffer = shadowScenes[frameSlot][2 * i + r];
      resetDrawCounters(cmd, shadowCounters);
      const ShadowCull cull{sceneBuffer.address, &shadowCounters};
      cullCells(cmd, frame, 1, &cull);
      cullInstances(cmd, frame, 1, &cull);
      traverseClusters(cmd, frame, 1, &cull);
      cullClusters(cmd, frame, 1, &cull);
      expandVoxelBricks(cmd, frame, 1, &cull);
      readBackCounters(cmd, frame, shadowCounters, 1 + i + r * kShadowCascades);

      if (!strips) {
        // Contents are cleared, so the old layout is discarded; earlier frames'
        // reads of the map finish first.
        transitionImage(cmd, {shadowMaps[i].image, VK_IMAGE_ASPECT_DEPTH_BIT,
                              VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, 0,
                              VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                  VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT});
      }
      VkRenderingAttachmentInfo depthAttachment{};
      depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
      depthAttachment.imageView = shadowMaps[i].view;
      depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
      // Clears the render area only: the whole map, or a strip, whose texels
      // still hold the depths from before the shift.
      depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
      depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
      depthAttachment.clearValue.depthStencil = {0.0f, 0};
      VkRenderingInfo rendering{};
      rendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
      rendering.renderArea = scissor;
      rendering.layerCount = 1;
      rendering.pDepthAttachment = &depthAttachment;
      vkCmdBeginRendering(cmd, &rendering);
      const VkDescriptorSet sets[] = {atmosphereSet, materialSet};
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sceneLayout, 0, 2, sets, 0,
                              nullptr);
      vkCmdSetViewport(cmd, 0, 1, &viewport);
      vkCmdSetScissor(cmd, 0, 1, &scissor);
      vkCmdSetDepthBias(cmd, kShadowDepthBiasConstant, 0.0f, kShadowDepthBiasSlope);
      for (uint32_t bucket = 0; bucket < kDrawBuckets; ++bucket) {
        PushConstants push;
        push.sceneBuffer = sceneBuffer.address;
        push.drawList = bucket;
        vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
        bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          bucket >= 2 ? shadowMaskedPipeline : shadowPipeline);
        dispatch.cmdDrawMeshTasksIndirectEXT(
            cmd, shadowCounters.buffer,
            offsetof(DrawCounters, meshTasks) + bucket * sizeof(DrawCounters::meshTasks[0][0]), 1,
            sizeof(DrawCounters::meshTasks[0][0]));
      }
      if (raster.voxelInstances.buffer != VK_NULL_HANDLE) {
        // The voxel clusters' quads, facing the sun (list 2: phase 1's).
        PushConstants push;
        push.sceneBuffer = sceneBuffer.address;
        push.drawList = 2;
        vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
        bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, voxelShadowCasterPipeline);
        dispatch.cmdDrawMeshTasksIndirectEXT(
            cmd, shadowCounters.buffer,
            offsetof(DrawCounters, voxelTasks) + 2 * sizeof(DrawCounters::voxelTasks[0][0]), 1,
            sizeof(DrawCounters::voxelTasks[0][0]));
      }
      if (castsFarCells(i, cascadeLayout) && farFieldInfo.buffer != VK_NULL_HANDLE) {
        // The far-cell cascades' trees cast as their far cells' voxels.
        PushConstants push;
        push.sceneBuffer = sceneBuffer.address;
        vkCmdPushConstants(cmd, sceneLayout, kScenePushStages, 0, sizeof(push), &push);
        bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, farShadowCasterPipeline);
        dispatch.cmdDrawMeshTasksIndirectEXT(cmd, shadowCounters.buffer,
                                             offsetof(DrawCounters, farTasks), 1,
                                             sizeof(DrawCounters::farTasks));
      }
      vkCmdEndRendering(cmd);
      // The voxel quad list is scratch shared with the next render and the
      // main view, whose culls rewrite it.
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
      if (r + 1 < shadowStrips[i]) {
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT,
                      VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
      }
    }
    transitionImage(cmd, {shadowMaps[i].image, VK_IMAGE_ASPECT_DEPTH_BIT,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  }
}

// Moves cascade i's kept texels by -shadowShift through the scratch image
// (a copy may not overlap itself) and leaves the map ready to draw into.
void Renderer::Impl::shiftShadowMap(VkCommandBuffer cmd, uint32_t i) {
  const VkImage map = shadowMaps[i].image;
  const VkImage scratch = shadowScratch.image;
  const VkOffset2D shift = shadowShift[i];
  const VkPipelineStageFlags2 reads =
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  transitionImage(cmd, {map, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, reads, 0,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT});
  transitionImage(cmd, {scratch, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1};
  region.dstSubresource = region.srcSubresource;
  region.srcOffset = {std::max(shift.x, 0), std::max(shift.y, 0), 0};
  region.dstOffset = {std::max(-shift.x, 0), std::max(-shift.y, 0), 0};
  region.extent = {kShadowMapSize - static_cast<uint32_t>(std::abs(shift.x)),
                   kShadowMapSize - static_cast<uint32_t>(std::abs(shift.y)), 1};
  vkCmdCopyImage(cmd, map, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scratch,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  transitionImage(cmd, {scratch, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                        VK_ACCESS_2_TRANSFER_READ_BIT});
  transitionImage(cmd, {map, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                        VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
  region.srcOffset = region.dstOffset;
  vkCmdCopyImage(cmd, scratch, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, map,
                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  transitionImage(cmd, {map, VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                        VK_ACCESS_2_TRANSFER_WRITE_BIT,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT});
}

} // namespace meridian
