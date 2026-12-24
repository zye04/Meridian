#include "renderer_impl.h"
#include "pipeline_registry.h"

#include <basisu_enc.h>

#include <bit>
#include <cmath>
#include <functional>
#include <cstdio>
#include <cstring>
#include <stdexcept>

namespace meridian {
namespace {

// Each level box-filtered from the one above it; the image stays in GENERAL.
void buildMips3d(VkCommandBuffer cmd, VkImage image, uint32_t size, uint32_t levels) {
  for (uint32_t level = 1; level < levels; ++level) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT);
    const auto source = static_cast<int32_t>(size >> (level - 1));
    const auto destination = static_cast<int32_t>(size >> level);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level - 1, 0, 1};
    blit.srcOffsets[1] = {source, source, source};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
    blit.dstOffsets[1] = {destination, destination, destination};
    vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, image, VK_IMAGE_LAYOUT_GENERAL, 1,
                   &blit, VK_FILTER_LINEAR);
  }
}

constexpr uint32_t kCloudMarchBindings = 14;
constexpr uint32_t kFarClouds = 2; // cloudTargetExtent's, for their own picture

VkDescriptorType cloudMarchDescriptorType(uint32_t binding) {
  return binding == 0 || binding == 3 || binding == 4 || binding > 11
             ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER
             : VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
}

// The cloud march resolution: [0] a quarter of the screen, rounded up, [1] all of it,
// [2] too, for the far clouds.
VkExtent2D cloudTargetExtent(VkExtent2D screen, uint32_t resolution) {
  const uint32_t divisor = resolution == 0 ? 4 : 1;
  return {(screen.width + divisor - 1) / divisor, (screen.height + divisor - 1) / divisor};
}

} // namespace

