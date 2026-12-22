// Clouds grown ahead of time (cloud_volume.h) on the GPU: their bricks in one
// 3D texture, the index in a buffer, and the light inside them in a grid that
// cloud_light.comp keeps refining (cloud_volume.glsl reads them all).
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <algorithm>
#include <chrono>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numbers>
#include <stdexcept>
#include <string>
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
constexpr uint32_t kJoinedLight = 64; // for one that comes while others are drawn
constexpr uint32_t kLightMemory = 512;
constexpr uint32_t kMovedLightMemory = 128;
// Frames a pass over the whole grid is spread over, after the first ones.
constexpr uint32_t kLightFrames = 8;
constexpr uint32_t kLightGroup = 4;
// Must match kCloudAirBlock in cloud_volume.glsl.
constexpr uint32_t kAirBlock = 8;
constexpr uint32_t kLightBindings = 7;
constexpr uint32_t kCloudUploads = 32; // parts, one a frame
// Of the way light goes in the thickest cloud of a series, as much as a cell of its
// light may span.
constexpr float kThinLightCell = 0.4f;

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
void Renderer::Impl::readCloudMoment(const GrownSeries &series, CloudMoment &moment, int index) {
  CloudVolume volume = loadCloudVolume(series.files[static_cast<size_t>(index)]);
  markWindTurbulence(volume.wind);
  auto *bytes = static_cast<uint8_t *>(moment.staging.mapped);
  GpuCloudVolume head = series.head;
  const auto slot = static_cast<uint32_t>(&moment - series.moments.data());
  head.atlas = series.firstTexture + slot;
  head.wind = series.firstTexture + 3 + slot;
  head.peak = volume.peak;
  head.windPeak = volume.wind.peak;
  const auto next = static_cast<size_t>(index) + 1;
  // The last dissolves into the first in place: no wind leads from one to the other.
  head.interval = next < series.times.size()
                      ? series.times[next] - series.times[static_cast<size_t>(index)]
                      : 0.0f;
  std::copy(volume.levels.begin(), volume.levels.end(), head.levels);
  std::memcpy(bytes, &head, sizeof(head));
  std::memcpy(bytes + sizeof(head), volume.index.data(), volume.index.size() * sizeof(uint32_t));
  // The bricks laid out as the texture's rows.
  uint8_t *texels = bytes + series.bufferBytes;
  const uint32_t side = head.atlasBricks[0];
  const auto bricks = static_cast<uint32_t>(volume.samples.size() / kCloudBrickBytes);
  for (uint32_t b = 0; b < bricks; ++b) {
    const size_t x = size_t{b % side} * kCloudBrickSamples;
    const size_t y = size_t{b / side % side} * kCloudBrickSamples;
    const size_t z = size_t{b / (side * side)} * kCloudBrickSamples;
    const uint8_t *brick = volume.samples.data() + size_t{b} * kCloudBrickBytes;
    for (uint32_t k = 0; k < kCloudBrickSamples; ++k) {
      for (uint32_t j = 0; j < kCloudBrickSamples; ++j) {
        std::memcpy(texels + ((z + k) * series.atlas.height + y + j) * series.atlas.width + x,
                    brick + (k * kCloudBrickSamples + j) * size_t{kCloudBrickSamples},
                    kCloudBrickSamples);
      }
    }
  }
  std::copy(volume.wind.moves.begin(), volume.wind.moves.end(), bytes + series.windAt);
}

