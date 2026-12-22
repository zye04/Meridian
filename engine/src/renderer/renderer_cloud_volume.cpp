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
#include <utility>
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
// Must match kCloudAirBlock in cloud_volume.glsl.
constexpr uint32_t kAirBlock = 8;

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

// Into the moment's staging buffer; on a thread of its own.
void Renderer::Impl::readCloudMoment(CloudMoment &moment, int index) const {
  const CloudVolume volume = loadCloudVolume(cloudSeries[static_cast<size_t>(index)]);
  auto *bytes = static_cast<uint8_t *>(moment.staging.mapped);
  GpuCloudVolume head = cloudVolumeHead;
  const auto slot = static_cast<uint32_t>(&moment - cloudMoments.data());
  head.atlas = cloudVolumeFirstTexture + slot;
  head.wind = cloudVolumeFirstTexture + 3 + slot;
  head.peak = volume.peak;
  head.windPeak = volume.wind.peak;
  const auto next = static_cast<size_t>(index) + 1;
  head.interval = (next < cloudSeriesTimes.size() ? cloudSeriesTimes[next] : cloudSeriesLength) -
                  cloudSeriesTimes[static_cast<size_t>(index)];
  std::copy(volume.levels.begin(), volume.levels.end(), head.levels);
  std::memcpy(bytes, &head, sizeof(head));
  std::memcpy(bytes + sizeof(head), volume.index.data(), volume.index.size() * sizeof(uint32_t));
  // The bricks laid out as the texture's rows.
  uint8_t *texels = bytes + cloudBufferBytes;
  const uint32_t side = head.atlasBricks[0];
  const auto bricks = static_cast<uint32_t>(volume.samples.size() / kCloudBrickBytes);
  for (uint32_t b = 0; b < bricks; ++b) {
    const size_t x = size_t{b % side} * kCloudBrickSamples;
    const size_t y = size_t{b / side % side} * kCloudBrickSamples;
    const size_t z = size_t{b / (side * side)} * kCloudBrickSamples;
    const uint8_t *brick = volume.samples.data() + size_t{b} * kCloudBrickBytes;
    for (uint32_t k = 0; k < kCloudBrickSamples; ++k) {
      for (uint32_t j = 0; j < kCloudBrickSamples; ++j) {
        std::memcpy(texels + ((z + k) * cloudAtlas.height + y + j) * cloudAtlas.width + x,
                    brick + (k * kCloudBrickSamples + j) * size_t{kCloudBrickSamples},
                    kCloudBrickSamples);
      }
    }
  }
  std::copy(volume.wind.moves.begin(), volume.wind.moves.end(),
            texels + size_t{cloudAtlas.width} * cloudAtlas.height * cloudAtlas.depth);
}

// The moment `index`, loading if it wasn't there, in the place of the one that
// comes last counting from `now`: the one just past.
Renderer::Impl::CloudMoment &Renderer::Impl::cloudMoment(int index, int now) {
  auto found = std::find_if(cloudMoments.begin(), cloudMoments.end(),
                            [&](const CloudMoment &m) { return m.index == index; });
  if (found == cloudMoments.end()) {
    const int count = static_cast<int>(cloudSeries.size());
    found = std::max_element(cloudMoments.begin(), cloudMoments.end(),
                             [&](const CloudMoment &a, const CloudMoment &b) {
                               const auto ahead = [&](const CloudMoment &m) {
                                 return m.index < 0 ? count : (m.index - now + count) % count;
                               };
                               return ahead(a) < ahead(b);
                             });
    if (found->loading.valid()) {
      found->loading.wait();
    }
    found->index = index;
    CloudMoment &moment = *found;
    moment.loading = std::async(std::launch::async,
                                [this, &moment, index] { readCloudMoment(moment, index); });
  }
  return *found;
}

