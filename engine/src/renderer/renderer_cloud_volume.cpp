// Clouds grown ahead of time (cloud_volume.h) on the GPU: their bricks in one
// 3D texture, the index in a buffer, and the light inside them in a grid that
// cloud_light.comp keeps refining (cloud_volume.glsl reads them all).
#include "pipeline_registry.h"
#include "renderer_impl.h"

#include <algorithm>
#include <atomic>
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
// Parts, one a frame, a pass over the whole grid may be cut into.
constexpr uint32_t kLeastLightParts = 4;
constexpr uint32_t kMostLightParts = 256; // enough for a pass a second at any frame rate
// Frames that going over all skies takes at the least: the clock may run fast, not
// the GPU.
constexpr float kLeastLightTurns = 12.0f;
// Clouds move much less than a cell of their light in this many seconds; the
// stages of updateCloudAir.
constexpr double kAirAge = 1.0;
constexpr uint32_t kAirStages = 5;
constexpr uint32_t kLightGroup = 4;
// Must match kCloudAirBlock in cloud_volume.glsl.
constexpr uint32_t kAirBlock = 8;
constexpr uint32_t kLightBindings = 12;
constexpr uint32_t kCloudUploads = 32; // parts, one a frame
// Of the way light goes in the thickest cloud of a series, as much as a cell of its
// light may span.
constexpr float kThinLightCell = 0.4f;
constexpr float kMostLightCells = 256.0f;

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
namespace {

// Which eighths of a brick, by their cells, hold any cloud, with all a cubic filter
// reads from there: elsewhere a sample needs no look at the texture to be none.
uint32_t wetEighths(const uint8_t *brick) {
  constexpr auto kZero = static_cast<uint8_t>(kCloudZero * 255.0f + 0.5f);
  constexpr uint32_t kReach = 7; // samples along an eighth: 4 cells, one before and two after
  uint32_t wet = 0;
  for (uint32_t eighth = 0; eighth < 8; ++eighth) {
    const uint32_t from[3] = {(eighth & 1) * 4, (eighth >> 1 & 1) * 4, (eighth >> 2 & 1) * 4};
    bool any = false;
    for (uint32_t k = from[2]; k < from[2] + kReach && !any; ++k) {
      for (uint32_t j = from[1]; j < from[1] + kReach && !any; ++j) {
        const uint8_t *row = brick + (k * kCloudBrickSamples + j) * size_t{kCloudBrickSamples} + from[0];
        any = std::any_of(row, row + kReach, [](uint8_t sample) { return sample > kZero; });
      }
    }
    wet |= any ? 1u << eighth : 0u;
  }
  return wet;
}

} // namespace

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
  // The bricks laid out as the texture's rows.
  uint8_t *texels = bytes + series.bufferBytes;
  const uint32_t side = head.atlasBricks[0];
  const auto bricks = static_cast<uint32_t>(volume.samples.size() / kCloudBrickBytes);
  std::vector<uint32_t> packed(bricks); // CloudPlace::entry
  for (uint32_t b = 0; b < bricks; ++b) {
    const size_t x = size_t{b % side} * kCloudBrickSamples;
    const size_t y = size_t{b / side % side} * kCloudBrickSamples;
    const size_t z = size_t{b / (side * side)} * kCloudBrickSamples;
    const uint8_t *brick = volume.samples.data() + size_t{b} * kCloudBrickBytes;
    packed[b] = (b % side) | (b / side % side) << 6 | (b / (side * side)) << 12 | wetEighths(brick) << 20;
    for (uint32_t k = 0; k < kCloudBrickSamples; ++k) {
      for (uint32_t j = 0; j < kCloudBrickSamples; ++j) {
        std::memcpy(texels + ((z + k) * series.atlas.height + y + j) * series.atlas.width + x,
                    brick + (k * kCloudBrickSamples + j) * size_t{kCloudBrickSamples},
                    kCloudBrickSamples);
      }
    }
  }
  std::transform(volume.index.begin(), volume.index.end(), reinterpret_cast<uint32_t *>(bytes + sizeof(head)),
                 [&](uint32_t entry) { return entry < kCloudBrickClear ? packed[entry] : entry; });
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
    if (frameNumber - found->copiedIn <= kFramesInFlight) { // the clock jumped: it may still be read
      check(vkQueueWaitIdle(graphicsQueue), "vkQueueWaitIdle");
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
  moment.copiedIn = frameNumber;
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
// frame up by 30 ms.
void Renderer::Impl::uploadClouds(VkCommandBuffer cmd) {
  uint32_t waiting = 0;
  GrownSeries *next = nullptr;
  CloudMoment *part = nullptr;
  for (GrownSeries &series : grownSkies) {
    for (CloudMoment &moment : series.moments) {
      if (!series.resident || series.idle > 0 || moment.index < 0 || moment.uploaded >= kCloudUploads) {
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
    constexpr uint32_t kMany = 6; // each has some 300 frames until it is drawn
    uploadCloudMoment(cmd, *next, *part, waiting > kMany ? 2 : 1);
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

void Renderer::Impl::placeGrownClouds(const Weather &weather, Vec3 camera, Vec3 sunDirection) {
  if (grownFamilies.empty()) {
    return;
  }
  ++lightTurn;
  cloudSeconds = weather.time();
  const Vec3 aloft = windVelocityAt(weather.current().wind, kCloudWindAltitude);
  const float speed = std::max(length(aloft), 1e-6f);
  // Mountains in the sun draw heaped clouds over them, the more the higher they stand out.
  float peaks = 0.0f, landReach = 0.0f;
  if (theLand != nullptr) {
    const Heightfield &land = heights();
    const float relief = 65535.0f * land.heightScale, day = std::clamp((sunDirection.y - 0.05f) / 0.35f, 0.0f, 1.0f);
    peaks = cloudSettings.peaks * std::clamp((relief - 200.0f) / 600.0f, 0.0f, 1.0f) * day * std::clamp(weather.current().type, 0.0f, 1.0f);
    landReach = 0.5f * land.spacing * static_cast<float>(std::max(land.width, land.height));
  }
  const auto drawn = [&](Vec3 at) { return peaks * std::clamp(2.0f - std::max(std::abs(at.x), std::abs(at.z)) / std::max(landReach, 1.0f), 0.0f, 1.0f); };
  std::array<bool, kMaxCloudSkies> asked{};
  std::array<float, kMaxCloudSkies> shades{};
  float open = 1.0f;
  uint32_t layers = 0;
  for (uint32_t f = 0; f < grownFamilies.size(); ++f) {
    GrownFamily &family = grownFamilies[f];
    const float block = grownSkies[family.first].size;
    const Vec3 start = weather.windOffsetModulo(kCloudWindAltitude, double{block} * kCloudTilePeriod);
    family.place = {{start.x, start.z}, camera};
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
        weather.time(), ready, family.height == CloudHeight::Low ? CloudCover::Drawn(drawn) : CloudCover::Drawn{});
    const uint32_t shown = family.cover.shown();
    for (uint32_t i = 0; i < family.count; ++i) {
      const uint32_t sky = family.first + i;
      if (((family.cover.kinds() | shown) >> i & 1u) == 0) {
        continue;
      }
      GrownSeries &series = grownSkies[sky];
      if (!series.resident && !series.making.valid() && !first && !roomForClouds(series)) {
        continue; // until idle ones are gone; the sky there stays as it is
      }
      asked[sky] = true;
      if (!series.resident && !loadCloudSeries(sky, first)) {
        continue;
      }
      if (!series.placed || series.idle > 0) { // new, or back before it was dropped
        series.placed = true;
        series.drawable = series.lightStarted = false;
        series.lightCount = series.lightPart = 0;
        series.airSeconds = -1.0;
        series.airStage = 0;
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
    layer.tiles = kCloudTiles;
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
    constexpr uint32_t kIdle = 120; // frames; nothing works on it meanwhile
    if ((series.resident || series.making.valid()) && series.idle > kIdle) {
      dropCloudSeries(series);
    }
  }
  clouds.grownLayers = layers;
  clouds.groundCoverage = 1.0f - open;
  clouds.eddies = cloudSettings.eddies;
  clouds.stride = cloudSettings.stride;
  clouds.stratusBottom = clouds.cumulusBottom = grownGpu.layers[0].bottom;
  clouds.stratusTop = clouds.cumulusTop = grownGpu.layers[0].top;
  cameraCloudLayer[0] = clouds.stratusBottom;
  cameraCloudLayer[1] = clouds.cumulusTop;
}

// Each layer's windows on the shade maps lie around where the camera's way to the
// sun enters it, on texels that move with the wind.
void Renderer::Impl::placeCloudShade(Vec3 sun, Vec3 camera) {
  if (grownFamilies.empty()) {
    return;
  }
  const float up = std::max(sun.y, 0.02f);
  for (uint32_t l = 0; l < clouds.grownLayers; ++l) {
    GpuCloudLayer &layer = grownGpu.layers[l];
    const float rise = std::max(layer.bottom - camera.y, 0.0f) / up;
    const double enters[2] = {camera.x + sun.x * rise, camera.z + sun.z * rise};
    for (int m = 0; m < 2; ++m) {
      const double texel = double{kCloudShadeTexel[m]};
      for (int axis = 0; axis < 2; ++axis) {
        const auto corner = static_cast<int64_t>(std::floor((enters[axis] - cloudWindTravel[axis]) / texel)) -
                            kCloudShadowResolution / 2;
        layer.shadeCorner[m][axis] =
            static_cast<float>(static_cast<double>(corner) * texel + cloudWindTravel[axis]);
        layer.shadeBase[m][axis] = static_cast<float>(corner & (kCloudShadowResolution - 1)) /
                                   static_cast<float>(kCloudShadowResolution);
      }
    }
  }
}

// After the clouds' light, which it reads; ends with the maps readable.
void Renderer::Impl::drawCloudShade(VkCommandBuffer cmd, const FrameData &frame, Vec3 sun) {
  constexpr uint32_t kBlock = 4;
  // Of another layer, height, time or place.
  bool layersChanged =
      cloudShadeLayers != clouds.grownLayers || std::abs(cloudSeconds - cloudShadeSeconds) > 2.0 ||
      !std::equal(cloudShadeFamilies.begin(), cloudShadeFamilies.begin() + clouds.grownLayers,
                  grownLayerFamily.begin());
  for (uint32_t l = 0; l < clouds.grownLayers; ++l) {
    layersChanged = layersChanged || grownGpu.layers[l].bottom != cloudShadeBottoms[l];
    cloudShadeBottoms[l] = grownGpu.layers[l].bottom;
  }
  cloudShadeSeconds = cloudSeconds;
  // The windows' edges, where texels come new, aren't read (kCloudShadeEdge): but a
  // camera that jumped brings new ones to the middle.
  constexpr int64_t kEdge = 60; // texels
  for (int axis = 0; axis < 2; ++axis) {
    const int64_t corner = std::llround((double{grownGpu.layers[0].shadeCorner[0][axis]} - cloudWindTravel[axis]) /
                                        double{kCloudShadeTexel[0]});
    layersChanged = layersChanged || std::abs(corner - cloudShadeCorner[axis]) > kEdge;
    cloudShadeCorner[axis] = corner;
  }
  // A sun that moves on moves the shade less than a texel in the frames it takes to
  // go over the map; one that jumps doesn't.
  const bool all = cloudShadeStale || layersChanged || dot(sun, cloudShadeSun) < 0.999998f;
  cloudShadeStale = false;
  cloudShadeLayers = clouds.grownLayers;
  cloudShadeFamilies = grownLayerFamily;
  cloudShadeSun = sun;
  const VkDescriptorSet sets[] = {cloudSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLayout, 0, 2, sets, 0, nullptr);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudShadePipeline);
  const uint32_t block = all ? 1 : kBlock;
  // Turns that lie far apart follow each other.
  const uint32_t turn = all ? 0 : cloudShadeTurn++ * 7 % (kBlock * kBlock);
  for (uint32_t map = 0; map < 2; ++map) {
    PushConstants push;
    push.sceneBuffer = frame.sceneBuffer.address;
    push.drawList = map | block << 1 | turn << 8;
    vkCmdPushConstants(cmd, cloudLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, kCloudShadowResolution / (8 * block), kCloudShadowResolution / (8 * block), 1);
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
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
  r.cloudRoomPipeline = createComputePipeline(dev, "cloud_room.comp", r.cloudLightLayout);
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
  {
    std::vector<std::future<void>> opening;
    uint32_t sky = 0;
    for (const CloudFamily &family : families) {
      for (const GrownSky &grown : family.skies) {
        opening.push_back(std::async(std::launch::async, [&r, &grown, sky] {
          r.openCloudSeries(r.grownSkies[sky], grown.path);
        }));
        ++sky;
      }
    }
    for (std::future<void> &one : opening) {
      one.get();
    }
  }
  uint32_t first = 0;
  for (const CloudFamily &family : families) {
    std::vector<float> covers;
    for (const GrownSky &grown : family.skies) {
      covers.push_back(family.everywhere ? 1.0f : grown.cover);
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
  r.clouds.ground = meanHeight(r.heights());
  r.clouds.grownLayers = 1;
  r.grownGpu = {};
  r.lightTurn = 0;
  r.cloudShadeStale = true;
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
  // Their heads and indices, some 5 MB each and a hundred of them: read by several
  // threads, only what is needed of each kept.
  struct Moment {
    CloudVolume volume; // without its index but for the first
    size_t entries = 0;
    float bottom = 0.0f, top = 0.0f;
  };
  std::vector<Moment> moments(files.size());
  {
    std::atomic<size_t> next{0};
    std::vector<std::future<void>> readers;
    constexpr size_t kReaders = 6;
    for (size_t r = 0; r < std::min(kReaders, files.size()); ++r) {
      readers.push_back(std::async(std::launch::async, [&] {
        for (size_t i = next++; i < files.size(); i = next++) {
          Moment &moment = moments[i];
          moment.volume = loadCloudVolumeIndex(files[i]);
          moment.entries = moment.volume.index.size();
          moment.bottom = moment.volume.bottom();
          moment.top = moment.volume.top();
          if (i > 0) {
            moment.volume.index = {};
          }
        }
      }));
    }
    for (std::future<void> &reader : readers) {
      reader.get();
    }
  }
  for (size_t i = 0; i < files.size(); ++i) {
    const std::filesystem::path &file = files[i];
    const CloudVolume &volume = moments[i].volume;
    // The light in a cloud changes over about 70 m; in thin ice, over the
    // hundreds light goes between two crystals.
    // And no more than kMostLightCells across: wider blocks lie higher, farther off.
    const float cell = std::max({cloudSettings.lightCell, kThinLightCell / volume.peak,
                                 volume.size() / kMostLightCells});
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
      entries = moments[i].entries;
      size = volume.size();
      levels = static_cast<uint32_t>(volume.levels.size());
    } else if (moments[i].entries != entries || volume.wind.across != gpu.windAcross ||
               volume.wind.up != gpu.windUp || volume.levels.size() != levels ||
               !(volume.seconds > times.back())) {
      throw std::runtime_error("cloud series: " + file.string() + " doesn't follow the others");
    }
    uint32_t held = 0;
    for (const CloudVolumeLevel &l : volume.levels) {
      held += l.bricks;
    }
    bricks = std::max(bricks, held);
    series.fineBricks = std::max(series.fineBricks, volume.levels[0].bricks);
    bottom = std::min(bottom, moments[i].bottom);
    top = std::max(top, moments[i].top);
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

  constexpr uint32_t kMostAcross = 64; // six bits of an index entry (readCloudMoment)
  const uint32_t side = std::clamp(static_cast<uint32_t>(std::ceil(std::cbrt(double(bricks)))),
                                   1u, kMostAcross);
  gpu.atlasBricks[0] = gpu.atlasBricks[1] = side;
  gpu.atlasBricks[2] = (bricks + side * side - 1) / (side * side);
  if (gpu.atlasBricks[2] > kMaxAtlasBricks) {
    throw std::runtime_error("cloud volume: too many bricks for one texture");
  }
  // The light grid spans the heights that hold cloud at any time.
  gpu.bottom = std::max(bottom - gpu.lightCellUp, 0.0f);
  gpu.top = top + gpu.lightCellUp;
  gpu.peak = peak;
  // More than one of the blocks its light jumps: a texture one deep isn't a volume.
  gpu.lightUp = std::max(static_cast<uint32_t>(std::ceil((gpu.top - gpu.bottom) / gpu.lightCellUp)),
                         kAirBlock + 1);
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
  // The middle of the first moment's cloudy columns, around a block that repeats.
  const CloudVolume &front = moments.front().volume;
  const size_t across = front.levels[0].across;
  double turn[2][2] = {}; // cosines and sines
  for (size_t i = 0; i < across * across * front.levels[0].up; ++i) {
    if (front.index[front.levels[0].first + i] < kCloudBrickClear) {
      const size_t at[2] = {i % across, i / across % across};
      for (int axis = 0; axis < 2; ++axis) {
        const double angle =
            2.0 * std::numbers::pi * (static_cast<double>(at[axis]) + 0.5) / static_cast<double>(across);
        turn[axis][0] += std::cos(angle);
        turn[axis][1] += std::sin(angle);
      }
    }
  }
  for (int axis = 0; axis < 2; ++axis) {
    const double angle = std::atan2(turn[axis][1], turn[axis][0]) / (2.0 * std::numbers::pi);
    series.middle[axis] = static_cast<float>(angle - std::floor(angle));
  }
  std::printf("Clouds: %s: %.1f km block, %.0f-%.0f m, %zu moments over %.0f s, up to %u bricks "
              "(%.1f MB), light grid %u x %u x %u\n",
              path.filename().string().c_str(), size / 1000.0f, gpu.bottom, gpu.top, files.size(),
              series.length, bricks, double(texels) / 1e6, gpu.lightAcross, gpu.lightAcross, gpu.lightUp);
}

// Whether a series fits in the memory left, with some to spare for everything else.
bool Renderer::Impl::roomForClouds(const GrownSeries &series) const {
  const VkDeviceSize bricks =
      VkDeviceSize{series.atlas.width} * series.atlas.height * series.atlas.depth + series.bufferBytes;
  const VkDeviceSize cells =
      VkDeviceSize{series.head.lightAcross} * series.head.lightAcross * series.head.lightUp;
  constexpr VkDeviceSize kLightBytes = 50; // a cell
  constexpr VkDeviceSize kSpare = VkDeviceSize{512} << 20;
  std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
  vmaGetHeapBudgets(allocator, budgets.data());
  const VkPhysicalDeviceMemoryProperties *memory = nullptr;
  vmaGetMemoryProperties(allocator, &memory);
  VkDeviceSize left = 0;
  for (uint32_t heap = 0; heap < memory->memoryHeapCount; ++heap) {
    if (memory->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) {
      const VmaBudget &budget = budgets[heap];
      left = std::max(left, budget.budget > budget.usage ? budget.budget - budget.usage : 0);
    }
  }
  return left > bricks * series.moments.size() + cells * kLightBytes + kSpare;
}

// A series' images and buffers, about a gigabyte: on a thread of its own while others
// are drawn, or the frame that asks for them takes as long as twenty.
void Renderer::Impl::makeCloudSeries(GrownSeries &series) {
  const MemoryOwner owner("clouds");
  const VkExtent3D wind{std::max(series.head.windAcross, 1u), std::max(series.head.windAcross, 1u),
                        std::max(series.head.windUp, 1u)};
  constexpr VkImageUsageFlags kLoaded = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  const size_t used = std::min(series.files.size(), series.moments.size());
  for (size_t i = 0; i < used; ++i) {
    CloudMoment &moment = series.moments[i];
    moment.bricks = createImage(VK_FORMAT_R8_UNORM, series.atlas, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.wind = createImage(VK_FORMAT_R8G8B8A8_SNORM, wind, kLoaded, VK_IMAGE_ASPECT_COLOR_BIT);
    moment.buffer = createBuffer(series.bufferBytes,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                       VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                   0);
    const VkDeviceSize staged = series.windAt + VkDeviceSize{wind.width} * wind.height * wind.depth * 4;
    moment.staging = createBuffer(
        staged,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }

  series.lightExtent = {series.head.lightAcross, series.head.lightAcross, series.head.lightUp};
  for (size_t i = 0; i < series.light.size(); ++i) {
    // Cells of the grid a cell of this one is wide: the light's own, the blocks',
    // the room's.
    const uint32_t wide = i < 6 || i > 9 ? 1 : i == 6 ? kAirBlock : 2;
    const auto cells = [&](uint32_t n) { return (n + wide - 1) / wide; };
    const VkExtent3D extent{cells(series.head.lightAcross), cells(series.head.lightAcross), cells(series.head.lightUp)};
    series.light[i] =
        createImage(i == 6 || i == 7            ? VK_FORMAT_R8_UNORM
                      : i == 11                   ? VK_FORMAT_R8G8B8A8_SNORM
                      : i == 0 || i == 5 || i == 8 || i == 9 ? VK_FORMAT_R16_SFLOAT
                                                  : VK_FORMAT_R16G16B16A16_SFLOAT,
                      extent,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_STORAGE_BIT |
                          VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                      VK_IMAGE_ASPECT_COLOR_BIT);
  }
}

// Starts making a series, or puts it to use once made; `wait`: both now. False while
// it isn't there.
bool Renderer::Impl::loadCloudSeries(uint32_t sky, bool wait) {
  Impl &r = *this;
  GrownSeries &series = grownSkies[sky];
  constexpr uint32_t kTextures = 12; // bricks and wind of three moments, the light, the air, the room, the glow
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
  gpu.room = gpu.sunDepth + 4;
  if (!series.making.valid()) {
    series.making = std::async(std::launch::async, [this, &series] { makeCloudSeries(series); });
  }
  if (!wait && series.making.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
    return false;
  }
  series.making.get();
  const size_t used = std::min(series.files.size(), series.moments.size());
  for (size_t i = 0; i < used; ++i) {
    const uint32_t texture = series.firstTexture + static_cast<uint32_t>(i);
    r.writeTexture(texture, series.moments[i].bricks.view, r.linearSampler);
    r.writeTexture(texture + 3, series.moments[i].wind.view, r.textureSampler);
  }
  constexpr uint32_t kRead[] = {0, 3, 4, 5, 7, 11}; // the sun depth, the filtered light, the air, the room, the glow
  for (uint32_t i = 0; i < std::size(kRead); ++i) {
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
  series.placed = false;
  series.drawable = false;
  series.lightCleared = false;
  series.lightStarted = false;
  series.lightCount = 0;
  series.idle = 0;
  return true;
}

// The GPU must be done with it. What it held is given back on a thread of its own.
void Renderer::Impl::dropCloudSeries(GrownSeries &series) {
  if (series.making.valid()) {
    series.making.get();
  }
  for (CloudMoment &moment : series.moments) {
    if (moment.loading.valid()) { // it writes where the moment is now
      moment.loading.wait();
    }
  }
  std::erase_if(cloudsLeaving, [](const std::future<void> &one) {
    return one.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  });
  cloudsLeaving.push_back(std::async(
      std::launch::async, [this, moments = std::move(series.moments), light = series.light]() mutable {
        for (CloudMoment &moment : moments) {
          if (moment.buffer.buffer != VK_NULL_HANDLE) {
            destroyImage(moment.bricks);
            destroyImage(moment.wind);
            destroyBuffer(moment.buffer);
            destroyBuffer(moment.staging);
          }
        }
        for (Image &image : light) {
          if (image.image != VK_NULL_HANDLE) {
            destroyImage(image);
          }
        }
      }));
  series.moments = {};
  series.light = {};
  series.resident = series.drawable = series.lightStarted = false;
}

void Renderer::Impl::destroyCloudVolume() {
  for (GrownSeries &series : grownSkies) {
    dropCloudSeries(series);
    cloudsLeaving.clear(); // each waits for its end
    const uint32_t texture = series.firstTexture;
    series = {};
    series.firstTexture = texture;
  }
  grownFamilies.clear();
  if (cloudLightPipeline != VK_NULL_HANDLE) {
    destroyPipeline(device.device, cloudLightPipeline);
    destroyPipeline(device.device, cloudLightFilterPipeline);
    destroyPipeline(device.device, cloudLightAirPipeline);
    destroyPipeline(device.device, cloudRoomPipeline);
    vkDestroyPipelineLayout(device.device, cloudLightLayout, nullptr);
    vkDestroyDescriptorPool(device.device, cloudLightPool, nullptr);
    vkDestroyDescriptorSetLayout(device.device, cloudLightSetLayout, nullptr);
    cloudLightPipeline = VK_NULL_HANDLE;
  }
  clouds.grownLayers = 0;
}

// Before anything that reads the clouds' light: what can't wait. Skies without any
// yet, or under a sun that jumped, and all of them while the clock runs fast; the
// rest of it is workOnCloudLight's.
void Renderer::Impl::startCloudLight(VkCommandBuffer cmd, const FrameData &frame, Vec3 sunDirection) {
  constexpr double kFast = 0.05; // s of the clouds' a frame
  const bool fast = std::abs(cloudSeconds - cloudSecondsBefore) > kFast;
  cloudSecondsBefore = cloudSeconds;
  cloudLightSun = sunDirection;
  // What the last frame worked on.
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
  for (uint32_t i = 0; i < grownSkies.size(); ++i) {
    GrownSeries &series = grownSkies[i];
    if (!series.resident || !series.drawable || series.idle > 0) {
      continue;
    }
    if (!series.lightCleared) {
      clearCloudLight(cmd, series);
    }
    if (series.airSeconds < 0.0 || (fast && std::abs(cloudSeconds - series.airSeconds) >= kAirAge)) {
      for (series.airStage = 0; series.airStage < kAirStages;) {
        updateCloudAir(cmd, frame, i, true);
      }
      series.airStage = 0;
    }
    // A sun that jumped (cosine of 2 degrees) leaves nothing worth keeping.
    if (dot(sunDirection, series.lightSun) < 0.9994f) {
      series.lightCount = series.lightPart = 0;
      series.lightStarted = false;
    }
    if (!series.lightStarted && !series.joining) {
      drawCloudLight(cmd, frame, i, true);
    }
  }
}

// The light's daily work, a share a frame, beside passes that read it: what they
// find is a cell as it was or as it becomes, and either will do. Without barriers,
// so that it fills the time those leave.
// How much there is to light in a sky, in cells that hold cloud: clear ones are
// passed over.
float Renderer::Impl::lightWork(const GrownSeries &series) {
  constexpr float kClear = 0.04f;
  const GpuCloudVolume &head = series.head;
  const CloudVolumeLevel &fine = head.levels[0];
  const float cells = static_cast<float>(head.lightAcross) * static_cast<float>(head.lightAcross) *
                      static_cast<float>(head.lightUp);
  const float brick = 512.0f * fine.cell * fine.cell * fine.cellUp;
  const float cloudy = static_cast<float>(series.fineBricks) * brick /
                       (head.lightCell * head.lightCell * head.lightCellUp);
  return kClear * cells + std::min(cloudy, cells);
}

void Renderer::Impl::workOnCloudLight(VkCommandBuffer cmd, const FrameData &frame) {
  // Once lit they take turns: clouds change over seconds. One that joins has
  // every second turn, to be done sooner.
  std::array<uint32_t, kMaxCloudSkies> lit{};
  uint32_t count = 0;
  std::optional<uint32_t> joining;
  bool airWorked = false;
  for (uint32_t i = 0; i < grownSkies.size(); ++i) {
    GrownSeries &series = grownSkies[i];
    if (!series.resident || !series.drawable || !series.lightCleared || series.idle > 0) {
      continue;
    }
    if (!airWorked && (series.airStage > 0 || std::abs(cloudSeconds - series.airSeconds) >= kAirAge)) {
      airWorked = true; // one a frame
      updateCloudAir(cmd, frame, i, false);
      series.airStage %= kAirStages;
    }
    if (series.lightStarted) {
      lit[count++] = i;
    } else if (series.joining && !joining) {
      joining = i;
    }
  }
  if (joining && (count == 0 || lightTurn % 2 == 0)) {
    drawCloudLight(cmd, frame, *joining, false);
  } else if (count > 0) {
    // Every frame as much work: a sky with more to light is cut into more parts, and
    // has its turn as much more often. One of five took 4 ms in every fifth frame.
    float all = 0.0f;
    uint32_t next = lit[0];
    for (uint32_t k = 0; k < count; ++k) {
      all += lightWork(grownSkies[lit[k]]);
      if (grownSkies[lit[k]].lightDone < grownSkies[next].lightDone) {
        next = lit[k];
      }
    }
    const float turns = std::max(1.0f / (cloudSettings.lightRate * cloudFrameSeconds), kLeastLightTurns);
    GrownSeries &series = grownSkies[next];
    if (series.lightPart == 0) {
      series.lightParts = std::clamp(static_cast<uint32_t>(std::ceil(turns * lightWork(series) / all)), 1u,
                                     kMostLightParts);
    }
    // One that was away doesn't make up for it.
    const double least = series.lightDone;
    for (uint32_t k = 0; k < count; ++k) {
      grownSkies[lit[k]].lightDone = std::min(grownSkies[lit[k]].lightDone, least + 1.0);
    }
    series.lightDone = least + 1.0 / series.lightParts;
    drawCloudLight(cmd, frame, next, false);
  }
}

void Renderer::Impl::bindCloudLight(VkCommandBuffer cmd, const GrownSeries &series) {
  const VkDescriptorSet sets[] = {series.lightSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, cloudLightLayout, 0, 2, sets, 0,
                          nullptr);
}

// Over `cells`; what it wrote is readable after with `wait`.
void Renderer::Impl::dispatchCloudLight(VkCommandBuffer cmd, VkPipeline pipeline,
                                        const CloudLightConstants &push, VkExtent3D cells, bool wait) {
  const auto groups = [](uint32_t n) { return (n + kLightGroup - 1) / kLightGroup; };
  vkCmdPushConstants(cmd, cloudLightLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
  vkCmdDispatch(cmd, groups(cells.width), groups(cells.height), groups(cells.depth));
  if (!wait) {
    return;
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT |
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
}

// The next stage of bringing up to now the clouds on their light's grid, the blocks
// that hold any, and how far from them clear air reaches: what rays read to jump
// it. Each stage reads what those before it wrote, so without `wait` a frame has
// but one.
void Renderer::Impl::updateCloudAir(VkCommandBuffer cmd, const FrameData &frame, uint32_t which, bool wait) {
  GrownSeries &series = grownSkies[which];
  bindCloudLight(cmd, series);
  CloudLightConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  push.sky = which;
  const auto over = [&](uint32_t wide) {
    const auto cells = [&](uint32_t n) { return (n + wide - 1) / wide; };
    return VkExtent3D{cells(series.lightExtent.width), cells(series.lightExtent.height),
                      cells(series.lightExtent.depth)};
  };
  if (series.airStage == 0) {
    series.airSeconds = cloudSeconds;
    dispatchCloudLight(cmd, cloudLightAirPipeline, push, series.lightExtent, wait);
  } else {
    if (series.airStage == 1) {
      push.pass = 1;
      dispatchCloudLight(cmd, cloudLightAirPipeline, push, over(kAirBlock), wait);
    }
    push.weight = series.head.lightCellUp / series.head.lightCell;
    push.pass = series.airStage - 1;
    dispatchCloudLight(cmd, cloudRoomPipeline, push, over(2), wait);
  }
  ++series.airStage;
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
  series.airSeconds = -1.0;
}

void Renderer::Impl::drawCloudLight(VkCommandBuffer cmd, const FrameData &frame, uint32_t which, bool wait) {
  GrownSeries &series = grownSkies[which];
  // Once lit it stays so: moving clouds hold the count low, which isn't a start.
  const uint32_t first = series.joining ? kJoinedLight : kFirstLight;
  series.lightStarted = series.lightCount > 0 && (series.lightStarted || series.lightCount >= first);
  const bool gathering = !series.lightStarted;
  if (!gathering) {
    series.joining = false;
  }
  const bool starting = gathering && !series.joining; // all at once: nothing else to show
  if (dot(cloudLightSun, series.lightSun) < 0.9999995f) { // 0.06 degrees
    series.lightCount = std::min(series.lightCount, kMovedLightMemory);
    series.lightSun = cloudLightSun;
  }
  const bool moving = grownGpu.skies[which].phase >= 0.0f;
  if (moving && !gathering) {
    series.lightCount = static_cast<uint32_t>(cloudSettings.lightMemory);
  } else if (series.lightCount >= kLightMemory) {
    return; // settled: nothing changes until the sun moves
  }
  if (series.lightPart == 0 && (!moving || gathering)) { // else workOnCloudLight's
    series.lightParts = starting ? 1 : kLeastLightParts;
  }
  bindCloudLight(cmd, series);
  CloudLightConstants push;
  push.sceneBuffer = frame.sceneBuffer.address;
  push.sky = which;
  push.share = series.lightParts;
  push.pass = series.lightPass * push.share + series.lightPart;
  const VkExtent3D cells{(series.lightExtent.width + push.share - 1) / push.share, series.lightExtent.height,
                         series.lightExtent.depth}; // whose turn it is
  push.sunOnly = 1;
  dispatchCloudLight(cmd, cloudLightPipeline, push, cells, wait);
  push.sunOnly = 0;
  for (uint32_t i = 0; i < (starting ? kFirstLightPasses : 1u); ++i) {
    push.pass = series.lightPass * push.share + series.lightPart;
    if (++series.lightPart == series.lightParts) {
      series.lightPart = 0;
      ++series.lightPass;
      ++series.lightCount;
    }
    // Later passes hold more bounces, so they count for more than an even mean.
    push.weight = 2.0f / static_cast<float>(series.lightCount + (starting ? 1 : 2));
    dispatchCloudLight(cmd, cloudLightPipeline, push, cells, wait);
    constexpr float kGlowFrom = 0.5f; // must match cloud_volume.glsl
    push.sunOnly = cloudLightSun.y < kGlowFrom ? 0 : 1;
    dispatchCloudLight(cmd, cloudLightFilterPipeline, push, cells, wait);
    push.sunOnly = 0;
  }
}

} // namespace meridian