// The moment `index`, loading if it wasn't there, in the place of the one that
// comes last counting from `now`: the one just past.
Renderer::Impl::CloudMoment &Renderer::Impl::cloudMoment(GrownSeries &series, int index, int now) {
  auto found = std::find_if(series.moments.begin(), series.moments.end(),
                            [&](const CloudMoment &m) { return m.index == index; });
  if (found == series.moments.end()) {
    const int count = static_cast<int>(series.files.size());
    found = std::max_element(series.moments.begin(), series.moments.end(),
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
    found->uploaded = 0;
    CloudMoment &moment = *found;
    moment.loading = std::async(std::launch::async,
                                [&series, &moment, index] { readCloudMoment(series, moment, index); });
  }
  return *found;
}

// Up to `parts` more of the moment's kCloudUploads; waits for it to load.
void Renderer::Impl::uploadCloudMoment(VkCommandBuffer cmd, const GrownSeries &series,
                                       CloudMoment &moment, uint32_t parts) {
  constexpr VkPipelineStageFlags2 kReaders =
      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
  const Image *images[] = {&moment.bricks, &moment.wind};
  if (moment.loading.valid()) {
    moment.loading.get();
    check(vmaFlushAllocation(allocator, moment.staging.allocation, 0, VK_WHOLE_SIZE),
          "vmaFlushAllocation");
  }
  if (moment.uploaded == 0) {
    for (const Image *image : images) {
      transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kReaders, 0,
                            VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT});
    }
  }
  const uint32_t to = std::min(moment.uploaded + parts, kCloudUploads);
  const uint32_t low = series.atlas.depth * moment.uploaded / kCloudUploads;
  const uint32_t high = series.atlas.depth * to / kCloudUploads;
  moment.uploaded = to;
  if (high > low) {
    const VkBufferImageCopy slab{
        series.bufferBytes + VkDeviceSize{series.atlas.width} * series.atlas.height * low, 0, 0,
        {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0, 0, static_cast<int32_t>(low)},
        {series.atlas.width, series.atlas.height, high - low}};
    vkCmdCopyBufferToImage(cmd, moment.staging.buffer, moment.bricks.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &slab);
  }
  if (to < kCloudUploads) {
    return;
  }
  const VkBufferImageCopy wind{series.windAt, 0, 0, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {},
                               {std::max(series.head.windAcross, 1u), std::max(series.head.windAcross, 1u),
                                std::max(series.head.windUp, 1u)}};
  vkCmdCopyBufferToImage(cmd, moment.staging.buffer, moment.wind.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &wind);
  for (const Image *image : images) {
    transitionImage(cmd, {image->image, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  }
  memoryBarrier(cmd, kReaders, 0, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
  const VkBufferCopy head{0, 0, series.bufferBytes};
  vkCmdCopyBuffer(cmd, moment.staging.buffer, moment.buffer.buffer, 1, &head);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

// A part a frame of what has loaded, well before it is drawn: all at once held a
// frame up by 30 ms. More where more waits.
void Renderer::Impl::uploadClouds(VkCommandBuffer cmd) {
  uint32_t waiting = 0;
  GrownSeries *next = nullptr;
  CloudMoment *part = nullptr;
  for (GrownSeries &series : grownSkies) {
    for (CloudMoment &moment : series.moments) {
      if (!series.resident || moment.index < 0 || moment.uploaded >= kCloudUploads) {
        continue;
      }
      ++waiting;
      if (part == nullptr && (!moment.loading.valid() ||
                              moment.loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready)) {
        next = &series;
        part = &moment;
      }
    }
  }
  if (part != nullptr) {
    uploadCloudMoment(cmd, *next, *part, waiting);
  }
}

// Asks for what comes next, and tells the shaders which moments they are between.
// `wait`: until those are here; else the sky isn't drawable before they are.
void Renderer::Impl::placeClouds(uint32_t which, double seconds, bool wait) {
  GrownSeries &series = grownSkies[which];
  GpuCloudSky &placed = grownGpu.skies[which];
  const int count = static_cast<int>(series.files.size());
  int now = 0;
  float phase = -1.0f;
  if (count > 1) {
    const auto at = static_cast<float>(std::fmod(std::max(seconds, 0.0), double{series.length}));
    now = static_cast<int>(std::upper_bound(series.times.begin(), series.times.end(), at) -
                           series.times.begin()) - 1;
    const float from = series.times[static_cast<size_t>(now)];
    const float to = now + 1 < count ? series.times[static_cast<size_t>(now) + 1] : series.length;
    phase = std::clamp((at - from) / std::max(to - from, 1e-3f), 0.0f, 1.0f);
  }
  bool here = true;
  const auto address = [&](int index) {
    CloudMoment &moment = cloudMoment(series, index, now);
    if (moment.uploaded < kCloudUploads && (wait || series.drawable)) { // the first ones, or the clock jumped
      submitNow([&](VkCommandBuffer cmd) { uploadCloudMoment(cmd, series, moment, kCloudUploads); });
    }
    here = here && moment.uploaded >= kCloudUploads;
    return moment.buffer.address;
  };
  placed.volume = address(now);
  placed.next = count > 1 ? address((now + 1) % count) : placed.volume;
  placed.phase = phase;
  placed.shade = series.shade;
  if (count > 2) {
    cloudMoment(series, (now + 2) % count, now); // loads while these two are drawn
  }
  series.drawable = here;
}

void Renderer::Impl::placeGrownClouds(const Weather &weather) {
  if (grownFamilies.empty()) {
    return;
  }
  ++lightTurn;
  const Vec3 aloft = windVelocityAt(weather.current().wind, kCloudWindAltitude);
  const float speed = std::max(length(aloft), 1e-6f);
  std::array<bool, kMaxCloudSkies> asked{};
  std::array<float, kMaxCloudSkies> shades{};
  float open = 1.0f;
  uint32_t layers = 0;
  for (uint32_t f = 0; f < grownFamilies.size(); ++f) {
    GrownFamily &family = grownFamilies[f];
    const float block = grownSkies[family.first].size;
    const Vec3 start = weather.windOffsetModulo(kCloudWindAltitude, double{block} * kCloudTilePeriod);
    family.place = {{start.x, start.z}, previousCameraPosition};
    uint32_t ready = 0;
    for (uint32_t i = 0; i < family.count; ++i) {
      const GrownSeries &series = grownSkies[family.first + i];
      ready |= series.drawable && series.lightStarted ? 1u << i : 0u;
      shades[i] = series.shade;
    }
    const bool first = !family.cover.started();
    family.cover.update(
        family.place,
        [&](Vec3 at) {
          return family.everywhere ? 1.0f : weather.stateAt(at).cover[static_cast<size_t>(family.height)];
        },
        {cloudSettings.spread, cloudSettings.spreadSize, cloudSettings.kinds, cloudSettings.change},
        weather.time(), ready);
    const uint32_t shown = family.cover.shown();
    for (uint32_t i = 0; i < family.count; ++i) {
      const uint32_t sky = family.first + i;
      if (((family.cover.kinds() | shown) >> i & 1u) == 0) {
        continue;
      }
      asked[sky] = true;
      GrownSeries &series = grownSkies[sky];
      if (!series.resident || series.idle > 0) { // new, or back before it was dropped
        if (!series.resident) {
          loadCloudSeries(sky);
        }
        series.drawable = series.lightStarted = false;
        series.lightCount = 0;
        series.joining = !first;
      }
      placeClouds(sky, weather.time(), first);
    }
    if (shown == 0) {
      continue;
    }
    GpuCloudLayer layer;
    layer.offset[0] = start.x;
    layer.offset[1] = start.z;
    layer.bottom = 1e9f;
    layer.tileBlock = block;
    layer.tiles = cloudSettings.shuffle ? kCloudTiles : 0;
    layer.sky = family.first + static_cast<uint32_t>(std::countr_zero(shown));
    layer.wind[0] = aloft.x / speed;
    layer.wind[1] = aloft.z / speed;
    layer.peak = 0.0f;
    layer.lightCellUp = 0.0f;
    for (uint32_t i = 0; i < family.count; ++i) {
      if ((shown >> i & 1u) == 0) {
        continue;
      }
      const GrownSeries &series = grownSkies[family.first + i];
      layer.bottom = std::min(layer.bottom, clouds.ground + series.head.bottom);
      layer.top = std::max(layer.top, clouds.ground + series.head.top);
      layer.cell = series.head.levels[0].cell;
      layer.cellUp = series.head.levels[0].cellUp;
      layer.levels = series.levels;
      layer.peak = std::max(layer.peak, series.head.peak);
      layer.lightCellUp = std::max(layer.lightCellUp, series.head.lightCellUp);
    }
    // In the order of their heights; families seldom swap.
    uint32_t at = layers++;
    for (; at > 0 && grownGpu.layers[at - 1].bottom > layer.bottom; --at) {
      grownGpu.layers[at] = grownGpu.layers[at - 1];
      grownLayerFamily[at] = grownLayerFamily[at - 1];
    }
    grownGpu.layers[at] = layer;
    grownLayerFamily[at] = f;
    constexpr float kOverhead = 10000.0f; // m: the clouds the ground here lies under
    open *= 1.0f - family.cover.mean(family.place, {shades.data(), family.count}, kOverhead);
  }
  for (uint32_t i = 0; i < layers; ++i) {
    grownGpu.layers[i].firstTile = i * kCloudTiles * kCloudTiles;
  }
  if (layers == 0) { // a clear sky is still a grown one: a layer no ray meets
    grownGpu.layers[0] = {};
    layers = 1;
  }
  for (uint32_t sky = 0; sky < grownSkies.size(); ++sky) {
    GrownSeries &series = grownSkies[sky];
    series.idle = asked[sky] ? 0 : series.idle + 1;
    constexpr uint32_t kIdle = 600; // frames; long after the last that reads it
    if (series.resident && series.idle > kIdle) {
      dropCloudSeries(series);
    }
  }
  clouds.grownLayers = layers;
  clouds.groundCoverage = 1.0f - open;
  clouds.eddies = cloudSettings.eddies;
  clouds.stratusBottom = clouds.cumulusBottom = grownGpu.layers[0].bottom;
  clouds.stratusTop = clouds.cumulusTop = grownGpu.layers[0].top;
  cameraCloudLayer[0] = clouds.stratusBottom;
  cameraCloudLayer[1] = clouds.cumulusTop;
}

void Renderer::Impl::writeGrownClouds(const FrameData &frame) {
  if (grownFamilies.empty()) {
    return;
  }
  clouds.grown = frame.grownClouds.address;
  auto *bytes = static_cast<uint8_t *>(frame.grownClouds.mapped);
  std::memcpy(bytes, &grownGpu, sizeof(grownGpu));
  for (uint32_t i = 0; i < clouds.grownLayers; ++i) {
    const std::span<const CloudTile> tiles = grownFamilies[grownLayerFamily[i]].cover.tiles();
    std::memcpy(bytes + sizeof(grownGpu) + i * kCloudTileBytes, tiles.data(), kCloudTileBytes);
  }
  check(vmaFlushAllocation(allocator, frame.grownClouds.allocation, 0, VK_WHOLE_SIZE),
        "vmaFlushAllocation");
}

void Renderer::Impl::createCloudLightPipelines() {
  Impl &r = *this;
  VkDevice dev = device.device;
  VkDescriptorSetLayoutBinding bindings[kLightBindings]{};
  for (uint32_t b = 0; b < kLightBindings; ++b) {
    bindings[b] = {b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
  }
  VkDescriptorSetLayoutCreateInfo setInfo{};
  setInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  setInfo.bindingCount = kLightBindings;
  setInfo.pBindings = bindings;
  check(vkCreateDescriptorSetLayout(dev, &setInfo, nullptr, &r.cloudLightSetLayout),
        "vkCreateDescriptorSetLayout");
  const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, kLightBindings * kMaxCloudSkies};
  VkDescriptorPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  poolInfo.maxSets = kMaxCloudSkies;
  poolInfo.poolSizeCount = 1;
  poolInfo.pPoolSizes = &poolSize;
  check(vkCreateDescriptorPool(dev, &poolInfo, nullptr, &r.cloudLightPool),
        "vkCreateDescriptorPool");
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

void Renderer::setGrownClouds(std::span<const CloudFamily> families) {
  Impl &r = *impl_;
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  r.destroyCloudVolume();
  size_t skies = 0;
  for (const CloudFamily &family : families) {
    skies += family.skies.size();
  }
  if (families.size() > kMaxCloudLayers || skies > kMaxCloudSkies) {
    throw std::runtime_error("grown clouds: at most " + std::to_string(kMaxCloudLayers) + " families and " +
                             std::to_string(kMaxCloudSkies) + " skies");
  }
  if (families.empty()) {
    return;
  }
  r.createCloudLightPipelines();
  uint32_t first = 0;
  for (const CloudFamily &family : families) {
    std::vector<std::future<void>> opening;
    std::vector<float> covers;
    for (uint32_t i = 0; i < family.skies.size(); ++i) {
      opening.push_back(std::async(std::launch::async, [&, i] {
        r.openCloudSeries(r.grownSkies[first + i], family.skies[i].path);
      }));
      covers.push_back(family.everywhere ? 1.0f : family.skies[i].cover);
    }
    for (std::future<void> &one : opening) {
      one.get();
    }
    const Impl::GrownSeries &front = r.grownSkies[first];
    for (uint32_t i = 0; i < family.skies.size(); ++i) {
      const Impl::GrownSeries &series = r.grownSkies[first + i];
      const CloudVolumeLevel &level = series.head.levels[0];
      if (series.size != front.size || series.levels != front.levels ||
          level.cell != front.head.levels[0].cell || level.cellUp != front.head.levels[0].cellUp) {
        throw std::runtime_error("cloud family: " + family.skies[i].path.string() +
                                 " has another block or cells than the family's first");
      }
    }
    const auto count = static_cast<uint32_t>(family.skies.size());
    r.grownFamilies.push_back({family.height, family.everywhere, first, count,
                               CloudCover(first + 1, front.size, std::move(covers), first)});
    if (family.height == CloudHeight::Storm) {
      r.grownFamilies.back().cover.centre(front.middle[0], front.middle[1]);
    }
    first += count;
  }
  r.clouds.ground = meanHeight(r.heightfield);
  r.clouds.grownLayers = 1;
  r.grownGpu = {};
  r.lightTurn = 0;
}

void Renderer::Impl::openCloudSeries(GrownSeries &series, const std::filesystem::path &path) {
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
  float bottom = 1e9f, top = 0.0f, size = 0.0f, shade = 0.0f, peak = 0.0f;
  size_t entries = 0;
  uint32_t levels = 0;
  double turn[2][2] = {}; // the cloudy columns around the block: cosines and sines
  for (const std::filesystem::path &file : files) {
    const CloudVolume volume = loadCloudVolumeIndex(file);
    // The light in a cloud changes over about 70 m; in thin ice, over the
    // hundreds light goes between two crystals.
    const float cell = std::max(cloudSettings.lightCell, kThinLightCell / volume.peak);
    uint32_t light = std::min<uint32_t>(1, static_cast<uint32_t>(volume.levels.size()) - 1);
    while (light + 1 < volume.levels.size() && volume.levels[light].cell < cell) {
      ++light;
    }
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
    const CloudVolumeLevel &finest = volume.levels[0];
    for (size_t i = 0; i < size_t{finest.across} * finest.across * finest.up; ++i) {
      if (volume.index[finest.first + i] < kCloudBrickClear) {
        const size_t at[2] = {i % finest.across, i / finest.across % finest.across};
        for (int axis = 0; axis < 2; ++axis) {
          const double angle = 2.0 * std::numbers::pi * (static_cast<double>(at[axis]) + 0.5) / finest.across;
          turn[axis][0] += std::cos(angle);
          turn[axis][1] += std::sin(angle);
        }
      }
    }
    uint32_t held = 0;
    for (const CloudVolumeLevel &l : volume.levels) {
      held += l.bricks;
    }
    bricks = std::max(bricks, held);
    bottom = std::min(bottom, volume.bottom());
    top = std::max(top, volume.top());
    peak = std::max(peak, volume.peak);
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

  const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(std::cbrt(double(bricks)))),
                                   1u, kMaxAtlasBricks);
  gpu.atlasBricks[0] = gpu.atlasBricks[1] = side;
  gpu.atlasBricks[2] = (bricks + side * side - 1) / (side * side);
  if (gpu.atlasBricks[2] > kMaxAtlasBricks) {
    throw std::runtime_error("cloud volume: too many bricks for one texture");
  }
  // The light grid spans the heights that hold cloud at any time.
  gpu.bottom = std::max(bottom - gpu.lightCellUp, 0.0f);
  gpu.top = top + gpu.lightCellUp;
  gpu.peak = peak;
  gpu.lightUp = static_cast<uint32_t>(std::ceil((gpu.top - gpu.bottom) / gpu.lightCellUp));
  series.head = gpu;
  series.atlas = {side * kCloudBrickSamples, side * kCloudBrickSamples,
                  gpu.atlasBricks[2] * kCloudBrickSamples};
  // Image copies start at a multiple of 16 bytes.
  series.bufferBytes = (sizeof(gpu) + entries * sizeof(uint32_t) + 15) / 16 * 16;
  series.files = files;
  series.times = times;
  series.length = files.size() > 1 ? times.back() + cloudSettings.loopFade : 0.0f;
  const VkDeviceSize texels =
      VkDeviceSize{series.atlas.width} * series.atlas.height * series.atlas.depth;
  series.windAt = (series.bufferBytes + texels + 15) / 16 * 16;
  series.levels = levels;
  series.size = size;
  series.shade = shade;
  for (int axis = 0; axis < 2; ++axis) {
    const double angle = std::atan2(turn[axis][1], turn[axis][0]) / (2.0 * std::numbers::pi);
    series.middle[axis] = static_cast<float>(angle - std::floor(angle));
  }
  std::printf("Clouds: %s: %.1f km block, %.0f-%.0f m, %zu moments over %.0f s, up to %u bricks "
              "(%.1f MB), light grid %u x %u x %u\n",
              path.filename().string().c_str(), size / 1000.0f, gpu.bottom, gpu.top, files.size(),
              series.length, bricks, double(texels) / 1e6, gpu.lightAcross, gpu.lightAcross, gpu.lightUp);
}

void Renderer::Impl::loadCloudSeries(uint32_t sky) {
  Impl &r = *this;
  GrownSeries &series = grownSkies[sky];
  constexpr uint32_t kTextures = 10; // bricks and wind of three moments, the light, the air
  if (series.firstTexture == 0) { // kept for the next clouds
    if (textures.size() + kTextures > kMaxTextures) {
      throw std::runtime_error("texture table is full");
    }
    series.firstTexture = static_cast<uint32_t>(textures.size());
    textures.resize(textures.size() + kTextures);
  }
  GpuCloudVolume &gpu = series.head;
  gpu.ground = clouds.ground;
  gpu.sunDepth = series.firstTexture + 6;
  gpu.sunScattered = gpu.sunDepth + 1;
  gpu.skyScattered = gpu.sunDepth + 2;
  gpu.air = gpu.sunDepth + 3;
  const VkExtent3D wind{std::max(gpu.windAcross, 1u), std::max(gpu.windAcross, 1u),
                        std::max(gpu.windUp, 1u)};
  constexpr VkImageUsageFlags kLoaded = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const size_t used = std::min(series.files.size(), series.moments.size());
  for (size_t i = 0; i < used; ++i) {
    Impl::CloudMoment &moment = series.moments[i];
    moment.bricks = r.createImage(VK_FORMAT_R8_UNORM, series.atlas, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.wind = r.createImage(VK_FORMAT_R8G8B8A8_SNORM, wind, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.buffer = r.createBuffer(series.bufferBytes,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   0);
    const VkDeviceSize staged = series.windAt + VkDeviceSize{wind.width} * wind.height * wind.depth * 4;
    moment.staging = r.createBuffer(
        staged,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    std::memset(moment.staging.mapped, 0, staged);
    const uint32_t texture = series.firstTexture + static_cast<uint32_t>(i);
    r.writeTexture(texture, moment.bricks.view, r.linearSampler);
    r.writeTexture(texture + 3, moment.wind.view, r.textureSampler);
  }

  series.lightExtent = {gpu.lightAcross, gpu.lightAcross, gpu.lightUp};
  for (size_t i = 0; i < series.light.size(); ++i) {
    const auto blocks = [](uint32_t cells) { return (cells + kAirBlock - 1) / kAirBlock; };
    const VkExtent3D extent = i < 6 ? series.lightExtent
                                    : VkExtent3D{blocks(gpu.lightAcross), blocks(gpu.lightAcross),
                                                 blocks(gpu.lightUp)};
    series.light[i] =
        r.createImage(i == 6             ? VK_FORMAT_R8_UNORM
                      : i == 0 || i == 5 ? VK_FORMAT_R16_SFLOAT
                                         : VK_FORMAT_R16G16B16A16_SFLOAT,
                      extent,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
  }
  constexpr uint32_t kRead[] = {0, 3, 4, 5}; // the sun depth, the filtered light, the air
  for (uint32_t i = 0; i < 4; ++i) {
    r.writeTexture(gpu.sunDepth + i, series.light[kRead[i]].view, r.textureSampler,
                   VK_IMAGE_LAYOUT_GENERAL);
  }

  VkDescriptorSetAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  allocInfo.descriptorPool = cloudLightPool;
  allocInfo.descriptorSetCount = 1;
  allocInfo.pSetLayouts = &cloudLightSetLayout;
  if (series.lightSet == VK_NULL_HANDLE) { // kept too
    check(vkAllocateDescriptorSets(device.device, &allocInfo, &series.lightSet), "vkAllocateDescriptorSets");
  }
  constexpr uint32_t kBindings = kLightBindings;
  VkDescriptorImageInfo images[kBindings]{};
  VkWriteDescriptorSet writes[kBindings]{};
  for (uint32_t b = 0; b < kBindings; ++b) {
    images[b] = {VK_NULL_HANDLE, series.light[b].view, VK_IMAGE_LAYOUT_GENERAL};
    writes[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[b].dstSet = series.lightSet;
    writes[b].dstBinding = b;
    writes[b].descriptorCount = 1;
    writes[b].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    writes[b].pImageInfo = &images[b];
  }
  vkUpdateDescriptorSets(device.device, kBindings, writes, 0, nullptr);

  series.resident = true;
  series.drawable = false;
  series.lightCleared = false;
  series.lightStarted = false;
  series.lightCount = 0;
  series.idle = 0;
}

void Renderer::Impl::dropCloudSeries(GrownSeries &series) {
  for (CloudMoment &moment : series.moments) {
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
  for (Image &image : series.light) {
    if (image.image != VK_NULL_HANDLE) {
      destroyImage(image);
    }
    image = {};
  }
  series.resident = series.drawable = series.lightStarted = false;
}

void Renderer::Impl::destroyCloudVolume() {
  for (GrownSeries &series : grownSkies) {
    dropCloudSeries(series);
    const uint32_t texture = series.firstTexture;
    series = {};
    series.firstTexture = texture;
  }
  grownFamilies.clear();
  if (cloudLightPipeline != VK_NULL_HANDLE) {
    destroyPipeline(device.device, cloudLightPipeline);
    destroyPipeline(device.device, cloudLightFilterPipeline);
    destroyPipeline(device.device, cloudLightAirPipeline);
    vkDestroyPipelineLayout(device.device, cloudLightLayout, nullptr);
    vkDestroyDescriptorPool(device.device, cloudLightPool, nullptr);
    vkDestroyDescriptorSetLayout(device.device, cloudLightSetLayout, nullptr);
    cloudLightPipeline = VK_NULL_HANDLE;
  }
  clouds.grownLayers = 0;
}

// Before anything that reads the clouds' light; ends with it readable.
void Renderer::Impl::drawCloudLight(VkCommandBuffer cmd, const FrameData &frame,
                                    Vec3 sunDirection) {
  // Once lit they take turns: clouds change over seconds. One that joins has
  // every second turn, to be done sooner.
  std::array<uint32_t, kMaxCloudSkies> lit{};
  uint32_t count = 0;
  std::optional<uint32_t> joining;
  for (uint32_t i = 0; i < grownSkies.size(); ++i) {
    GrownSeries &series = grownSkies[i];
    if (!series.resident || !series.drawable) {
      continue;
    }
    if (!series.lightCleared) {
      clearCloudLight(cmd, series);
    }
    if (series.lightStarted) {
      lit[count++] = i;
    } else if (!series.joining) {
      drawCloudLight(cmd, frame, sunDirection, i);
    } else if (!joining) {
      joining = i;
    }
  }
  if (joining && (count == 0 || lightTurn % 2 == 0)) {
    drawCloudLight(cmd, frame, sunDirection, *joining);
  } else if (count > 0) {
    drawCloudLight(cmd, frame, sunDirection, lit[(joining ? lightTurn / 2 : lightTurn) % count]);
  }
}

void Renderer::Impl::clearCloudLight(VkCommandBuffer cmd, GrownSeries &series) {
  for (const Image &image : series.light) {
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
  series.lightCleared = true;
}

void Renderer::Impl::drawCloudLight(VkCommandBuffer cmd, const FrameData &frame, Vec3 sunDirection,
                                    uint32_t which) {
  GrownSeries &series = grownSkies[which];
  // A sun that jumped (cosine of 2 degrees) leaves nothing worth keeping.
  if (dot(sunDirection, series.lightSun) < 0.9994f) {
    series.lightCount = 0;
  }
  // Once lit it stays so: moving clouds hold the count low, which isn't a start.
  const uint32_t first = series.joining ? kJoinedLight : kFirstLight;
  series.lightStarted = series.lightCount > 0 && (series.lightStarted || series.lightCount >= first);
  const bool gathering = !series.lightStarted;
  if (!gathering) {
    series.joining = false;
  }
  const bool starting = gathering && !series.joining; // all at once: nothing else to show
  if (dot(sunDirection, series.lightSun) < 0.9999995f) { // 0.06 degrees
    series.lightCount = std::min(series.lightCount, kMovedLightMemory);
    series.lightSun = sunDirection;
  }
  const bool moving = grownGpu.skies[which].phase >= 0.0f;
  if (moving && !gathering) {
    series.lightCount = static_cast<uint32_t>(cloudSettings.lightMemory);
  } else if (series.lightCount >= kLightMemory) {
    return; // settled: nothing changes until the sun moves
  }
  const uint32_t frames = moving ? static_cast<uint32_t>(cloudSettings.lightFrames) : kLightFrames;
  const VkDescriptorSet sets[] = {series.lightSet, materialSet};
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
  if (moving || series.lightCount == 0) {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.sky = which;
    dispatch(cloudLightAirPipeline, push, series.lightExtent);
    push.pass = 1;
    const auto blocks = [](uint32_t cells) { return (cells + kAirBlock - 1) / kAirBlock; };
    dispatch(cloudLightAirPipeline, push,
             {blocks(series.lightExtent.width), blocks(series.lightExtent.height),
              blocks(series.lightExtent.depth)});
  }
  {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.sky = which;
    push.pass = series.lightPass;
    push.share = starting ? 1 : frames;
    push.sunOnly = 1;
    dispatch(cloudLightPipeline, push, series.lightExtent);
  }
  for (uint32_t i = 0; i < (starting ? kFirstLightPasses : 1u); ++i) {
    CloudLightConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.sky = which;
    push.pass = series.lightPass++;
    push.share = starting ? 1 : frames;
    if (starting || series.lightPass % frames == 0) {
      ++series.lightCount;
    }
    // Later passes hold more bounces, so they count for more than an even mean.
    push.weight = 2.0f / static_cast<float>(series.lightCount + (starting ? 1 : 2));
    dispatch(cloudLightPipeline, push, series.lightExtent);
    dispatch(cloudLightFilterPipeline, push, series.lightExtent);
  }
}

} // namespace meridian