// Uploads what loaded, asks for what comes next, and tells the shaders which
// moments they are between.
void Renderer::Impl::placeClouds(double seconds) {
  const int count = static_cast<int>(cloudSeries.size());
  int now = 0;
  float phase = -1.0f;
  if (count > 1) {
    const auto at = static_cast<float>(std::fmod(std::max(seconds, 0.0), double{cloudSeriesLength}));
    now = static_cast<int>(std::upper_bound(cloudSeriesTimes.begin(), cloudSeriesTimes.end(), at) -
                           cloudSeriesTimes.begin()) - 1;
    const float from = cloudSeriesTimes[static_cast<size_t>(now)];
    const float to = now + 1 < count ? cloudSeriesTimes[static_cast<size_t>(now) + 1] : cloudSeriesLength;
    phase = std::clamp((at - from) / (to - from), 0.0f, 1.0f);
  }
  const auto drawable = [&](int index) -> CloudMoment & {
    CloudMoment &moment = cloudMoment(index, now);
    if (!moment.loading.valid()) {
      return moment;
    }
    moment.loading.get();
    check(vmaFlushAllocation(allocator, moment.staging.allocation, 0, VK_WHOLE_SIZE),
          "vmaFlushAllocation");
    submitNow([&](VkCommandBuffer cmd) {
      constexpr VkPipelineStageFlags2 kReaders =
          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
      const VkDeviceSize windAt =
          cloudBufferBytes + VkDeviceSize{cloudAtlas.width} * cloudAtlas.height * cloudAtlas.depth;
      const std::pair<const Image *, VkBufferImageCopy> copies[] = {
          {&moment.bricks, {cloudBufferBytes, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {}, cloudAtlas}},
          {&moment.wind,
           {windAt, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {},
            {std::max(cloudVolumeHead.windAcross, 1u), std::max(cloudVolumeHead.windAcross, 1u),
             std::max(cloudVolumeHead.windUp, 1u)}}}};
      for (const auto &[image, region] : copies) {
        transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kReaders, 0,
                              VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
        vkCmdCopyBufferToImage(cmd, moment.staging.buffer, image->image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT,
                              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                              VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
      }
      const VkBufferCopy head{0, 0, cloudBufferBytes};
      vkCmdCopyBuffer(cmd, moment.staging.buffer, moment.buffer.buffer, 1, &head);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
    });
    return moment;
  };
  clouds.volume = drawable(now).buffer.address;
  clouds.volumeNext = clouds.volume;
  clouds.volumePhase = phase;
  if (count > 1) {
    clouds.volumeNext = drawable((now + 1) % count).buffer.address;
    if (count > 2) {
      cloudMoment((now + 2) % count, now); // loads while these two are drawn
    }
  }
}

void Renderer::setGrownClouds(const std::filesystem::path &path) {
  Impl &r = *impl_;
  std::vector<std::filesystem::path> files{path};
  if (std::filesystem::is_directory(path)) {
    files.clear();
    for (const auto &entry : std::filesystem::directory_iterator(path)) {
      if (entry.path().extension() == ".clouds") {
        files.push_back(entry.path());
      }
    }
    std::sort(files.begin(), files.end());
  }
  if (files.empty()) {
    throw std::runtime_error("no .clouds files in " + path.string());
  }

  // What the whole series takes: every moment must fit the same textures.
  GpuCloudVolume gpu;
  std::vector<float> times;
  uint32_t bricks = 1;
  float bottom = 1e9f, top = 0.0f, size = 0.0f, shade = 0.0f;
  size_t entries = 0;
  uint32_t levels = 0;
  for (const std::filesystem::path &file : files) {
    const CloudVolume volume = loadCloudVolumeIndex(file);
    const uint32_t light = std::min<uint32_t>(1, static_cast<uint32_t>(volume.levels.size()) - 1);
    const CloudVolumeLevel &level = volume.levels[light];
    if (times.empty()) {
      gpu.lightLevel = light;
      gpu.lightAcross = level.across * kCloudBrickCells;
      gpu.lightCell = level.cell;
      gpu.lightCellUp = level.cellUp;
      gpu.windAcross = volume.wind.across;
      gpu.windUp = volume.wind.up;
      gpu.windCell = volume.wind.cell;
      gpu.windCellUp = volume.wind.cellUp;
      gpu.windFloor = volume.wind.floor;
      std::copy(volume.levels.begin(), volume.levels.end(), gpu.levels);
      entries = volume.index.size();
      size = volume.size();
      levels = static_cast<uint32_t>(volume.levels.size());
    } else if (volume.index.size() != entries || volume.wind.across != gpu.windAcross ||
               volume.wind.up != gpu.windUp || volume.levels.size() != levels ||
               !(volume.seconds > times.back())) {
      throw std::runtime_error("cloud series: " + file.string() + " doesn't follow the others");
    }
    uint32_t held = 0;
    for (const CloudVolumeLevel &l : volume.levels) {
      held += l.bricks;
    }
    bricks = std::max(bricks, held);
    bottom = std::min(bottom, volume.bottom());
    top = std::max(top, volume.top());
    shade += volume.shade / static_cast<float>(files.size());
    times.push_back(volume.seconds);
  }
  if (files.size() > 1 && gpu.windAcross == 0) {
    throw std::runtime_error("cloud series: its files hold no wind");
  }
  const float start = times.front();
  for (float &time : times) {
    time -= start;
  }

  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  constexpr uint32_t kTextures = 10; // bricks and wind of three moments, the light, the air
  if (r.cloudVolumeFirstTexture == 0) {
    if (r.textures.size() + kTextures > kMaxTextures) {
      throw std::runtime_error("texture table is full");
    }
    r.cloudVolumeFirstTexture = static_cast<uint32_t>(r.textures.size());
    r.textures.resize(r.textures.size() + kTextures);
  } else {
    r.destroyCloudVolume();
  }
  gpu.sunDepth = r.cloudVolumeFirstTexture + 6;
  gpu.sunScattered = gpu.sunDepth + 1;
  gpu.skyScattered = gpu.sunDepth + 2;
  gpu.air = gpu.sunDepth + 3;
  const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(std::cbrt(double(bricks)))),
                                   1u, kMaxAtlasBricks);
  gpu.atlasBricks[0] = gpu.atlasBricks[1] = side;
  gpu.atlasBricks[2] = (bricks + side * side - 1) / (side * side);
  if (gpu.atlasBricks[2] > kMaxAtlasBricks) {
    throw std::runtime_error("cloud volume: too many bricks for one texture");
  }
  // The light grid spans the heights that hold cloud at any time.
  const float ground = meanHeight(r.heightfield);
  gpu.ground = ground;
  gpu.bottom = std::max(bottom - gpu.lightCellUp, 0.0f);
  gpu.top = top + gpu.lightCellUp;
  gpu.lightUp = static_cast<uint32_t>(std::ceil((gpu.top - gpu.bottom) / gpu.lightCellUp));
  r.cloudVolumeHead = gpu;
  r.cloudAtlas = {side * kCloudBrickSamples, side * kCloudBrickSamples,
                  gpu.atlasBricks[2] * kCloudBrickSamples};
  // Image copies start at a multiple of 16 bytes.
  r.cloudBufferBytes = (sizeof(gpu) + entries * sizeof(uint32_t) + 15) / 16 * 16;
  r.cloudSeries = files;
  r.cloudSeriesTimes = times;
  // The last moment turns into the first over the time the others take.
  r.cloudSeriesLength = files.size() > 1 ? times.back() + times.back() / static_cast<float>(files.size() - 1) : 0.0f;
  const VkDeviceSize texels = VkDeviceSize{r.cloudAtlas.width} * r.cloudAtlas.height * r.cloudAtlas.depth;
  const VkExtent3D wind{std::max(gpu.windAcross, 1u), std::max(gpu.windAcross, 1u),
                        std::max(gpu.windUp, 1u)};
  constexpr VkImageUsageFlags kLoaded = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const size_t used = std::min(files.size(), r.cloudMoments.size());
  for (size_t i = 0; i < used; ++i) {
    Impl::CloudMoment &moment = r.cloudMoments[i];
    moment.bricks = r.createImage(VK_FORMAT_R8_UNORM, r.cloudAtlas, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.wind = r.createImage(VK_FORMAT_R8G8B8A8_SNORM, wind, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.buffer = r.createBuffer(r.cloudBufferBytes,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   0);
    moment.staging = r.createBuffer(
        r.cloudBufferBytes + texels + VkDeviceSize{wind.width} * wind.height * wind.depth * 4,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    std::memset(moment.staging.mapped, 0,
                r.cloudBufferBytes + texels + size_t{wind.width} * wind.height * wind.depth * 4);
    const uint32_t texture = r.cloudVolumeFirstTexture + static_cast<uint32_t>(i);
    r.writeTexture(texture, moment.bricks.view, r.linearSampler);
    r.writeTexture(texture + 3, moment.wind.view, r.textureSampler);
  }

  r.cloudLightExtent = {gpu.lightAcross, gpu.lightAcross, gpu.lightUp};
  for (size_t i = 0; i < r.cloudLight.size(); ++i) {
    const auto blocks = [](uint32_t cells) { return (cells + kAirBlock - 1) / kAirBlock; };
    const VkExtent3D extent = i < 6 ? r.cloudLightExtent
                                    : VkExtent3D{blocks(gpu.lightAcross), blocks(gpu.lightAcross),
                                                 blocks(gpu.lightUp)};
    r.cloudLight[i] =
        r.createImage(i == 6             ? VK_FORMAT_R8_UNORM
                      : i == 0 || i == 5 ? VK_FORMAT_R16_SFLOAT
                                         : VK_FORMAT_R16G16B16A16_SFLOAT,
                      extent,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
  }
  r.submitNow([&](VkCommandBuffer cmd) {
    for (const Image &image : r.cloudLight) {
      transitionImage(cmd, {image.image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0,
                            VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
      const VkClearColorValue zero{};
      const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(cmd, image.image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
    }
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  });
  constexpr uint32_t kRead[] = {0, 3, 4, 5}; // the sun depth, the filtered light, the air
  for (uint32_t i = 0; i < 4; ++i) {
    r.writeTexture(gpu.sunDepth + i, r.cloudLight[kRead[i]].view, r.textureSampler,
                   VK_IMAGE_LAYOUT_GENERAL);
  }

  VkDevice dev = r.device.device;
  constexpr uint32_t kBindings = 7;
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
    r.cloudLightAirPipeline = createComputePipeline(dev, "cloud_light_air.comp", r.cloudLightLayout);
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
  clouds.stratusBottom = clouds.cumulusBottom = ground + gpu.bottom;
  clouds.stratusTop = clouds.cumulusTop = ground + gpu.top;
  r.cloudVolumeSize = size;
  r.cloudVolumeShade = shade;
  r.cloudLightCount = 0;
  r.placeClouds(0.0);
  clouds.volumeLevels = levels;
  std::printf("Clouds: %.1f km block, %.0f-%.0f m, %zu moments over %.0f s, up to %u bricks "
              "(%.1f MB), light grid %u x %u x %u, over ground at %.1f m\n",
              size / 1000.0f, clouds.stratusBottom, clouds.cumulusTop, files.size(), r.cloudSeriesLength,
              bricks, double(texels) / 1e6, gpu.lightAcross, gpu.lightAcross, gpu.lightUp, ground);
}

void Renderer::Impl::destroyCloudVolume() {
  if (clouds.volumeLevels == 0) {
    return;
  }
  for (CloudMoment &moment : cloudMoments) {
    if (moment.loading.valid()) {
      moment.loading.wait();
    }
    if (moment.buffer.buffer != VK_NULL_HANDLE) {
      destroyImage(moment.bricks);
      destroyImage(moment.wind);
      destroyBuffer(moment.buffer);
      destroyBuffer(moment.staging);
    }
    moment = {};
  }
  for (Image &image : cloudLight) {
    destroyImage(image);
  }
  destroyPipeline(device.device, cloudLightPipeline);
  destroyPipeline(device.device, cloudLightFilterPipeline);
  destroyPipeline(device.device, cloudLightAirPipeline);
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
  // Once lit it stays so: moving clouds hold the count low, which isn't a start.
  cloudLightStarted = cloudLightCount > 0 && (cloudLightStarted || cloudLightCount >= kFirstLight);
  const bool starting = !cloudLightStarted;
  if (dot(sunDirection, cloudLightSun) < 0.9999995f) { // 0.06 degrees
    cloudLightCount = std::min(cloudLightCount, kMovedLightMemory);
    cloudLightSun = sunDirection;
  }
  const bool moving = clouds.volumePhase >= 0.0f;
  if (moving && !starting) {
    cloudLightCount = static_cast<uint32_t>(cloudSettings.lightMemory);
  } else if (cloudLightCount >= kLightMemory) {
    return; // settled: nothing changes until the sun moves
  }
  const uint32_t frames = moving ? static_cast<uint32_t>(cloudSettings.lightFrames) : kLightFrames;
  const VkDescriptorSet sets[] = {cloudLightSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLightLayout, 0, 2, sets, 0,
                          nullptr);
  const auto groups = [](uint32_t cells) { return (cells + kLightGroup - 1) / kLightGroup; };
  const auto dispatch = [&](VkPipeline pipeline, const CloudLightConstants &push, VkExtent3D cells) {
    vkCmdPushConstants(cmd, cloudLightLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
    vkCmdDispatch(cmd, groups(cells.width), groups(cells.height), groups(cells.depth));
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  };
  if (moving || cloudLightCount == 0) {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    dispatch(cloudLightAirPipeline, push, cloudLightExtent);
    push.pass = 1;
    const auto blocks = [](uint32_t cells) { return (cells + kAirBlock - 1) / kAirBlock; };
    dispatch(cloudLightAirPipeline, push,
             {blocks(cloudLightExtent.width), blocks(cloudLightExtent.height),
              blocks(cloudLightExtent.depth)});
  }
  for (uint32_t i = 0; i < (starting ? kFirstLightPasses : 1u); ++i) {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.pass = cloudLightPass++;
    push.share = starting ? 1 : frames;
    if (starting || cloudLightPass % frames == 0) {
      ++cloudLightCount;
    }
    // Later passes hold more bounces, so they count for more than an even mean.
    push.weight = 2.0f / static_cast<float>(cloudLightCount + (starting ? 1 : 2));
    dispatch(cloudLightPipeline, push, cloudLightExtent);
    dispatch(cloudLightFilterPipeline, push, cloudLightExtent);
  }
}

} // namespace meridian