void Renderer::Impl::createClouds() {
  const MemoryOwner owner("clouds");
  VkDevice dev = device.device;
  constexpr VkFormat kNoiseFormat = VK_FORMAT_R8G8B8A8_UNORM;
  constexpr VkImageUsageFlags kNoiseUsage =
      VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const auto baseLevels = static_cast<uint32_t>(std::bit_width(kBaseNoiseSize));
  const auto detailLevels = static_cast<uint32_t>(std::bit_width(kDetailNoiseSize));
  cloudBaseNoise = createImage(kNoiseFormat, {kBaseNoiseSize, kBaseNoiseSize, kBaseNoiseSize},
                               kNoiseUsage, VK_IMAGE_ASPECT_COLOR_BIT, baseLevels);
  cloudDetailNoise =
      createImage(kNoiseFormat, {kDetailNoiseSize, kDetailNoiseSize, kDetailNoiseSize},
                  kNoiseUsage, VK_IMAGE_ASPECT_COLOR_BIT, detailLevels);
  cloudEddyNoise = createImage(VK_FORMAT_R8G8B8A8_SNORM,
                               {kEddyNoiseSize, kEddyNoiseSize, kEddyNoiseSize},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
  cloudCurlNoise = createImage(VK_FORMAT_R16G16B16A16_SFLOAT, {kCurlNoiseSize, kCurlNoiseSize, 1},
                               VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                               VK_IMAGE_ASPECT_COLOR_BIT);
  weatherMap = createImage(kNoiseFormat, {kWeatherMapResolution, kWeatherMapResolution, 1},
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT);
  for (Image *image : {&cloudShadowRaw, &cloudShadowMap}) {
    *image = createImage(VK_FORMAT_R16G16B16A16_SFLOAT,
                         {kCloudShadowResolution, kCloudShadowResolution, 1},
                         VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                         VK_IMAGE_ASPECT_COLOR_BIT);
  }
  skyCapture = createImage(VK_FORMAT_R16G16B16A16_SFLOAT,
                           {kSkyCaptureResolution, kSkyCaptureResolution, 1},
                           VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                           VK_IMAGE_ASPECT_COLOR_BIT);

  const Image *volumes[] = {&cloudBaseNoise, &cloudDetailNoise};
  for (size_t i = 0; i < 2; ++i) {
    VkImageViewCreateInfo viewInfo{};
    viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    viewInfo.image = volumes[i]->image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_3D;
    viewInfo.format = kNoiseFormat;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    check(vkCreateImageView(dev, &viewInfo, nullptr, &cloudNoiseLevel0[i]), "vkCreateImageView");
  }

  // Must match cloud_noise.comp, weather_map.comp, cloud_shadow.comp and
  // cloud_shadow_blur.comp.
  constexpr uint32_t kCloudBindings = 7;
  VkDescriptorSetLayoutBinding bindings[kCloudBindings]{};
  for (uint32_t b = 0; b < kCloudBindings; ++b) {
    bindings[b] = {b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  VkDescriptorSetLayoutCreateInfo setLayoutInfo{};
  setLayoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  setLayoutInfo.bindingCount = kCloudBindings;
  setLayoutInfo.pBindings = bindings;
  check(vkCreateDescriptorSetLayout(dev, &setLayoutInfo, nullptr, &cloudSetLayout),
        "vkCreateDescriptorSetLayout");
  // The generator set, then a march and a star set per resolution and parity.
  const VkDescriptorPoolSize poolSizes[] = {{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kCloudBindings + 10 * 9},
                                            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 10 * 5}};
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = 11;
  poolInfo.poolSizeCount = 2;
  poolInfo.pPoolSizes = poolSizes;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &cloudPool), "vkCreateDescriptorPool");
  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = cloudPool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &cloudSetLayout;
  check(vkAllocateDescriptorSets(dev, &allocInfo, &cloudSet), "vkAllocateDescriptorSets");
  const VkDescriptorImageInfo storage[kCloudBindings] = {
      {VK_NULL_HANDLE, cloudNoiseLevel0[0], VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, cloudNoiseLevel0[1], VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, cloudCurlNoise.view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, weatherMap.view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, cloudShadowRaw.view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, cloudShadowMap.view, VK_IMAGE_LAYOUT_GENERAL},
      {VK_NULL_HANDLE, cloudEddyNoise.view, VK_IMAGE_LAYOUT_GENERAL}};
  VkWriteDescriptorSet writes[kCloudBindings]{};
  for (uint32_t b = 0; b < kCloudBindings; ++b) {
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = cloudSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[b].pImageInfo = &storage[b];
  }
  vkUpdateDescriptorSets(dev, kCloudBindings, writes, 0, nullptr);

  // Set 1 is the bindless table clouds.glsl reads; push constants carry the
  // scene buffer.
  const VkDescriptorSetLayout setLayouts[] = {cloudSetLayout, materialSetLayout};
  const VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = 2;
  layoutInfo.pSetLayouts = setLayouts;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &pushRange;
  check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &cloudLayout), "vkCreatePipelineLayout");
  weatherMapPipeline = createComputePipeline(dev, "weather_map.comp", cloudLayout);
  cloudShadowPipeline = createComputePipeline(dev, "cloud_shadow.comp", cloudLayout);
  cloudShadowBlurPipeline = createComputePipeline(dev, "cloud_shadow_blur.comp", cloudLayout);
  cloudShadePipeline = createComputePipeline(dev, "cloud_shade.comp", cloudLayout);
  VkPipeline noisePipeline = createComputePipeline(dev, "cloud_noise.comp", cloudLayout);

  submitNow([&](VkCommandBuffer cmd) {
    for (const Image *image : {&cloudBaseNoise, &cloudDetailNoise, &cloudEddyNoise, &cloudCurlNoise, &weatherMap,
                               &cloudShadowRaw, &cloudShadowMap, &skyCapture}) {
      transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    }
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, noisePipeline);
    const VkDescriptorSet sets[] = {cloudSet, materialSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLayout, 0, 2, sets, 0,
                            nullptr);
    vkCmdDispatch(cmd, kBaseNoiseSize / 4, kBaseNoiseSize / 4, kBaseNoiseSize / 4);
    buildMips3d(cmd, cloudBaseNoise.image, kBaseNoiseSize, baseLevels);
    buildMips3d(cmd, cloudDetailNoise.image, kDetailNoiseSize, detailLevels);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  });
  destroyPipeline(dev, noisePipeline);

  // Must match clouds_march.comp, clouds_resolve.comp and
  // clouds_composite.comp: scene depth, the march targets, the history to
  // read (color, depth) and to write, HDR and motion; and sky_capture.comp's
  // capture.
  VkDescriptorSetLayoutBinding marchBindings[kCloudMarchBindings]{};
  for (uint32_t b = 0; b < kCloudMarchBindings; ++b) {
    marchBindings[b] = {b, cloudMarchDescriptorType(b), 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  setLayoutInfo.bindingCount = kCloudMarchBindings;
  setLayoutInfo.pBindings = marchBindings;
  check(vkCreateDescriptorSetLayout(dev, &setLayoutInfo, nullptr, &cloudMarchSetLayout),
        "vkCreateDescriptorSetLayout");
  std::array<VkDescriptorSetLayout, 6> marchSetLayouts;
  marchSetLayouts.fill(cloudMarchSetLayout);
  allocInfo.descriptorSetCount = static_cast<uint32_t>(cloudMarchSets.size());
  allocInfo.pSetLayouts = marchSetLayouts.data();
  check(vkAllocateDescriptorSets(dev, &allocInfo, cloudMarchSets.data()),
        "vkAllocateDescriptorSets");
  allocInfo.descriptorSetCount = static_cast<uint32_t>(starSets.size());
  check(vkAllocateDescriptorSets(dev, &allocInfo, starSets.data()), "vkAllocateDescriptorSets");
  // Sets 0 and 1 as in the scene layout (atmosphere LUTs, bindless).
  const VkDescriptorSetLayout marchLayouts[] = {atmosphereSetLayout, materialSetLayout,
                                                cloudMarchSetLayout};
  const VkPushConstantRange marchPushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0,
                                           sizeof(CloudConstants)};
  layoutInfo.setLayoutCount = 3;
  layoutInfo.pSetLayouts = marchLayouts;
  layoutInfo.pPushConstantRanges = &marchPushRange;
  check(vkCreatePipelineLayout(dev, &layoutInfo, nullptr, &cloudMarchLayout),
        "vkCreatePipelineLayout");
  cloudPlanPipeline = createComputePipeline(dev, "clouds_plan.comp", cloudMarchLayout);
  cloudMarchPipeline = createComputePipeline(dev, "clouds_march.comp", cloudMarchLayout);
  cloudMarchGrownPipeline = createComputePipeline(dev, "clouds_march_grown.comp", cloudMarchLayout);
  cloudResolvePipeline = createComputePipeline(dev, "clouds_resolve.comp", cloudMarchLayout);
  cloudCompositePipeline = createComputePipeline(dev, "clouds_composite.comp", cloudMarchLayout);
  starsPipeline = createComputePipeline(dev, "stars.comp", cloudMarchLayout);
  cloudRaysPipeline = createComputePipeline(dev, "cloud_rays.comp", cloudMarchLayout);
  skyCapturePipeline = createComputePipeline(dev, "sky_capture.comp", cloudMarchLayout);
  skyCaptureGrownPipeline = createComputePipeline(dev, "sky_capture_grown.comp", cloudMarchLayout);
  createCloudTargets();

  if (textures.size() + 9 > kMaxTextures) {
    throw std::runtime_error("texture table is full");
  }
  const auto first = static_cast<uint32_t>(textures.size());
  textures.resize(textures.size() + 9);
  clouds.weatherMap = first;
  clouds.baseNoise = first + 1;
  clouds.detailNoise = first + 2;
  clouds.curlNoise = first + 3;
  clouds.shadowMap = first + 4;
  clouds.skyCapture = first + 5;
  clouds.eddyNoise = first + 6;
  clouds.shade = first + 7;
  writeTexture(clouds.shade, cloudShadowMap.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.shade + 1, cloudShadowRaw.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.eddyNoise, cloudEddyNoise.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.weatherMap, weatherMap.view, linearSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.baseNoise, cloudBaseNoise.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.detailNoise, cloudDetailNoise.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.curlNoise, cloudCurlNoise.view, textureSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.shadowMap, cloudShadowMap.view, linearSampler, VK_IMAGE_LAYOUT_GENERAL);
  writeTexture(clouds.skyCapture, skyCapture.view, linearSampler, VK_IMAGE_LAYOUT_GENERAL);
}

void Renderer::Impl::destroyClouds() {
  VkDevice dev = device.device;
  destroyPipeline(dev, skyCapturePipeline);
  destroyPipeline(dev, skyCaptureGrownPipeline);
  destroyPipeline(dev, cloudCompositePipeline);
  destroyPipeline(dev, starsPipeline);
  destroyPipeline(dev, cloudRaysPipeline);
  destroyPipeline(dev, cloudResolvePipeline);
  destroyPipeline(dev, cloudMarchPipeline);
  destroyPipeline(dev, cloudPlanPipeline);
  destroyPipeline(dev, cloudMarchGrownPipeline);
  vkDestroyPipelineLayout(dev, cloudMarchLayout, nullptr);
  vkDestroyDescriptorSetLayout(dev, cloudMarchSetLayout, nullptr);
  destroyPipeline(dev, cloudShadowBlurPipeline);
  destroyPipeline(dev, cloudShadowPipeline);
  destroyPipeline(dev, cloudShadePipeline);
  destroyPipeline(dev, weatherMapPipeline);
  vkDestroyPipelineLayout(dev, cloudLayout, nullptr);
  vkDestroyDescriptorPool(dev, cloudPool, nullptr);
  vkDestroyDescriptorSetLayout(dev, cloudSetLayout, nullptr);
  for (VkImageView view : cloudNoiseLevel0) {
    vkDestroyImageView(dev, view, nullptr);
  }
  for (Image *image : {&cloudBaseNoise, &cloudDetailNoise, &cloudEddyNoise, &cloudCurlNoise, &weatherMap,
                       &cloudShadowRaw, &cloudShadowMap, &skyCapture}) {
    destroyImage(*image);
  }
}

// Centered on the camera, snapped to whole texels so the map doesn't swim as
// the camera moves (computed in double: far from the origin, float would
// round the snap).
void Renderer::Impl::placeWeatherMap(Vec3 cameraPosition) {
  constexpr double kTexel = kWeatherMapSize / kWeatherMapResolution;
  const double x = std::floor(cameraPosition.x / kTexel) * kTexel - 0.5 * kWeatherMapSize;
  const double z = std::floor(cameraPosition.z / kTexel) * kTexel - 0.5 * kWeatherMapSize;
  clouds.mapOrigin[0] = static_cast<float>(x);
  clouds.mapOrigin[1] = static_cast<float>(z);
}

// Runs after a barrier that waits for the previous frame's reads (the map is
// shared by both frames in flight).
void Renderer::Impl::drawWeatherMap(VkCommandBuffer cmd, const FrameData &frame) {
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, weatherMapPipeline);
  const VkDescriptorSet sets[] = {cloudSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLayout, 0, 2, sets, 0,
                          nullptr);
  PushConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  vkCmdPushConstants(cmd, cloudLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, kWeatherMapResolution / 8, kWeatherMapResolution / 8, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// Orthographic along the sun (cloudShadowBasis), centered on the camera and
// snapped to whole texels in the sun's frame (in double, like the weather
// map). The grid moves with the clouds (cloudWindTravel): a texel keeps
// marching the same part of a cloud, so a shadow edge glides with the
// bilinear lookup instead of jumping a texel when it crosses a texel's
// centre. Off with the clouds.
void Renderer::Impl::placeCloudShadow(Vec3 cameraPosition, Vec3 sunDirection) {
  cloudFieldChanged = clouds.weatherCell != cloudFieldCell;
  cloudFieldCell = clouds.weatherCell;
  if (!cloudsEnabled) {
    clouds.shadowSize = 0.0f;
    return;
  }
  const SunBasis basis = cloudShadowBasis(sunDirection);
  constexpr double kTexel = kCloudShadowSize / kCloudShadowResolution;
  const double x = double{cameraPosition.x} - cloudWindTravel[0];
  const double z = double{cameraPosition.z} - cloudWindTravel[1];
  const Vec3 *axes[] = {&basis.right, &basis.up, &basis.forward};
  float *targets[] = {clouds.shadowRight, clouds.shadowUp, clouds.shadowForward};
  for (int i = 0; i < 3; ++i) {
    targets[i][0] = axes[i]->x;
    targets[i][1] = axes[i]->y;
    targets[i][2] = axes[i]->z;
  }
  clouds.shadowSize = static_cast<float>(kCloudShadowSize);
  // Half the rows per frame keep their texels' clouds only while the grid
  // stays put; a step of the grid shifts what every texel stands for.
  cloudShadowFullRefresh = !historyValid || cloudFieldChanged;
  for (int i = 0; i < 2; ++i) {
    const Vec3 &axis = i == 0 ? basis.right : basis.up;
    const double u = x * axis.x + double{cameraPosition.y} * axis.y + z * axis.z;
    const double snap = std::floor(u / kTexel);
    clouds.shadowCamera[i] = static_cast<float>(u - snap * kTexel);
    cloudShadowFullRefresh |= static_cast<int64_t>(snap) != cloudShadowSnap[i];
    cloudShadowSnap[i] = static_cast<int64_t>(snap);
  }
}

// After the weather map (the march reads it): the Beer shadow map, then its
// blur into the map the scene and the cloud march sample.
void Renderer::Impl::drawCloudShadow(VkCommandBuffer cmd, const FrameData &frame) {
  const VkDescriptorSet sets[] = {cloudSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLayout, 0, 2, sets, 0,
                          nullptr);
  PushConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  // Half the rows per frame once a full map exists and the grid kept still
  // (cloud_shadow.comp, placeCloudShadow).
  push.drawList = cloudShadowFullRefresh ? 0 : 1;
  push.value = effects.cloudFlatBase;
  vkCmdPushConstants(cmd, cloudLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  for (VkPipeline pipeline : {cloudShadowPipeline, cloudShadowBlurPipeline}) {
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    const uint32_t rows = pipeline == cloudShadowPipeline && !cloudShadowFullRefresh
                              ? kCloudShadowResolution / 2
                              : kCloudShadowResolution;
    vkCmdDispatch(cmd, kCloudShadowResolution / 8, rows / 8, 1);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  }
}

// After the cloud shadow map (the march reads it): one texel of every 2x2
// block of the sky capture, all of them when the history resets (first
// frame, swapchain rebuild) or the weather cell changed. Any march set serves: they share the capture
// binding.
void Renderer::Impl::drawSkyCapture(VkCommandBuffer cmd, const FrameData &frame) {
  // By the second, and half of it at a time: how long a pass takes is up to its longest ray, not to
  // how many there are, so few large ones cost less than many small ones.
  constexpr float kPasses = 24.0f; // a second
  skyCaptureDue += kPasses * cloudFrameSeconds;
  if (historyValid && !cloudFieldChanged && !sunJumped && skyCaptureDue < 1.0f) {
    return;
  }
  skyCaptureDue = std::fmod(skyCaptureDue, 1.0f);
  skyCaptureHalf ^= 1u;
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet, cloudMarchSets[0]};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudMarchLayout, 0, 3, sets, 0,
                          nullptr);
  CloudConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  const bool partial = historyValid && !cloudFieldChanged && !sunJumped;
  push.historyValid = partial ? 1 + skyCaptureHalf : 0;
  push.baseLight = effects.cloudBaseLight;
  push.flatBase = effects.cloudFlatBase;
  push.sunMarch = effects.cloudSunMarch ? 1u : 0u;
  push.forwardDiffuse = effects.cloudForwardDiffuse;
  push.skylight = cloudSettings.skylight;
  vkCmdPushConstants(cmd, cloudMarchLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
               clouds.grownLayers > 0 ? skyCaptureGrownPipeline : skyCapturePipeline);
  constexpr uint32_t kGroups = kSkyCaptureResolution / 8;
  vkCmdDispatch(cmd, partial ? kGroups / 2 : kGroups, kGroups, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// Called with the swapchain (the targets follow the render size) and once the
// march sets exist; the device is idle either way.
void Renderer::Impl::createCloudTargets() {
  const MemoryOwner owner("clouds");
  if (cloudMarchSets[0] == VK_NULL_HANDLE) {
    return;
  }
  constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  std::vector<const Image *> images;
  for (uint32_t r = 0; r < cloudColor.size(); ++r) {
    const VkExtent2D size = cloudTargetExtent(renderExtent, r);
    const VkExtent3D extent{size.width, size.height, 1};
    cloudColor[r] = createImage(kHdrFormat, extent, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
    cloudDepth[r] = createImage(VK_FORMAT_R32_SFLOAT, extent, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
    cloudBlocks[r] = createImage(VK_FORMAT_R32_UINT, extent, VK_IMAGE_USAGE_STORAGE_BIT, VK_IMAGE_ASPECT_COLOR_BIT);
    images.insert(images.end(), {&cloudColor[r], &cloudDepth[r], &cloudBlocks[r]});
    for (uint32_t i = 0; i < 2; ++i) {
      cloudHistory[r][i] = createImage(kHdrFormat, extent, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
      cloudHistoryDepth[r][i] =
          createImage(VK_FORMAT_R32_SFLOAT, extent, kUsage, VK_IMAGE_ASPECT_COLOR_BIT);
      images.insert(images.end(), {&cloudHistory[r][i], &cloudHistoryDepth[r][i]});
    }
  }
  for (Buffer *list : {&cloudMarchList, &cloudFarList}) {
    *list = createBuffer(16 + VkDeviceSize{4} * renderExtent.width * renderExtent.height,
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT |
                             VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                         0);
  }
  cloudFarFrame = 0;
  submitNow([&](VkCommandBuffer cmd) {
    for (const Image *image : images) {
      transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT});
    }
  });
  cloudHistoryResolution = 2;
  // Set r * 2 + i writes history i and reads the other one.
  for (uint32_t r = 0; r < cloudColor.size(); ++r) {
    for (uint32_t i = 0; i < 2; ++i) {
      VkDescriptorImageInfo infos[kCloudMarchBindings] = {
          {nearestSampler, depth.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
          {VK_NULL_HANDLE, cloudColor[r].view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, cloudDepth[r].view, VK_IMAGE_LAYOUT_GENERAL},
          {linearSampler, cloudHistory[r][1 - i].view, VK_IMAGE_LAYOUT_GENERAL},
          {nearestSampler, cloudHistoryDepth[r][1 - i].view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, cloudHistory[r][i].view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, cloudHistoryDepth[r][i].view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, hdr.view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, motion.view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, skyCapture.view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, transparencyMask.view, VK_IMAGE_LAYOUT_GENERAL},
          {VK_NULL_HANDLE, cloudBlocks[r].view, VK_IMAGE_LAYOUT_GENERAL},
          {linearSampler, cloudHistory[kFarClouds][i].view, VK_IMAGE_LAYOUT_GENERAL},
          {nearestSampler, cloudHistoryDepth[kFarClouds][i].view, VK_IMAGE_LAYOUT_GENERAL}};
      VkWriteDescriptorSet writes[kCloudMarchBindings]{};
      for (uint32_t b = 0; b < kCloudMarchBindings; ++b) {
        writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[b].dstSet = cloudMarchSets[r * 2 + i];
        writes[b].dstBinding = b;
        writes[b].descriptorCount = 1;
        writes[b].descriptorType = cloudMarchDescriptorType(b);
        writes[b].pImageInfo = &infos[b];
      }
      vkUpdateDescriptorSets(device.device, kCloudMarchBindings, writes, 0, nullptr);
      if (r == kFarClouds) {
        continue; // the stars go by the whole picture's
      }
      infos[7].imageView = output.view;
      for (VkWriteDescriptorSet &write : writes) {
        write.dstSet = starSets[r * 2 + i];
      }
      vkUpdateDescriptorSets(device.device, kCloudMarchBindings, writes, 0, nullptr);
    }
  }
}

void Renderer::Impl::destroyCloudTargets() {
  if (cloudMarchList.buffer != VK_NULL_HANDLE) {
    destroyBuffer(cloudMarchList);
    destroyBuffer(cloudFarList);
    cloudMarchList = {};
  }
  for (uint32_t r = 0; r < cloudColor.size(); ++r) {
    if (cloudColor[r].image != VK_NULL_HANDLE) {
      destroyImage(cloudColor[r]);
      destroyImage(cloudDepth[r]);
      destroyImage(cloudBlocks[r]);
      for (uint32_t i = 0; i < 2; ++i) {
        destroyImage(cloudHistory[r][i]);
        destroyImage(cloudHistoryDepth[r][i]);
      }
    }
  }
}

// Inside the local layer or within kCloudLayerMargin of it, the march runs
// at full resolution: clouds fill the view up close, where quarter
// resolution would blur them.
bool Renderer::Impl::cameraInCloudLayer(Vec3 cameraPosition) const {
  constexpr float kCloudLayerMargin = 250.0f;
  return cameraPosition.y > cameraCloudLayer[0] - kCloudLayerMargin &&
         cameraPosition.y < cameraCloudLayer[1] + kCloudLayerMargin;
}

// The layer that has a picture of its own: high clouds, the topmost, seen from far
// below. None: -1.
int Renderer::Impl::farCloudLayer(Vec3 cameraPosition) const {
  if (!cloudSettings.far || clouds.grownLayers == 0 || grownFamilies.empty()) {
    return -1;
  }
  const uint32_t top = clouds.grownLayers - 1;
  const GpuCloudLayer &layer = grownGpu.layers[top];
  if (layer.levels == 0 || grownFamilies[grownLayerFamily[top]].height != CloudHeight::High) {
    return -1;
  }
  // Farther to begin than to go on, or a flight along the edge would switch each frame.
  const bool had = cloudFarFrame + 1 == frameNumber;
  const float below = had ? 2000.0f : 2500.0f; // m
  return cameraPosition.y < layer.bottom - below ? static_cast<int>(top) : -1;
}

void Renderer::Impl::noteViewMoved(const Mat4 &view, Vec3 from, float pixelsPerRadian) {
  constexpr float kNearClouds = 1000.0f; // m
  float turned = 0.0f;
  for (int axis = 0; axis < 3; ++axis) {
    float off = 0.0f;
    for (int i = 0; i < 3; ++i) {
      const float d = view.m[i][axis] - previousView.m[i][axis];
      off += d * d;
    }
    turned = std::max(turned, std::sqrt(off));
  }
  cloudViewMoved[frameNumber % cloudViewMoved.size()] = pixelsPerRadian * (turned + length(from - previousCameraPosition) / kNearClouds);
}

uint32_t Renderer::Impl::cloudStillFor() const {
  constexpr float kMoved = 0.5f; // pixels, as kMovingTexels in clouds_resolve.comp
  float moved = 0.0f;
  uint32_t frames = 0;
  for (; frames < cloudViewMoved.size(); ++frames) {
    moved += cloudViewMoved[(frameNumber - frames) % cloudViewMoved.size()];
    if (moved > kMoved) {
      return frames;
    }
  }
  return ~0u;
}

// Lists the blocks whose turn it is, for the dispatch that marches them.
void Renderer::Impl::planClouds(VkCommandBuffer cmd, const CloudConstants &push, uint32_t r, VkBuffer list) {
  constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet, cloudMarchSets[r * 2 + frameNumber % 2]};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudMarchLayout, 0, 3, sets, 0, nullptr);
  vkCmdPushConstants(cmd, cloudMarchLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  constexpr std::array<uint32_t, 4> kNone{0, 1, 1, 0};
  memoryBarrier(cmd, kCompute | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
  vkCmdUpdateBuffer(cmd, list, 0, sizeof(kNone), kNone.data());
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kCompute,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
  const VkExtent2D size = cloudTargetExtent(renderExtent, r);
  const uint32_t plan = 8 * push.block;
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudPlanPipeline);
  vkCmdDispatch(cmd, (size.width + plan - 1) / plan, (size.height + plan - 1) / plan, 1);
}

// After the late scene pass, all compute: the march into this resolution's
// targets, the temporal resolve into its history, then the composite into
// HDR, motion and the transparency mask. Leaves depth in
// SHADER_READ_ONLY_OPTIMAL and HDR, motion and the mask in GENERAL.
void Renderer::Impl::drawClouds(VkCommandBuffer cmd, const FrameData &frame, Vec3 cameraPosition,
                                const PushConstants &scenePush,
                                const std::function<void(const char *)> &endPass) {
  constexpr VkPipelineStageFlags2 kCompute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  constexpr VkAccessFlags2 kStorage =
      VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  transitionImage(cmd, {depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                            VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, kCompute,
                        VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  for (VkImage target : {hdr.image, motion.image, transparencyMask.image}) {
    transitionImage(cmd, {target, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, kCompute, kStorage});
  }
  // The targets and histories are shared by both frames in flight: the
  // previous frame's resolve wrote the history this one reads, and its
  // passes read what this one overwrites.
  memoryBarrier(cmd, kCompute | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute,
                kStorage | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

  const uint32_t r = clouds.grownLayers > 0 || cameraInCloudLayer(cameraPosition) ? 1 : 0;
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet,
                                  cloudMarchSets[r * 2 + frameNumber % 2]};
  CloudConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  const int farLayer = farCloudLayer(cameraPosition);
  const bool hadFar = cloudFarFrame + 1 == frameNumber;
  // A new resolution starts its history over, as do layers that change pictures.
  push.historyValid = historyValid && r == cloudHistoryResolution && hadFar == (farLayer >= 0) ? 1 : 0;
  push.inLayer = r;
  push.outline = effects.cloudOutline;
  push.footprint = effects.cloudFootprint ? 1 : 0;
  push.baseLight = effects.cloudBaseLight;
  push.cirrusBreakup = effects.cloudCirrusBreakup;
  push.flatBase = effects.cloudFlatBase;
  push.sunMarch = effects.cloudSunMarch ? 1u : 0u;
  push.forwardDiffuse = effects.cloudForwardDiffuse;
  push.cirrusVeil = effects.cloudCirrusVeil;
  push.steps = static_cast<uint32_t>(cloudSettings.steps);
  push.skylight = cloudSettings.skylight;
  push.block = clouds.grownLayers > 0 ? std::bit_floor(static_cast<uint32_t>(cloudSettings.block)) : 1;
  constexpr uint64_t kSettled = 8; // frames
  if (push.block != cloudBlock) {
    cloudBlock = push.block;
    cloudBlockSince = frameNumber;
  }
  const bool settled = push.historyValid != 0 &&
                       frameNumber - std::max(cutFrame, cloudBlockSince) >= kSettled;
  // As many blocks as give each pixel its looks a second, not until every pixel has
  // been seen after a cut. A frame longer than kLongest gets no more than that one:
  // more to do because it was slow would make the next slower yet.
  constexpr float kLongest = 1.0f / 60.0f; // s
  push.share = clouds.grownLayers > 0 && settled
                   ? std::clamp(cloudSettings.looks * std::min(cloudFrameSeconds, kLongest) *
                                    static_cast<float>(push.block * push.block),
                                1.0f / 64.0f, 1.0f)
                   : 1.0f;
  cloudShares = std::fmod(cloudShares + double{push.share}, 8.0);
  push.shares = static_cast<float>(cloudShares);
  push.stillFor = cloudStillFor();
  push.restMost = clouds.grownLayers > 0 && settled ? static_cast<uint32_t>(std::clamp(cloudSettings.rest, 0, 3)) : 0;
  push.list = cloudMarchList.address;
  cloudHistoryResolution = r;
  // The far clouds' picture is made the same way, at its own pace.
  CloudConstants far = push;
  if (farLayer >= 0) {
    push.layers = ~(1u << farLayer);
    push.far = 2;
    far.layers = 1u << farLayer;
    far.far = 1;
    far.historyValid = historyValid && hadFar ? 1 : 0;
    cloudFarSince = far.historyValid != 0 ? cloudFarSince : frameNumber;
    cloudFarFrame = frameNumber;
    const bool seen = far.historyValid != 0 &&
                      frameNumber - std::max({cutFrame, cloudBlockSince, cloudFarSince}) >= kSettled;
    far.share = seen ? std::clamp(cloudSettings.farLooks * std::min(cloudFrameSeconds, kLongest) *
                                      static_cast<float>(far.block * far.block),
                                  1.0f / 64.0f, 1.0f)
                     : 1.0f;
    cloudFarShares = std::fmod(cloudFarShares + double{far.share}, 8.0);
    far.shares = static_cast<float>(cloudFarShares);
    far.restMost = seen ? static_cast<uint32_t>(std::clamp(cloudSettings.rest, 0, 3)) : 0;
    far.list = cloudFarList.address;
  }
  const VkDescriptorSet farSets[] = {atmosphereSet, materialSet,
                                     cloudMarchSets[kFarClouds * 2 + frameNumber % 2]};
  const auto use = [&](const VkDescriptorSet *which, const CloudConstants &constants) {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudMarchLayout, 0, 3, which, 0, nullptr);
    vkCmdPushConstants(cmd, cloudMarchLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(constants), &constants);
  };
  const VkExtent2D size = cloudTargetExtent(renderExtent, r);
  planClouds(cmd, push, r, cloudMarchList.buffer);
  if (farLayer >= 0) {
    planClouds(cmd, far, kFarClouds, cloudFarList.buffer);
  }
  memoryBarrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                kCompute | VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
  const VkPipeline march = clouds.grownLayers > 0 ? cloudMarchGrownPipeline : cloudMarchPipeline;
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, march);
  if (farLayer >= 0) {
    use(farSets, far);
    vkCmdDispatchIndirect(cmd, cloudFarList.buffer, 0);
  }
  use(sets, push);
  vkCmdDispatchIndirect(cmd, cloudMarchList.buffer, 0);
  const bool cut = pathsCut();
  if (cut) {
    // The paths' bounced rays, and those that remember light for the next frame,
    // fill the time the longest rays through the clouds take on their own.
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pathBouncePipeline);
    vkCmdDispatch(cmd, (renderExtent.width + 7) / 8, (renderExtent.height + 7) / 8, 1);
    updateRadianceCache(cmd, scenePush);
  }
  if (clouds.grownLayers > 0) { // so does the clouds' light
    workOnCloudLight(cmd, frame);
  }
  memoryBarrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, kStorage);
  endPass(cut ? "clouds + bounces" : "clouds");
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudResolvePipeline);
  if (farLayer >= 0) {
    use(farSets, far);
    vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
  }
  use(sets, push);
  vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
  memoryBarrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute,
                kStorage | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  endPass("cloud resolve");
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudCompositePipeline);
  vkCmdDispatch(cmd, (renderExtent.width + 7) / 8, (renderExtent.height + 7) / 8, 1);
  endPass("cloud composite");
  if (clouds.grownLayers > 0 && cloudSettings.raySteps > 0) {
    memoryBarrier(cmd, kCompute, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, kCompute, kStorage);
    push.steps = static_cast<uint32_t>(cloudSettings.raySteps);
    vkCmdPushConstants(cmd, cloudMarchLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudRaysPipeline);
    vkCmdDispatch(cmd, (renderExtent.width + 7) / 8, (renderExtent.height + 7) / 8, 1);
    endPass("cloud shadows in haze");
  }
}

// After the upscaler, while the sun is down.
void Renderer::Impl::drawStars(VkCommandBuffer cmd, const FrameData &frame) {
  const uint32_t r = std::min(cloudHistoryResolution, 1u);
  const VkDescriptorSet sets[] = {atmosphereSet, materialSet, starSets[r * 2 + frameNumber % 2]};
  CloudConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  push.inLayer = cloudsEnabled ? r : 2; // 2: no clouds
  push.far = cloudFarFrame == frameNumber ? 2 : 0;
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudMarchLayout, 0, 3, sets, 0,
                          nullptr);
  vkCmdPushConstants(cmd, cloudMarchLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, starsPipeline);
  vkCmdDispatch(cmd, (swapchain.extent.width + 7) / 8, (swapchain.extent.height + 7) / 8, 1);
}

void Renderer::dumpWeatherMap(const std::filesystem::path &path) {
  check(vkDeviceWaitIdle(impl_->device.device), "vkDeviceWaitIdle");
  constexpr uint32_t kSize = kWeatherMapResolution;
  Buffer readback = impl_->createBuffer(
      VkDeviceSize{kSize} * kSize * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
      VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  impl_->submitNow([&](VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {kSize, kSize, 1};
    vkCmdCopyImageToBuffer(cmd, impl_->weatherMap.image, VK_IMAGE_LAYOUT_GENERAL,
                           readback.buffer, 1, &region);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  });
  check(vmaInvalidateAllocation(impl_->allocator, readback.allocation, 0, VK_WHOLE_SIZE),
        "vmaInvalidateAllocation");
  basisu::image png(kSize, kSize);
  const auto *rgba = static_cast<const uint8_t *>(readback.mapped);
  for (uint32_t i = 0; i < kSize * kSize; ++i) {
    png.get_ptr()[i].set(rgba[i * 4], rgba[i * 4 + 1], rgba[i * 4 + 2], 255);
  }
  if (!basisu::save_png(path.string(), png)) {
    std::fprintf(stderr, "Weather map dump failed: %s\n", path.c_str());
  }
  impl_->destroyBuffer(readback);
  std::printf("Weather map: %u^2 texels, %.0f m from (%.1f, %.1f)\n", kSize, kWeatherMapSize,
              impl_->clouds.mapOrigin[0], impl_->clouds.mapOrigin[1]);
}

void Renderer::printAmbient() {
  check(vkDeviceWaitIdle(impl_->device.device), "vkDeviceWaitIdle");
  Buffer readback = impl_->createBuffer(
      sizeof(SkyIrradiance) + sizeof(ExposureState), VK_BUFFER_USAGE_TRANSFER_DST_BIT,
      VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  impl_->submitNow([&](VkCommandBuffer cmd) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkBufferCopy irradiance{0, 0, sizeof(SkyIrradiance)};
    vkCmdCopyBuffer(cmd, impl_->skyIrradianceBuffer.buffer, readback.buffer, 1, &irradiance);
    const VkBufferCopy exposure{0, sizeof(SkyIrradiance), sizeof(ExposureState)};
    vkCmdCopyBuffer(cmd, impl_->exposureBuffer.buffer, readback.buffer, 1, &exposure);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  });
  check(vmaInvalidateAllocation(impl_->allocator, readback.allocation, 0, VK_WHOLE_SIZE),
        "vmaInvalidateAllocation");
  SkyIrradiance sky;
  ExposureState state;
  std::memcpy(&sky, readback.mapped, sizeof(sky));
  std::memcpy(&state, static_cast<const char *>(readback.mapped) + sizeof(sky), sizeof(state));
  impl_->destroyBuffer(readback);
  std::printf("Exposure EV100 %.2f; sky irradiance (%.4f, %.4f, %.4f), clear sky (%.4f, %.4f, "
              "%.4f) x sun; open ground %.0f lux; light near by, red and blue against green: %.3f %.3f; a white card there %.0f cd/m2, colours times %.2f\n",
              state.ev100, sky.irradiance[0], sky.irradiance[1], sky.irradiance[2],
              sky.clearIrradiance[0], sky.clearIrradiance[1], sky.clearIrradiance[2],
              sky.openIlluminance, std::exp2(state.whiteRed), std::exp2(state.whiteBlue), state.card, state.chroma);
}

} // namespace meridian
