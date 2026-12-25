#include "land_stands.h"
#include "renderer_impl.h"
#include <meridian/math/half.h>
#include "renderer_records.h"
#include "pipeline_registry.h"

#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>
#include <basisu_enc.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <iostream>
#include <span>
#include <stdexcept>

namespace meridian {

namespace {

} // namespace

float halfToFloat(uint16_t h) {
  const uint32_t sign = uint32_t{h & 0x8000u} << 16;
  const uint32_t exponent = (h >> 10) & 0x1f;
  const uint32_t mantissa = h & 0x3ff;
  if (exponent == 0) {
    const float subnormal = std::ldexp(static_cast<float>(mantissa), -24);
    return sign ? -subnormal : subnormal;
  }
  const uint32_t bits =
      exponent == 31 ? sign | 0x7f800000u | (mantissa << 13)
                     : sign | ((exponent + 112) << 23) | (mantissa << 13);
  return std::bit_cast<float>(bits);
}

namespace {

// Portable Float Map: RGB float, rows bottom to top; a negative scale means
// little-endian, which the host is.
// `channels` per texel in `texels`; missing ones of RGB are written as 0.
template <typename Texel, typename ToFloat>
bool savePfm(const std::filesystem::path &path, VkExtent2D extent,
             const Texel *texels, ToFloat toFloat, uint32_t channels = 4) {
  std::FILE *file = std::fopen(path.c_str(), "wb");
  if (!file) {
    return false;
  }
  std::fprintf(file, "PF\n%u %u\n-1.0\n", extent.width, extent.height);
  std::vector<float> row(size_t{extent.width} * 3);
  for (uint32_t y = extent.height; y-- > 0;) {
    for (uint32_t x = 0; x < extent.width; ++x) {
      for (uint32_t c = 0; c < 3; ++c) {
        row[x * 3 + c] =
            c < channels ? toFloat(texels[(size_t{y} * extent.width + x) * channels + c]) : 0.0f;
      }
    }
    std::fwrite(row.data(), sizeof(float), row.size(), file);
  }
  const bool written = !std::ferror(file);
  return std::fclose(file) == 0 && written;
}

GpuGrade toGpu(const Grade &grade) {
  GpuGrade gpu;
  const std::array<float, 9> wb =
      whiteBalanceMatrix(grade.temperatureKelvin, grade.tint);
  for (int row = 0; row < 3; ++row) {
    for (int column = 0; column < 3; ++column) {
      gpu.whiteBalance[row][column] = wb[row * 3 + column];
    }
  }
  const Vec3 cdl[] = {grade.slope, grade.offset, grade.power};
  float *targets[] = {gpu.slope, gpu.offset, gpu.power};
  for (int i = 0; i < 3; ++i) {
    targets[i][0] = cdl[i].x;
    targets[i][1] = cdl[i].y;
    targets[i][2] = cdl[i].z;
  }
  gpu.exposureScale = std::exp2(grade.exposureEv);
  gpu.contrast = grade.contrast;
  gpu.saturation = grade.saturation;
  gpu.highlightChroma = grade.highlightChroma;
  gpu.straight = grade.straight;
  gpu.hueHold = grade.hueHold;
  gpu.depth = grade.depth;
  gpu.peak = grade.peak;
  const std::pair<const HueBand *, float> bands[] = {
      {&grade.greens, kGreensHue},
      {&grade.blues, kBluesHue},
      {&grade.browns, kBrownsHue}};
  for (int i = 0; i < 3; ++i) {
    gpu.bands[i][0] = bands[i].second;
    gpu.bands[i][1] = kHueBandHalfWidth;
    gpu.bands[i][2] = bands[i].first->hueShiftDegrees;
    gpu.bands[i][3] = bands[i].first->saturation;
  }
  return gpu;
}

// Largest difference between the baked LUT (RGBA16F) and the CPU reference.
float gradeLutDifference(const Grade &grade, const uint16_t *rgba) {
  const std::vector<std::array<float, 4>> reference = bakeGradeLut(grade);
  float worst = 0.0f;
  for (size_t i = 0; i < reference.size(); ++i) {
    for (size_t c = 0; c < 3; ++c) {
      const float d = std::abs(halfToFloat(rgba[i * 4 + c]) - reference[i][c]);
      if (std::isnan(d) || d > worst) { // NaN sticks, so it fails the check
        worst = d;
      }
    }
  }
  return worst;
}

// The GPU LUT with the highlight chroma raise on, against the CPU reference,
// in the raise's own terms. Where the reference doesn't raise (it equals the
// strength-0 bake), the strength-0 tolerance (kGradeLutTolerance, linear).
// Where it does (display OKLab L >= kHighlightChromaLightness[0]): L kept to
// kRaiseOklabTolerance, and outside the chroma fade-in band, OKLab (a, b) to
// that times (2k - 1), k = the raise's chroma scale: AgX's rounding of a, b
// is scaled by k, and k itself moves with the rounding of C by at most
// (k - 1) times it. Inside the band the gain is the fade's slope (unbounded
// by k), so only L is compared there. Returns false on a failure.
constexpr float kGradeLutTolerance = 2e-3f;
// kGradeLutTolerance in OKLab units where the raise acts (L >= 0.55):
// dL / dY = 1 / (3 L^2) <= 1.1 there.
constexpr float kRaiseOklabTolerance = 2.2e-3f;

bool gradeLutRaiseCheck(const Grade &grade, const uint16_t *rgba) {
  Grade plainGrade = grade;
  plainGrade.highlightChroma = 0.0f;
  const std::vector<std::array<float, 4>> plain = bakeGradeLut(plainGrade);
  const std::vector<std::array<float, 4>> raised = bakeGradeLut(grade);
  float worstUnraised = 0.0f, worstL = 0.0f, worstAb = 0.0f;
  for (size_t i = 0; i < raised.size(); ++i) {
    const Vec3 gpu{halfToFloat(rgba[i * 4]), halfToFloat(rgba[i * 4 + 1]),
                   halfToFloat(rgba[i * 4 + 2])};
    const Vec3 cpu{raised[i][0], raised[i][1], raised[i][2]};
    const Vec3 cpuPlain{plain[i][0], plain[i][1], plain[i][2]};
    if (cpu.x == cpuPlain.x && cpu.y == cpuPlain.y && cpu.z == cpuPlain.z) {
      const float d = std::max({std::abs(gpu.x - cpu.x), std::abs(gpu.y - cpu.y),
                                std::abs(gpu.z - cpu.z)});
      worstUnraised = std::isnan(d) ? d : std::max(worstUnraised, d);
      continue;
    }
    const Vec3 labGpu = rec709ToOklab(gpu), labCpu = rec709ToOklab(cpu);
    const Vec3 labPlain = rec709ToOklab(cpuPlain);
    const float dL = std::abs(labGpu.x - labCpu.x);
    worstL = std::isnan(dL) ? dL : std::max(worstL, dL);
    const float plainChroma = std::hypot(labPlain.y, labPlain.z);
    if (plainChroma >= kHighlightChromaMinChroma[1]) {
      const float k = std::hypot(labCpu.y, labCpu.z) / plainChroma;
      const float ratio = std::hypot(labGpu.y - labCpu.y, labGpu.z - labCpu.z) /
                          (kRaiseOklabTolerance * (2.0f * k - 1.0f));
      worstAb = std::isnan(ratio) ? ratio : std::max(worstAb, ratio);
    }
  }
  std::printf("grade LUT raise check: unraised max diff %g, raised L max diff %g, "
              "raised (a, b) max diff %g of its bound\n",
              worstUnraised, worstL, worstAb);
  return worstUnraised <= kGradeLutTolerance && worstL <= kRaiseOklabTolerance && worstAb <= 1.0f;
}

} // namespace

// Writes the CPU instance list to the GPU instance table. The table is
// shared by both frames in flight, so the copy waits for the previous
// frame's reads.
void Renderer::Impl::uploadInstances(VkCommandBuffer cmd, FrameData &frame) {
  if (instances.empty()) {
    return;
  }
  const VkDeviceSize bytes = instances.size() * sizeof(InstanceData);
  std::memcpy(frame.instanceStaging.mapped, instances.data(), bytes);
  check(vmaFlushAllocation(allocator, frame.instanceStaging.allocation, 0, bytes),
        "vmaFlushAllocation");

  constexpr VkPipelineStageFlags2 kReaders =
      VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  memoryBarrier(cmd, kReaders, 0, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT);
  VkBufferCopy copy{0, 0, bytes};
  vkCmdCopyBuffer(cmd, frame.instanceStaging.buffer, instanceTable.buffer, 1,
                  &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT,
                VK_ACCESS_2_TRANSFER_WRITE_BIT, kReaders,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
}

// Builds the TLAS over all there is (including what lies outside the view: it still casts shadows
// into it): the hand-placed instances, copied from the frame's staging, the land's tiles, what has
// left the land and what stands on it. Both frames in flight share it, so the build waits for earlier
// frames' ray queries and builds, and the barrier after it covers every
// later frame on the queue.
void Renderer::Impl::buildTlas(VkCommandBuffer cmd, FrameData &frame) {
  auto *tlasInstances = static_cast<VkAccelerationStructureInstanceKHR *>(
      frame.instanceBuffer.mapped);
  for (size_t i = 0; i < instances.size(); ++i) {
    const GpuMesh &mesh = meshes[instances[i].meshIndex];
    const Mat4 &m = instances[i].transform;
    VkAccelerationStructureInstanceKHR instance{};
    // Vulkan wants a row-major 3x4 matrix; Mat4 is column-major.
    for (int row = 0; row < 3; ++row) {
      for (int column = 0; column < 4; ++column) {
        instance.transform.matrix[row][column] = m.m[column][row];
      }
    }
    instance.instanceCustomIndex = static_cast<uint32_t>(i);
    instance.mask = mesh.alphaMode == AlphaMode::Blend ? kNonCasterMask : kShadowCasterMask | kWholeMask;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = mesh.blas.address;
    tlasInstances[i] = instance;
  }
  check(vmaFlushAllocation(allocator, frame.instanceBuffer.allocation, 0,
                           VK_WHOLE_SIZE),
        "vmaFlushAllocation");

  VkMemoryBarrier2 barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                         VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
  barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR |
                         VK_PIPELINE_STAGE_2_COPY_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR |
                          VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR |
                          VK_ACCESS_2_TRANSFER_WRITE_BIT;
  VkDependencyInfo dependency{};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.memoryBarrierCount = 1;
  dependency.pMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dependency);
  if (!instances.empty()) {
    constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
    const VkBufferCopy copy{0, 0, instances.size() * kRecord};
    vkCmdCopyBuffer(cmd, frame.instanceBuffer.buffer, tlasRecords.buffer, 1, &copy);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                  VK_ACCESS_2_SHADER_READ_BIT);
  }

  VkAccelerationStructureGeometryKHR geometry{};
  geometry.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
  geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  geometry.geometry.instances.sType =
      VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
  geometry.geometry.instances.data.deviceAddress = tlasRecords.address;

  VkAccelerationStructureBuildGeometryInfoKHR build{};
  build.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
  build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_BUILD_BIT_KHR; // made anew each frame; rays are no slower in it
  build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  build.dstAccelerationStructure = tlas.handle;
  build.geometryCount = 1;
  build.pGeometries = &geometry;
  build.scratchData.deviceAddress = tlasScratch.address;

  VkAccelerationStructureBuildRangeInfoKHR range{};
  range.primitiveCount = static_cast<uint32_t>(instances.size());
  range.primitiveCount += copyLandRecords(cmd, static_cast<uint32_t>(frameNumber % kFramesInFlight), range.primitiveCount);
  if (stands && landOn && landSettings.stands) {
    range.primitiveCount += stands->recordLoose(cmd, static_cast<uint32_t>(frameNumber % kFramesInFlight), range.primitiveCount, landEye);
    range.primitiveCount += stands->record(cmd, static_cast<uint32_t>(frameNumber % kFramesInFlight), range.primitiveCount, landEye);
  }
  const VkAccelerationStructureBuildRangeInfoKHR *ranges = &range;
  {
    DriverLeakScope driverLeak;
    dispatch.cmdBuildAccelerationStructuresKHR(cmd, 1, &build, &ranges);
  }
  if (records) {
    records->copy(*this, cmd, range.primitiveCount);
  }

  barrier.srcStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
  barrier.srcAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
  // Compute too: the reference path tracer traces the TLAS in the same frame.
  barrier.dstStageMask =
      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR;
  vkCmdPipelineBarrier2(cmd, &dependency);
}

void Renderer::beginOverlay() {
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplGlfw_NewFrame();
  // The swapchain is sized to the monitor mode when fullscreen, while GLFW
  // can still report the window's tiled size (Window::framebufferSize):
  // scale the overlay to the swapchain so it covers the whole image, with
  // the mouse still in window coordinates.
  ImGuiIO &io = ImGui::GetIO();
  if (io.DisplaySize.x > 0.0f && io.DisplaySize.y > 0.0f) {
    io.DisplayFramebufferScale =
        ImVec2(static_cast<float>(impl_->swapchain.extent.width) / io.DisplaySize.x,
               static_cast<float>(impl_->swapchain.extent.height) / io.DisplaySize.y);
  }
  ImGui::NewFrame();
  impl_->overlayPending = true;
}

float Renderer::cpuWaitMs() const { return impl_->cpuWaitMs; }

float Renderer::gpuFrameMs() const { return impl_->gpuFrameMs; }

std::span<const PassTime> Renderer::gpuPassTimes() const {
  return {impl_->passTimes.data(), impl_->passTimeCount};
}

void Renderer::setGrade(const Grade &grade) {
  impl_->grade = grade;
  impl_->gradeDirty = true;
}

void Renderer::setBloom(const Bloom &bloom) {
  impl_->bloom = {std::clamp(bloom.intensity, 0.0f, 1.0f),
                  std::clamp(bloom.scatter, 0.0f, 1.0f)};
}

void Renderer::setEffects(const Effects &effects) {
  impl_->effects = effects;
  impl_->effects.cloudOutline = std::clamp(effects.cloudOutline, 0.0f, 3.0f);
  impl_->effects.cloudBaseLight = std::clamp(effects.cloudBaseLight, 0.0f, 2.0f);
  impl_->effects.cloudCirrusBreakup = std::clamp(effects.cloudCirrusBreakup, 0.0f, 1.0f);
  impl_->effects.cloudCells = std::clamp(effects.cloudCells, 0, 3);
  impl_->effects.cloudFlatBase = std::clamp(effects.cloudFlatBase, 0.0f, 1.0f);
  impl_->effects.cloudForwardDiffuse = std::clamp(effects.cloudForwardDiffuse, 0.0f, 1.0f);
  impl_->effects.cloudCirrusVeil = std::clamp(effects.cloudCirrusVeil, 0.0f, 1.0f);
  impl_->effects.cloudShadowStrength = std::clamp(effects.cloudShadowStrength, 0.0f, 1.0f);
  impl_->effects.aerialDistanceScale = std::clamp(effects.aerialDistanceScale, 0.0f, 4.0f);
}

void Renderer::setSettings(const RendererSettings &next) {
  if (next.effects != impl_->effects) { // a plain copy and clamp: cheap even every frame
    setEffects(next.effects);
  }
  impl_->pathBounces = next.pathBounces;
  impl_->pathSamples = next.pathSamples;
  impl_->pathCap = next.pathCap;
  impl_->pathMotionSharpness = next.pathMotionSharpness;
  impl_->pathSharpness = next.pathSharpness;
  impl_->pathMemory = next.pathMemory;
  impl_->plantsMove = next.plantsMove;
  impl_->jitter = next.jitter;
  impl_->plantWind = next.plantWind;
  impl_->landSettings = next.land;
  impl_->exposure = next.exposure;
  impl_->eye = next.eye;
  impl_->screen = next.screen;
  impl_->cloudSettings = next.cloudSettings;
}

RendererSettings Renderer::settings() const {
  RendererSettings s;
  s.effects = impl_->effects;
  s.pathBounces = impl_->pathBounces;
  s.pathSamples = impl_->pathSamples;
  s.pathCap = impl_->pathCap;
  s.pathMotionSharpness = impl_->pathMotionSharpness;
  s.pathSharpness = impl_->pathSharpness;
  s.pathMemory = impl_->pathMemory;
  s.eye = impl_->eye;
  s.screen = impl_->screen;
  s.plantsMove = impl_->plantsMove;
  s.jitter = impl_->jitter;
  s.plantWind = impl_->plantWind;
  s.land = impl_->landSettings;
  s.exposure = impl_->exposure;
  s.cloudSettings = impl_->cloudSettings;
  return s;
}

void Renderer::Impl::setAaSettings(const AaSettings &settings) {
  if (!(settings.renderScale > 0.0f && settings.renderScale <= 1.0f)) {
    throw std::invalid_argument("renderScale must be in (0, 1]");
  }
  aaSettings = settings;
  if (aaSettings.method != AaMethod::Dlss || !upscalerProvider) {
    aaSettings.method = AaMethod::Taa;
    aaSettings.rayReconstruction = false;
    return;
  }
  if (aaSettings.rayReconstruction && !upscalerProvider->supports(aaSettings)) {
    std::cout << "DLSS Ray Reconstruction unavailable; using Super Resolution\n";
    aaSettings.rayReconstruction = false;
  }
  if (!upscalerProvider->supports(aaSettings)) {
    std::cout << "DLSS unavailable: NGX reports no Super Resolution; using TAA\n";
    aaSettings.method = AaMethod::Taa;
  }
}

void Renderer::setWeather(const Weather &weather) {
  const WeatherState &state = weather.current();
  GpuWind &wind = impl_->wind;
  impl_->air = airOf(weather, 0.0f); // updateWind knows the sun
  wind.direction[0] = state.wind.direction.x;
  wind.direction[1] = state.wind.direction.z;
  wind.speed10m = state.wind.speed10m;
  wind.gustiness = state.wind.gustiness;
  wind.offset[0] = impl_->air.offsetX;
  wind.offset[1] = impl_->air.offsetZ;
  wind.travel = impl_->air.travel;
  wind.time = static_cast<float>(std::fmod(weather.time(), kWindTimePeriod));

  GpuClouds &clouds = impl_->clouds;
  const Vec3 cloudOffset = weather.windOffsetModulo(kCloudWindAltitude, kCloudNoisePeriod);
  clouds.windOffset[0] = cloudOffset.x;
  clouds.windOffset[1] = cloudOffset.z;
  // The displacement since last frame, from offsets wrapped by a short
  // period (precise in float, reduced in double) rather than by
  // differencing the noise offsets, which jump where they wrap.
  constexpr double kDisplacementPeriod = 4096.0;
  const Vec3 local = weather.windOffsetModulo(kCloudWindAltitude, kDisplacementPeriod);
  for (int i = 0; i < 2; ++i) {
    const float now = i == 0 ? local.x : local.z;
    const double moved = std::remainder(double{now} - impl_->cloudWindLocal[i],
                                        kDisplacementPeriod);
    clouds.windDisplacement[i] = impl_->cloudWindLocalValid ? static_cast<float>(moved) : 0.0f;
    impl_->cloudWindTravel[i] += clouds.windDisplacement[i];
    impl_->cloudWindLocal[i] = now;
  }
  impl_->cloudWindLocalValid = true;
  clouds.time = static_cast<float>(
      std::fmod(weather.time() / kWeatherCellLifetime, double{kWeatherTimePeriod}));

  // The layer at the camera, as cloudLayer (clouds.glsl) with the tallest
  // towers; from last frame's position (cameraInCloudLayer's margin covers
  // the lag).
  const WeatherState here = weather.stateAt(impl_->previousCameraPosition);
  const float type = std::clamp(here.type, 0.0f, 1.0f);
  clouds.groundCoverage = here.coverage;
  clouds.shadowStrength = impl_->effects.cloudShadowStrength;
  // Every reader of the weather noise (the map, its fallback, the shadow
  // map, the sky capture) takes the cell from here, so the shadows sit
  // under the clouds seen; a power of two keeps the noise periodic.
  clouds.weatherCell = static_cast<float>(kWeatherCell >> impl_->effects.cloudCells);
  impl_->cameraCloudLayer[0] = std::lerp(kStratusBottom, kCumulusBottom, type);
  impl_->cameraCloudLayer[1] = std::lerp(kStratusTop, kCumulusTop, type);

  impl_->weatherNow = weather; // draw places the grown clouds, knowing the camera

  GpuWeather &gpu = impl_->weather;
  gpu.coverage = state.coverage;
  gpu.type = state.type;
  gpu.precipitation = state.precipitation;
  const std::span<const WeatherHistorySample> history = weather.history();
  gpu.historyCount = static_cast<uint32_t>(history.size());
  for (size_t i = 0; i < history.size(); ++i) {
    impl_->weatherHistory[i] = {static_cast<float>(history[i].travel - weather.travel()),
                                history[i].coverage, history[i].type, history[i].precipitation};
  }
}

void Renderer::setCloudsEnabled(bool enabled) { impl_->cloudsEnabled = enabled; }

void Renderer::requestCapture(const std::filesystem::path &path, CaptureSource source) {
  (source == CaptureSource::Display
       ? impl_->capturePath
       : impl_->attachmentCapturePaths[static_cast<size_t>(source) - 1]) = path;
}

uint32_t Renderer::validationErrorCount() const { return validationErrors; }

ShaderReload Renderer::buildChangedShaders() { return buildChangedPipelines(); }

void Renderer::applyShaders() {
  Impl &r = *impl_;
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  swapChangedPipelines();
  r.builtAtmosphere.reset();
  r.gradeDirty = true;
  r.terrainShadowValid = false;
}

void Renderer::cut() {
  Impl &r = *impl_;
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  r.historyValid = false;
  r.cloudWindLocalValid = false;
  r.cloudWindTravel[0] = r.cloudWindTravel[1] = 0.0;
  r.previousCameraPosition = {};
  r.terrainShadowValid = false;
  r.cutFrame = r.frameNumber;
  r.radianceStale = true;
  r.cloudShadeStale = true;
  for (Impl::GrownFamily &family : r.grownFamilies) {
    family.cover.restart();
  }
  r.resetExposure();
}

namespace {

GpuNight nightToGpu(const Lighting &lighting, const MainLight &light) {
  GpuNight night;
  night.otherDirection = light.otherDirection;
  night.other = light.other;
  night.sunDirection = lighting.sunDirection;
  night.moonIsMain = light.moon ? 1 : 0;
  const auto relative = [&](Vec3 c) {
    return Vec3{c.x / light.illuminance.x, c.y / light.illuminance.y, c.z / light.illuminance.z};
  };
  const Moon &moon = lighting.moon;
  if (dot(moon.direction, moon.direction) > 0.0f) {
    night.moonDirection = normalize(moon.direction);
    night.moonRadius = moon.angularRadius;
    const float disk = 3.14159265f * moon.angularRadius * moon.angularRadius;
    night.moonLuminance = relative(moon.fullIlluminance) * (1.0f / disk);
  }
  if (lighting.sunDirection.y < 0.0f) {
    night.airglow = relative(lighting.night.airglow);
    night.stars = lighting.night.stars / light.illuminance.y;
    night.milkyWay = lighting.night.milkyWay / light.illuminance.y;
  }
  night.pole = normalize(lighting.night.pole);
  night.turn = lighting.night.turn;
  return night;
}

} // namespace

// Before a frame: once, what loading left on the GPU.
void Renderer::Impl::beforeFrame() {
  if (loadPrinted) {
    return;
  }
  // The VRAM gate's resident figure: everything loaded.
  loadPrinted = true;
  const MemoryUse use = memoryUse();
  std::printf("Loaded: resident %.0f MiB device memory allocated (all heaps %.0f MiB)\n",
              use.deviceLocal / double(1 << 20), use.all / double(1 << 20));
  std::string shares;
  for (const MemoryShare &share : memory.shares()) {
    char text[96];
    std::snprintf(text, sizeof(text), "%s%s %.0f", shares.empty() ? "" : ", ", share.owner.c_str(), share.mib);
    shares += text;
  }
  std::printf("Loaded, MiB: %s\n", shares.c_str());
}

void Renderer::draw(const Camera &camera, const Lighting &lighting,
                    float deltaSeconds) {
  impl_->cloudFrameSeconds = std::lerp(impl_->cloudFrameSeconds, std::clamp(deltaSeconds, 1e-3f, 0.1f), 0.1f);
  VkDevice dev = impl_->device.device;
  impl_->beforeFrame();

  int width = 0;
  int height = 0;
  impl_->windowSize->framebufferSize(width, height);
  // An early return still has to close the ImGui frame beginOverlay() opened.
  auto abandonOverlay = [&] {
    if (impl_->overlayPending) {
      impl_->overlayPending = false;
      ImGui::EndFrame();
    }
  };
  if (width == 0 || height == 0) {
    abandonOverlay();
    return;
  }

  // Wayland never reports the swapchain as out of date on resize, so the
  // size has to be compared by hand.
  if (impl_->swapchainOutOfDate ||
      static_cast<uint32_t>(width) != impl_->swapchain.extent.width ||
      static_cast<uint32_t>(height) != impl_->swapchain.extent.height) {
    check(vkDeviceWaitIdle(dev), "vkDeviceWaitIdle");
    impl_->destroySwapchain();
    impl_->createSwapchain();
  }
  impl_->updateDebugTargets();

  const uint32_t frameSlot =
      static_cast<uint32_t>(impl_->frameNumber % kFramesInFlight);
  FrameData &frame = impl_->frames[frameSlot];
  const auto waitStart = std::chrono::steady_clock::now();
  check(vkWaitForFences(dev, 1, &frame.renderFence, VK_TRUE, UINT64_MAX),
        "vkWaitForFences");
  const auto fenceDone = std::chrono::steady_clock::now();
  if (impl_->film) {
    impl_->collectFilm(frameSlot);
  }
  if (impl_->weatherNow) {
    impl_->placeGrownClouds(*impl_->weatherNow, camera.position, lighting.sunDirection);
  }

  // Once each slot has been submitted, the fence guarantees its previous
  // timestamps are written.
  uint64_t timestamps[kMaxPassTimes + 1] = {};
  const uint32_t slotPasses = impl_->slotPassCount[frameSlot];
  const uint32_t timestampCount = slotPasses + 1;
  if (impl_->frameNumber >= kFramesInFlight &&
      vkGetQueryPoolResults(dev, impl_->timestampPool,
                            frameSlot * (kMaxPassTimes + 1), timestampCount,
                            sizeof(timestamps), timestamps, sizeof(uint64_t),
                            VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
    const float msPerTick = impl_->timestampPeriodNs * 1e-6f;
    impl_->passTimeCount = slotPasses;
    for (uint32_t i = 0; i < slotPasses; ++i) {
      impl_->passTimes[i].name = impl_->slotPassNames[frameSlot][i];
      impl_->passTimes[i].ms =
          static_cast<float>(timestamps[i + 1] - timestamps[i]) * msPerTick;
    }
    impl_->gpuFrameMs =
        static_cast<float>(timestamps[slotPasses] - timestamps[0]) *
        msPerTick;
  }

  uint32_t imageIndex = 0;
  const auto acquireStart = std::chrono::steady_clock::now();
  VkResult acquired = vkAcquireNextImageKHR(
      dev, impl_->swapchain.swapchain, UINT64_MAX, frame.imageAvailable,
      VK_NULL_HANDLE, &imageIndex);
  const auto acquireDone = std::chrono::steady_clock::now();
  impl_->cpuWaitMs = std::chrono::duration<float, std::milli>(
                         (fenceDone - waitStart) + (acquireDone - acquireStart))
                         .count();
  if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
    impl_->swapchainOutOfDate = true;
    abandonOverlay();
    return;
  }
  if (acquired != VK_SUBOPTIMAL_KHR) {
    check(acquired, "vkAcquireNextImageKHR");
  }

  // Reset only once we know we'll submit, or the next wait never returns.
  check(vkResetFences(dev, 1, &frame.renderFence), "vkResetFences");

  // The scene renders at renderExtent, the resolve and later passes at the
  // display size.
  const VkExtent2D extent = impl_->swapchain.extent;
  const VkExtent2D renderExtent = impl_->renderExtent;
  const Extent render{renderExtent.width, renderExtent.height};
  const Extent display{extent.width, extent.height};
  const float aspect =
      static_cast<float>(extent.width) / static_cast<float>(extent.height);

  // Sub-pixel jitter in render pixels, cycling through Halton(2,3). The
  // temporal resolve turns it into anti-aliasing (and DLSS will need it too).
  const uint32_t phases =
      jitterPhaseCount(render, display, impl_->aaSettings.rayReconstruction);
  const uint32_t phase =
      static_cast<uint32_t>((impl_->frameNumber - impl_->cutFrame) % phases) + 1;
  const float jitterX = impl_->jitter ? halton(phase, 2) - 0.5f : 0.0f;
  const float jitterY = impl_->jitter ? halton(phase, 3) - 0.5f : 0.0f;

  // Camera-relative: the matrices leave out the translation (see
  // SceneBuffer in common.glsl).
  const Mat4 view = camera.viewRotation();
  const Mat4 projection = camera.projection(aspect);
  Mat4 jitteredProjection = projection;
  jitteredProjection.m[2][0] += 2.0f * jitterX / static_cast<float>(renderExtent.width);
  jitteredProjection.m[2][1] += 2.0f * jitterY / static_cast<float>(renderExtent.height);

  SceneData scene;
  scene.viewProjection = jitteredProjection * view;
  scene.currentViewProjection = projection * view;
  // What stops at once must not be sharp at once: that would be seen as a jerk. How fast things some 4 m off went over the screen
  // because of the camera, in pixels a second (as in tonemap.frag).
  float lingers = 0.0f;
  if (impl_->historyValid) {
    const Vec3 way = camera.position - impl_->previousCameraPosition;
    float same = 0.0f; // the trace of the turn from the last view to this one: 1 + 2 cos
    for (int a = 0; a < 3; ++a) {
      for (int b = 0; b < 3; ++b) {
        same += view.m[a][b] * impl_->previousView.m[a][b];
      }
    }
    const float turn = std::acos(std::clamp(0.5f * (same - 1.0f), -1.0f, 1.0f));
    const float speed = (turn + length(way) / 4.0f) * 0.5f * static_cast<float>(extent.width) * projection.m[0][0] / std::max(deltaSeconds, 1e-3f);
    const float t = std::clamp((speed - 45.0f) / (270.0f - 45.0f), 0.0f, 1.0f), now = t * t * (3.0f - 2.0f * t);
    impl_->cameraMoves = std::max(now, impl_->cameraMoves * std::exp(-deltaSeconds / 0.09f));
    lingers = impl_->cameraMoves - now;
  } else {
    impl_->cameraMoves = 0.0f;
  }
  if (!impl_->historyValid) {
    impl_->previousViewProjection = scene.currentViewProjection;
    impl_->previousView = view;
    impl_->previousCameraPosition = camera.position;
    impl_->previousWind = impl_->wind;
  }
  scene.previousViewProjection = impl_->previousViewProjection;
  scene.previousCameraPosition = impl_->previousCameraPosition;
  const float across = 1.0f / projection.m[0][0], upward = 1.0f / projection.m[1][1];
  impl_->noteViewMoved(view, camera.position, 0.5f * static_cast<float>(renderExtent.height) * std::abs(projection.m[1][1]) *
                                                  (1.0f + across * across + upward * upward)); // in a corner, where it is most
  impl_->previousViewProjection = scene.currentViewProjection;
  impl_->previousView = view;
  impl_->previousCameraPosition = camera.position;
  scene.frameIndex = static_cast<uint32_t>(impl_->frameNumber - impl_->cutFrame);
  // Ray Reconstruction wants uncorrelated noise (its integration guide).
  scene.whiteNoise = impl_->aaSettings.rayReconstruction ? 1 : 0;
  const MainLight light = mainLight(lighting.sunDirection, lighting.sunIlluminance,
                                    lighting.sunAngularRadius, lighting.moon);
  // Light remembered from another sun: a jump leaves nothing worth keeping.
  constexpr float kSunJump = 0.99985f; // cosine of a degree
  impl_->sunJumped = dot(light.direction, impl_->mainLightBefore) < kSunJump;
  impl_->mainLightBefore = light.direction;
  impl_->radianceStale = impl_->radianceStale || impl_->sunJumped || light.moon != impl_->moonIsMain;
  if (light.moon != impl_->moonIsMain) { // what is remembered is relative to the other
    impl_->moonIsMain = light.moon;
    impl_->sunJumped = true;
  }
  scene.night = nightToGpu(lighting, light);
  scene.sunDirection = light.direction;
  scene.exposure = impl_->exposureBuffer.address;
  scene.sunIlluminance = light.illuminance;
  scene.cameraPosition = camera.position;
  scene.sunAngularRadius = light.angularRadius;
  scene.skyIrradiance = impl_->skyIrradianceBuffer.address;
  scene.inverseResolution[0] = 1.0f / static_cast<float>(renderExtent.width);
  scene.inverseResolution[1] = 1.0f / static_cast<float>(renderExtent.height);
  scene.mipBias = textureMipBias(render, display);
  scene.atmosphere = toGpu(lighting.atmosphere);
  scene.atmosphere.aerialDistanceScale = impl_->effects.aerialDistanceScale;
  scene.terrain = impl_->terrain;
  scene.view = view;
  scene.projectionScale[0] = projection.m[0][0];
  scene.projectionScale[1] = projection.m[1][1];
  scene.nearPlane = camera.nearPlane;
  scene.tlas = impl_->tlas.address;
  scene.vertices = impl_->vertexPool.address;
  scene.indices = impl_->indexPool.address;
  scene.meshes = impl_->meshTable.address;
  scene.instances = impl_->instanceTable.address;
  scene.materials = impl_->materialBuffer.address;
  impl_->updateTerrainShadow(light.direction, camera.position, frame.sceneBuffer.address, scene);
  impl_->updateWind(frame, lighting.sunDirection);
  scene.wind = impl_->wind;
  scene.previousWind = impl_->previousWind;
  impl_->windBefore = impl_->previousWind.time;
  impl_->previousWind = impl_->wind;
  scene.weather = impl_->weather;
  scene.radiance = impl_->radianceCacheNow();
  if (impl_->rockMaterial == 0) {
    MaterialData rock;
    rock.metallicFactor = 0.0f;
    rock.roughnessFactor = 0.9f;
    impl_->rockMaterial = createMaterial(rock).index;
  }
  if (impl_->beginLand(scene.radiance, impl_->rockMaterial)) {
    scene.terrain.enabled = 3; // must match kMadeTerrain in path_tracing.glsl
  }
  if (impl_->landSettings.grey) {
    scene.terrain.enabled = 2; // must match kGreyTerrain
  }
  scene.weather.history = frame.weatherHistory.address;
  impl_->placeCloudShade(light.direction, camera.position);
  impl_->writeGrownClouds(frame);
  impl_->placeWeatherMap(camera.position);
  impl_->placeCloudShadow(camera.position, light.direction);
  scene.clouds = impl_->clouds;
  std::memcpy(frame.weatherHistory.mapped, impl_->weatherHistory.data(),
              impl_->weather.historyCount * sizeof(GpuWeatherHistorySample));
  check(vmaFlushAllocation(impl_->allocator, frame.weatherHistory.allocation, 0,
                           VK_WHOLE_SIZE),
        "vmaFlushAllocation");
  std::memcpy(frame.sceneBuffer.mapped, &scene, sizeof(scene));
  check(vmaFlushAllocation(impl_->allocator, frame.sceneBuffer.allocation, 0,
                           VK_WHOLE_SIZE),
        "vmaFlushAllocation");

  VkCommandBuffer cmd = frame.commandBuffer;
  check(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  check(vkBeginCommandBuffer(cmd, &beginInfo), "vkBeginCommandBuffer");

  const uint32_t firstQuery = frameSlot * (kMaxPassTimes + 1);
  vkCmdResetQueryPool(cmd, impl_->timestampPool, firstQuery, kMaxPassTimes + 1);
  vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_NONE, impl_->timestampPool,
                       firstQuery);
  impl_->uploadClouds(cmd);
  // Closes the named pass: it spans from the previous timestamp to here.
  uint32_t passCount = 0;
  auto endPass = [&](const char *name) {
    if (passCount == kMaxPassTimes) {
      throw std::runtime_error("more passes than kMaxPassTimes");
    }
    impl_->slotPassNames[frameSlot][passCount] = name;
    vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
                         impl_->timestampPool, firstQuery + ++passCount);
  };

  if (impl_->instancesDirty) {
    impl_->uploadInstances(cmd, frame);
    if (impl_->tlas.handle == VK_NULL_HANDLE) {
      impl_->createTlas(kMaxInstances + kMaxLandTiles + (impl_->stands ? impl_->stands->room() : 0));
    }
    if (!impl_->landOn) { // else it is built below, once the land is there
      impl_->buildTlas(cmd, frame);
    }
    impl_->instancesDirty = false;
  }
  impl_->recordLand(cmd, frameSlot, camera, light.direction);
  endPass("land");
  if (impl_->landOn || impl_->landLeft) {
    impl_->buildTlas(cmd, frame);
  }
  endPass("upload + tlas");
  impl_->recordTerrainShadow(cmd);
  endPass("terrain shadow");

  // --- Atmosphere: LUTs for the sky, sun color and haze.

  // The LUTs, the weather map, the cloud shadow map and the sky capture are
  // shared by both frames in flight; wait for the previous frame's reads
  // before overwriting them.
  VkMemoryBarrier2 atmosphereBarrier{};
  atmosphereBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
  atmosphereBarrier.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                   VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  atmosphereBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  atmosphereBarrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  VkDependencyInfo atmosphereDependency{};
  atmosphereDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  atmosphereDependency.memoryBarrierCount = 1;
  atmosphereDependency.pMemoryBarriers = &atmosphereBarrier;
  vkCmdPipelineBarrier2(cmd, &atmosphereDependency);

  // From here on, each pass reads what the one before it wrote.
  atmosphereBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  atmosphereBarrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  atmosphereBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                                   VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
  atmosphereBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
                                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;

  PushConstants scenePush;
  scenePush.sceneBuffer = frame.sceneBuffer.address;
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                          impl_->sceneLayout, 0, 1, &impl_->atmosphereSet, 0,
                          nullptr);
  vkCmdPushConstants(cmd, impl_->sceneLayout, kScenePushStages, 0,
                     sizeof(scenePush), &scenePush);

  if (impl_->builtAtmosphere != lighting.atmosphere) {
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                      impl_->transmittanceLutPipeline);
    vkCmdDispatch(cmd, 256 / 8, 64 / 8, 1);
    vkCmdPipelineBarrier2(cmd, &atmosphereDependency);
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                      impl_->multiScatteringLutPipeline);
    vkCmdDispatch(cmd, 32, 32, 1);
    vkCmdPipelineBarrier2(cmd, &atmosphereDependency);
    impl_->builtAtmosphere = lighting.atmosphere;
  }

  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                    impl_->skyViewLutPipeline);
  vkCmdDispatch(cmd, (kSkyViewSize[0] + 7) / 8, (2 * kSkyViewSize[1] + 7) / 8, 1);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                    impl_->aerialPerspectiveLutPipeline);
  vkCmdDispatch(cmd, 32 / 8, 32 / 8, 32);
  vkCmdPipelineBarrier2(cmd, &atmosphereDependency);
  endPass("atmosphere");

  // --- Weather: the weather map, cloud shadow map and sky capture, then the
  // sky irradiance with the capture's clouds (the capture reads the LUTs).
  if (impl_->clouds.grownLayers == 0) { // grown clouds have their own (cloud_cover.h)
    impl_->drawWeatherMap(cmd, frame);
  }
  if (impl_->cloudsEnabled) {
    impl_->startCloudLight(cmd, frame, light.direction);
    endPass("cloud light");
    if (impl_->clouds.grownLayers == 0) {
      impl_->drawCloudShadow(cmd, frame);
    } else {
      impl_->drawCloudShade(cmd, frame, light.direction);
      endPass("cloud shade");
    }
    impl_->drawSkyCapture(cmd, frame);
  }
  const VkDescriptorSet irradianceSets[] = {impl_->atmosphereSet, impl_->materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->sceneLayout, 0, 2,
                          irradianceSets, 0, nullptr);
  vkCmdPushConstants(cmd, impl_->sceneLayout, kScenePushStages, 0,
                     sizeof(scenePush), &scenePush);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                    impl_->skyIrradiancePipeline);
  vkCmdDispatch(cmd, 1, 1, 1);
  vkCmdPipelineBarrier2(cmd, &atmosphereDependency);
  endPass("weather");

  // --- Scene pass: shade into the HDR target.

  // The HDR and depth images are shared by both frames in flight, so each
  // barrier also waits for the previous frame's use of the image.
  const bool guides = impl_->specularAlbedo.image != VK_NULL_HANDLE;
  std::vector<VkImage> colorTargets = {
      impl_->hdr.image, impl_->motion.image, impl_->transparencyMask.image};
  if (impl_->diffuseAlbedo.image != VK_NULL_HANDLE) {
    colorTargets.push_back(impl_->diffuseAlbedo.image);
  }
  if (guides) {
    colorTargets.push_back(impl_->specularAlbedo.image);
  }
  if (impl_->normalRoughness.image != VK_NULL_HANDLE) {
    colorTargets.push_back(impl_->normalRoughness.image);
  }
  for (const Image *extra : {&impl_->debugId, &impl_->debugAlbedo, &impl_->debugNormal}) {
    if (extra->image != VK_NULL_HANDLE) {
      colorTargets.push_back(extra->image);
    }
  }
  for (VkImage target : colorTargets) {
    transitionImage(cmd, {target, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_UNDEFINED,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT});
  }

  constexpr VkPipelineStageFlags2 kDepthStages =
      VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
  transitionImage(cmd, {impl_->depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                        kDepthStages | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                            VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        kDepthStages,
                        VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                            VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT});

  VkRenderingAttachmentInfo hdrAttachment{};
  hdrAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  hdrAttachment.imageView = impl_->hdr.view;
  hdrAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  // The sky pass covers every pixel, so nothing needs clearing.
  hdrAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  hdrAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

  VkRenderingAttachmentInfo depthAttachment{};
  depthAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  depthAttachment.imageView = impl_->depth.view;
  depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
  depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  // Kept for the depth pyramid.
  depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depthAttachment.clearValue.depthStencil.depth = 0.0f;

  VkRenderingInfo sceneRendering{};
  sceneRendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  sceneRendering.renderArea = {{0, 0}, renderExtent};
  sceneRendering.layerCount = 1;
  VkRenderingAttachmentInfo motionAttachment{};
  motionAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  motionAttachment.imageView = impl_->motion.view;
  motionAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  motionAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  motionAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

  // Flags blended pixels for the upscaler; nothing else writes it.
  VkRenderingAttachmentInfo maskAttachment{};
  maskAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  maskAttachment.imageView = impl_->transparencyMask.view;
  maskAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  maskAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  maskAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

  // A null view discards the writes when the upscaler wants no guides.
  auto guideAttachment = [&](const Image &image) {
    VkRenderingAttachmentInfo attachment{};
    attachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    attachment.imageView = image.view;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    return attachment;
  };
  // Null unless a debug view or the report is on (debugTargetsWanted).
  VkRenderingAttachmentInfo debugIdAttachment = guideAttachment(impl_->debugId);
  debugIdAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  const VkRenderingAttachmentInfo sceneAttachments[] = {
      hdrAttachment,
      motionAttachment,
      maskAttachment,
      guideAttachment(impl_->diffuseAlbedo.image != VK_NULL_HANDLE ? impl_->diffuseAlbedo
                                                                   : impl_->debugAlbedo),
      guideAttachment(impl_->specularAlbedo),
      guideAttachment(impl_->normalRoughness.image != VK_NULL_HANDLE ? impl_->normalRoughness
                                                                     : impl_->debugNormal),
      debugIdAttachment};
  sceneRendering.colorAttachmentCount = std::size(sceneAttachments);
  sceneRendering.pColorAttachments = sceneAttachments;
  sceneRendering.pDepthAttachment = &depthAttachment;

  if (scene.radiance.on != 0) {
    impl_->resolveRadianceCache(cmd, scenePush);
    endPass("light memory");
  }
  impl_->drawPathTraced(cmd, sceneRendering, scenePush);
  if (scene.radiance.on != 0 && !impl_->pathsCut()) {
    impl_->updateRadianceCache(cmd, scenePush);
  }
  endPass("path tracing");

  if (impl_->cloudsEnabled) {
    impl_->drawClouds(cmd, frame, camera.position, scenePush, endPass);
  }

  // The cloud composite (compute) leaves HDR, motion and the transparency
  // mask in GENERAL and depth in SHADER_READ_ONLY.
  const bool clouds = impl_->cloudsEnabled;
  for (size_t i = 0; i < colorTargets.size(); ++i) {
    const bool written = clouds && i < 3;
    transitionImage(cmd, {colorTargets[i], VK_IMAGE_ASPECT_COLOR_BIT,
                          written ? VK_IMAGE_LAYOUT_GENERAL
                                  : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          written ? VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT
                                  : VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          written ? VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT
                                  : VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  }
  if (!clouds) {
    transitionImage(cmd, {impl_->depth.image, VK_IMAGE_ASPECT_DEPTH_BIT,
                          VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, kDepthStages,
                          VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                          VK_ACCESS_2_SHADER_SAMPLED_READ_BIT});
  }
  // --- Upscaler: render-sized scene -> display-sized output.

  // The output is shared by both frames in flight: the previous frame's
  // upscaler must be done writing it, and its histogram, tonemap and capture
  // reading it.
  VkMemoryBarrier2 postBarrier{};
  postBarrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
  postBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_2_COPY_BIT;
  postBarrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  postBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  postBarrier.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  VkDependencyInfo postDependency{};
  postDependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  postDependency.memoryBarrierCount = 1;
  postDependency.pMemoryBarriers = &postBarrier;
  vkCmdPipelineBarrier2(cmd, &postDependency);

  auto upscalerImage = [](const Image &image, VkFormat format, VkExtent2D size) {
    return UpscalerImage{image.image, image.view, format, {size.width, size.height}};
  };
  UpscalerFrame upscale;
  upscale.cmd = cmd;
  upscale.color = upscalerImage(impl_->hdr, kHdrFormat, renderExtent);
  upscale.depth = upscalerImage(impl_->depth, kDepthFormat, renderExtent);
  upscale.motion = upscalerImage(impl_->motion, kMotionFormat, renderExtent);
  upscale.transparencyMask =
      upscalerImage(impl_->transparencyMask, kTransparencyMaskFormat, renderExtent);
  if (guides) {
    upscale.diffuseAlbedo =
        upscalerImage(impl_->diffuseAlbedo, kAlbedoFormat, renderExtent);
    upscale.specularAlbedo =
        upscalerImage(impl_->specularAlbedo, kAlbedoFormat, renderExtent);
    upscale.normalRoughness = upscalerImage(
        impl_->normalRoughness, kNormalRoughnessFormat, renderExtent);
    upscale.specularHitDistance = upscalerImage(
        impl_->specularHitDistance, kHitDistanceFormat, renderExtent);
  }
  upscale.output = upscalerImage(impl_->output, kHdrFormat, extent);
  upscale.jitter[0] = jitterX;
  upscale.jitter[1] = jitterY;
  upscale.motionScale[0] = static_cast<float>(renderExtent.width);
  upscale.motionScale[1] = static_cast<float>(renderExtent.height);
  upscale.worldToView = view;
  upscale.viewToClip = projection;
  upscale.frameSeconds = deltaSeconds;
  upscale.reset = !impl_->historyValid;
  impl_->upscaler->evaluate(upscale);

  // Every pass below reads what the previous one wrote, so one barrier
  // shape (compute writes -> compute/fragment reads) serves all of them.
  postBarrier.srcStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
  postBarrier.srcAccessMask = VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  postBarrier.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                             VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
  postBarrier.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
                              VK_ACCESS_2_SHADER_STORAGE_READ_BIT |
                              VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT;
  vkCmdPipelineBarrier2(cmd, &postDependency);
  impl_->historyValid = true;
  endPass("aa");

  // --- Reference path tracer: one more sample per pixel, its mean over the
  // upscaler's output (the scene passes above still run: they keep the sky,
  // cloud shadow and terrain shadow inputs current).
  if (impl_->referencing) {
    impl_->dispatchReference(cmd, camera, frame.sceneBuffer.address);
    vkCmdPipelineBarrier2(cmd, &postDependency);
    endPass("reference");
  }

  if (scene.night.stars > 0.0f && !impl_->referencing) {
    impl_->drawStars(cmd, frame);
    vkCmdPipelineBarrier2(cmd, &postDependency);
  }

  // --- Glare: blends a heavy-tailed blur of the output back into it, before
  // the exposure meter, which should see the glare as the eye does.
  if (impl_->effects.bloom && impl_->bloom.intensity > 0.0f && !impl_->referencing) {
    const BloomConstants bloomConstants{impl_->bloom.scatter,
                                        impl_->bloom.intensity};
    auto bloomPass = [&](VkPipeline pipeline, VkDescriptorSet set,
                         VkExtent2D size) {
      bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                              impl_->bloomLayout, 0, 1, &set, 0, nullptr);
      vkCmdPushConstants(cmd, impl_->bloomLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                         sizeof(bloomConstants), &bloomConstants);
      vkCmdDispatch(cmd, (size.width + 7) / 8, (size.height + 7) / 8, 1);
      vkCmdPipelineBarrier2(cmd, &postDependency);
    };
    const VkExtent2D chain = impl_->bloomExtent;
    auto levelSize = [&](size_t level) {
      return VkExtent2D{std::max(chain.width >> level, 1u),
                        std::max(chain.height >> level, 1u)};
    };
    const size_t levels = impl_->bloomLevels.size();
    for (size_t level = 0; level < levels; ++level) {
      bloomPass(impl_->bloomDownPipeline, impl_->bloomDownSets[level],
                levelSize(level));
    }
    for (size_t level = levels - 1; level-- > 0;) {
      bloomPass(impl_->bloomUpPipeline, impl_->bloomUpSets[level],
                levelSize(level));
    }
    bloomPass(impl_->bloomCompositePipeline, impl_->bloomCompositeSet, extent);
  }
  endPass("bloom");

  const VkDescriptorSet postSet = impl_->postSet;
  PostConstants postConstants;
  // For the first frames after a cut (and at launch) the meter jumps to its
  // target instead of easing from kInitialEv100 (where cut() puts it), as
  // a camera cut does in other engines: a capture shows the exposure the
  // game settles at, whatever its frame count. The GI warms up over these
  // frames, so the meter follows the image for all of them.
  constexpr uint64_t kExposureSnapFrames = 30;
  const bool exposureSnap = impl_->frameNumber - impl_->cutFrame < kExposureSnapFrames;
  postConstants.deltaSeconds = exposureSnap ? kExposureSnapSeconds : deltaSeconds;
  postConstants.histogram = impl_->histogramBuffer.address;
  postConstants.exposure = impl_->exposureBuffer.address;
  postConstants.exposureCompensation = camera.exposureCompensation;
  postConstants.gradeExposureEv = impl_->grade.exposureEv;
  postConstants.exposureShade = impl_->effects.exposureShade;
  const Exposure &meter = impl_->exposure;
  postConstants.adaptation = meter.adaptation;
  postConstants.lowestEv = meter.lowestEv;
  postConstants.highestEv = std::max(meter.highestEv, meter.lowestEv);
  postConstants.bias = meter.bias;
  postConstants.highlights = meter.highlights;
  postConstants.shadeLift = meter.shadeLift;
  postConstants.daylightMeter = meter.daylightMeter ? 1 : 0;
  postConstants.daylightBias = meter.daylightBias;
  postConstants.duskFrom = meter.duskFrom;
  postConstants.duskFade = meter.duskFade;
  postConstants.duskMost = meter.duskMost;
  postConstants.glareFade = meter.glareFade;
  postConstants.nightSight = meter.nightSight;
  const Eye &eye = impl_->eye;
  GpuEye gpuEye;
  gpuEye.lightKnown = impl_->diffuseAlbedo.image != VK_NULL_HANDLE ? 1 : 0;
  gpuEye.on = eye.on && gpuEye.lightKnown != 0 ? 1 : 0;
  gpuEye.lighter = eye.lighter;
  gpuEye.open = eye.open;
  gpuEye.highlights = eye.highlights;
  gpuEye.colour = eye.colour;
  gpuEye.whiteCool = eye.whiteCool;
  gpuEye.whiteWarm = eye.whiteWarm;
  gpuEye.whiteOpen = eye.whiteOpen;
  gpuEye.whitePace = eye.whitePace;
  gpuEye.screenWhite = impl_->screen.white;
  gpuEye.brightFrom = eye.brightFrom;
  if (impl_->frameNumber == 0 || gpuEye != impl_->eyeGiven) {
    impl_->eyeGiven = gpuEye;
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdUpdateBuffer(cmd, impl_->eyeBuffer.buffer, 0, sizeof(gpuEye), &gpuEye);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  }
  postConstants.eye = impl_->eyeBuffer.address;
  if (impl_->aaSettings.rayReconstruction && !impl_->referencing) { // the less is made up, the less is missing
    const float madeUp = std::clamp(3.0f * (1.0f - static_cast<float>(impl_->renderExtent.height) / static_cast<float>(impl_->swapchain.extent.height)), 0.35f, 1.3f);
    const auto given = [&](float sharpness) { return sharpness > 0.0f ? sharpness * madeUp : sharpness; };
    postConstants.motionSharpness = floatToHalf(given(impl_->pathMotionSharpness)) | uint32_t{floatToHalf(1.0f / std::clamp(deltaSeconds, 0.002f, 0.2f))} << 16;
    postConstants.restSharpness = std::lerp(given(impl_->pathSharpness), given(impl_->pathMotionSharpness), lingers);
  }
  postConstants.glare = meter.glare;
  postConstants.localFrom = meter.localFrom;
  postConstants.localHighlights = gpuEye.on != 0 ? eye.brightKept : meter.localHighlights;
  postConstants.localShadows = gpuEye.on != 0 ? eye.darkKept : meter.localShadows;
  postConstants.skyIrradiance = impl_->skyIrradianceBuffer.address;

  // --- Auto-exposure: histogram of the resolved frame, then adaptation.
  // The new exposure is used by the next frame's scene pass.

  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                          impl_->postLayout, 0, 1, &postSet, 0, nullptr);
  vkCmdPushConstants(cmd, impl_->postLayout,
                     VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(postConstants), &postConstants);
  // The reference accumulates under the exposure its warm-up settled on.
  if (!impl_->referencing) {
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                      impl_->histogramPipeline);
    // One thread per 2x2 pixels (see histogram.comp).
    vkCmdDispatch(cmd, (extent.width + 31) / 32, (extent.height + 31) / 32, 1);
    vkCmdPipelineBarrier2(cmd, &postDependency);

    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                      impl_->exposurePipeline);
    vkCmdDispatch(cmd, 1, 1, 1);
    vkCmdPipelineBarrier2(cmd, &postDependency);
  }
  if (postConstants.localHighlights < 1.0f || postConstants.localShadows < 1.0f) {
    // Shared by the frames in flight: the last one's tonemap has read them (postBarrier's
    // first use waits for it).
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->localLightPipeline);
    vkCmdDispatch(cmd, kLocalLightSize.width, kLocalLightSize.height, 1);
    vkCmdPipelineBarrier2(cmd, &postDependency);
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, impl_->localLightBlurPipeline);
    vkCmdDispatch(cmd, (kLocalLightSize.width + 7) / 8, (kLocalLightSize.height + 7) / 8, kLocalLightSize.depth);
    vkCmdPipelineBarrier2(cmd, &postDependency);
  }
  endPass("exposure");

  // --- Tonemap pass: resolved HDR -> swapchain image, through the grade
  // LUT, which is rebaked first when the grade changed.

  Buffer gradeReadback, gradeReadbackPlain;
  if (impl_->gradeDirty) {
    // The LUT and its parameters are shared by both frames in flight: the
    // previous frame's tonemap and bake must be done with them.
    memoryBarrier(cmd,
                  VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT |
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT |
                      VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_TRANSFER_WRITE_BIT |
                      VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    auto bake = [&](const Grade &grade) {
      const GpuGrade gpuGrade = toGpu(grade);
      vkCmdUpdateBuffer(cmd, impl_->gradeBuffer.buffer, 0, sizeof(gpuGrade),
                        &gpuGrade);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
      const GradeConstants gradeConstants{impl_->gradeBuffer.address};
      bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                        impl_->gradeLutPipeline);
      vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE,
                              impl_->gradeLayout, 0, 1, &postSet, 0, nullptr);
      vkCmdPushConstants(cmd, impl_->gradeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0,
                         sizeof(gradeConstants), &gradeConstants);
      constexpr uint32_t kGroups = (kGradeLutSize + 3) / 4;
      vkCmdDispatch(cmd, kGroups, kGroups, kGroups);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                        VK_PIPELINE_STAGE_2_COPY_BIT,
                    VK_ACCESS_2_SHADER_SAMPLED_READ_BIT |
                        VK_ACCESS_2_TRANSFER_READ_BIT);
    };
    auto readBack = [&](Buffer &readback) {
      readback = impl_->createBuffer(
          VkDeviceSize{kGradeLutSize} * kGradeLutSize * kGradeLutSize * 8,
          VK_BUFFER_USAGE_TRANSFER_DST_BIT,
          VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
              VMA_ALLOCATION_CREATE_MAPPED_BIT);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {kGradeLutSize, kGradeLutSize, kGradeLutSize};
      vkCmdCopyImageToBuffer(cmd, impl_->gradeLut.image, VK_IMAGE_LAYOUT_GENERAL,
                             readback.buffer, 1, &region);
    };
    if (kEnableValidation && impl_->grade.highlightChroma > 0.0f) {
      // Debug: the strength-0 bake first, so the grade and AgX keep their
      // tight check whatever the raise does; then the real bake over it.
      Grade plain = impl_->grade;
      plain.highlightChroma = 0.0f;
      bake(plain);
      readBack(gradeReadbackPlain);
      memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT,
                    VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                    VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT);
    }
    bake(impl_->grade);
    impl_->gradeDirty = false;
    if (kEnableValidation) {
      readBack(gradeReadback);
    }
  }

  VkImage swapchainImage = impl_->swapchainImages[imageIndex];
  transitionImage(cmd, {swapchainImage, VK_IMAGE_ASPECT_COLOR_BIT,
                        VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                        VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT});

  VkRenderingAttachmentInfo swapchainAttachment{};
  swapchainAttachment.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
  swapchainAttachment.imageView = impl_->swapchainImageViews[imageIndex];
  swapchainAttachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  swapchainAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  swapchainAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

  VkRenderingInfo tonemapRendering{};
  tonemapRendering.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
  tonemapRendering.renderArea = {{0, 0}, extent};
  tonemapRendering.layerCount = 1;
  tonemapRendering.colorAttachmentCount = 1;
  tonemapRendering.pColorAttachments = &swapchainAttachment;

  if (impl_->debugView != DebugView::None) {
    // The scene targets went to SHADER_READ_ONLY for compute readers.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, 0,
                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  }
  vkCmdBeginRendering(cmd, &tonemapRendering);
  if (impl_->debugView != DebugView::None) {
    impl_->drawDebugView(cmd, impl_->debugView, extent);
  } else {
    bindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      impl_->tonemapPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            impl_->postLayout, 0, 1, &postSet, 0, nullptr);
    const VkViewport displayViewport{0.0f, 0.0f, static_cast<float>(extent.width),
                                     static_cast<float>(extent.height), 0.0f, 1.0f};
    const VkRect2D displayScissor{{0, 0}, extent};
    vkCmdSetViewport(cmd, 0, 1, &displayViewport);
    vkCmdSetScissor(cmd, 0, 1, &displayScissor);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdEndRendering(cmd);
  endPass("tonemap");

  if (impl_->overlayPending) {
    impl_->overlayPending = false;
    ImGui::Render();
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                  VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT |
                      VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    swapchainAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    vkCmdBeginRendering(cmd, &tonemapRendering);
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmd);
    vkCmdEndRendering(cmd);
    endPass("overlay");
  } else {
    ImGui::GetIO().ClearEventsQueue();
  }
  impl_->slotPassCount[frameSlot] = passCount;

  // The scene attachments are in SHADER_READ_ONLY since the scene pass
  // ended; the next frame starts them from UNDEFINED, so they aren't
  // transitioned back.
  struct AttachmentCapture {
    const Image *image;
    uint32_t channels;
    uint32_t bytes; // a channel; 4: depth, written as metres before the camera
    Buffer buffer;
  };
  std::array<AttachmentCapture, kAttachmentCaptures> attachmentCaptures = {{
      {&impl_->diffuseAlbedo, 4, 1, {}},
      {&impl_->motion, 2, 2, {}},
      {&impl_->specularAlbedo, 4, 1, {}},
      {&impl_->normalRoughness, 4, 2, {}},
      {&impl_->depth, 1, 4, {}},
  }};
  for (size_t i = 0; i < kAttachmentCaptures; ++i) {
    std::optional<std::filesystem::path> &path = impl_->attachmentCapturePaths[i];
    AttachmentCapture &capture = attachmentCaptures[i];
    if (!path) {
      continue;
    }
    if (capture.image->image == VK_NULL_HANDLE) {
      std::fprintf(stderr, "Capture failed: %s: that target doesn't exist in this run\n",
                   path->c_str());
      path.reset();
      continue;
    }
    capture.buffer = impl_->createBuffer(
        VkDeviceSize{renderExtent.width} * renderExtent.height * capture.channels * capture.bytes,
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    const VkImageAspectFlags aspect = capture.bytes == 4 ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
    transitionImage(cmd, {capture.image->image, aspect,
                          VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, 0,
                          VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT});
    VkBufferImageCopy region{};
    region.imageSubresource = {aspect, 0, 0, 1};
    region.imageExtent = {renderExtent.width, renderExtent.height, 1};
    vkCmdCopyImageToBuffer(cmd, capture.image->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           capture.buffer.buffer, 1, &region);
  }

  // Optional capture: copy the finished frame into a CPU-readable buffer.
  // A .pfm capture takes the linear HDR image the tonemap pass read instead.
  Buffer captureBuffer;
  const bool capturing = impl_->capturePath.has_value();
  const bool hdrCapture =
      capturing && impl_->capturePath->extension() == ".pfm";
  if (capturing) {
    captureBuffer = impl_->createBuffer(
        VkDeviceSize{extent.width} * extent.height * (hdrCapture ? 8 : 4),
        VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT |
            VMA_ALLOCATION_CREATE_MAPPED_BIT);
  }
  if (hdrCapture) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    vkCmdCopyImageToBuffer(cmd, impl_->output.image, VK_IMAGE_LAYOUT_GENERAL,
                           captureBuffer.buffer, 1, &region);
  }
  if (impl_->film) {
    impl_->recordFilm(cmd, frameSlot, swapchainImage);
  }
  if (capturing && !hdrCapture) {
    transitionImage(cmd, {swapchainImage, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_COPY_BIT,
                          VK_ACCESS_2_TRANSFER_READ_BIT});
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {extent.width, extent.height, 1};
    vkCmdCopyImageToBuffer(cmd, swapchainImage,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           captureBuffer.buffer, 1, &region);
    transitionImage(cmd, {swapchainImage, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                          VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                          VK_PIPELINE_STAGE_2_COPY_BIT, 0,
                          VK_PIPELINE_STAGE_2_NONE, 0});
  } else {
    transitionImage(cmd, {swapchainImage, VK_IMAGE_ASPECT_COLOR_BIT,
                          VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                          VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                          VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                          VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                          VK_PIPELINE_STAGE_2_NONE, 0});
  }
  const bool attachmentCapturing =
      std::any_of(attachmentCaptures.begin(), attachmentCaptures.end(),
                  [](const AttachmentCapture &c) { return c.buffer.buffer != VK_NULL_HANDLE; });
  if (gradeReadback.buffer != VK_NULL_HANDLE || attachmentCapturing || capturing) {
    // A fence wait alone doesn't make device writes visible to the host.
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                  VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
  }

  check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

  VkCommandBufferSubmitInfo cmdInfo{};
  cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  cmdInfo.commandBuffer = cmd;

  VkSemaphoreSubmitInfo waitInfo{};
  waitInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
  waitInfo.semaphore = frame.imageAvailable;
  waitInfo.stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;

  VkSemaphoreSubmitInfo signalInfo{};
  signalInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
  signalInfo.semaphore = impl_->renderFinished[imageIndex];
  signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

  VkSubmitInfo2 submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit.waitSemaphoreInfoCount = 1;
  submit.pWaitSemaphoreInfos = &waitInfo;
  submit.commandBufferInfoCount = 1;
  submit.pCommandBufferInfos = &cmdInfo;
  submit.signalSemaphoreInfoCount = 1;
  submit.pSignalSemaphoreInfos = &signalInfo;
  check(vkQueueSubmit2(impl_->graphicsQueue, 1, &submit, frame.renderFence),
        "vkQueueSubmit2");

  if (gradeReadback.buffer != VK_NULL_HANDLE) {
    check(vkWaitForFences(dev, 1, &frame.renderFence, VK_TRUE, UINT64_MAX),
          "vkWaitForFences");
    check(vmaInvalidateAllocation(impl_->allocator, gradeReadback.allocation, 0,
                                  VK_WHOLE_SIZE),
          "vmaInvalidateAllocation");
    bool passed = true;
    if (gradeReadbackPlain.buffer != VK_NULL_HANDLE) {
      check(vmaInvalidateAllocation(impl_->allocator, gradeReadbackPlain.allocation, 0,
                                    VK_WHOLE_SIZE),
            "vmaInvalidateAllocation");
      Grade plain = impl_->grade;
      plain.highlightChroma = 0.0f;
      const float difference = gradeLutDifference(
          plain, static_cast<const uint16_t *>(gradeReadbackPlain.mapped));
      impl_->destroyBuffer(gradeReadbackPlain);
      std::printf("grade LUT check (highlight chroma 0): max diff %g\n", difference);
      passed = difference <= kGradeLutTolerance;
      passed = gradeLutRaiseCheck(impl_->grade,
                                  static_cast<const uint16_t *>(gradeReadback.mapped)) &&
               passed;
    } else {
      const float difference = gradeLutDifference(
          impl_->grade, static_cast<const uint16_t *>(gradeReadback.mapped));
      std::printf("grade LUT check: max diff %g\n", difference);
      passed = difference <= kGradeLutTolerance;
    }
    impl_->destroyBuffer(gradeReadback);
    if (!passed) {
      throw std::runtime_error("GPU grade LUT differs from the CPU reference");
    }
  }

  for (size_t i = 0; i < kAttachmentCaptures; ++i) {
    AttachmentCapture &capture = attachmentCaptures[i];
    if (capture.buffer.buffer == VK_NULL_HANDLE) {
      continue;
    }
    std::optional<std::filesystem::path> &path = impl_->attachmentCapturePaths[i];
    check(vkWaitForFences(dev, 1, &frame.renderFence, VK_TRUE, UINT64_MAX),
          "vkWaitForFences");
    check(vmaInvalidateAllocation(impl_->allocator, capture.buffer.allocation, 0, VK_WHOLE_SIZE),
          "vmaInvalidateAllocation");
    const bool saved =
        capture.bytes == 4
            ? savePfm(*path, renderExtent, static_cast<const float *>(capture.buffer.mapped),
                      [near = camera.nearPlane](float d) { return d > 0.0f ? near / d : 0.0f; }, 1)
        : capture.bytes == 2
            ? savePfm(*path, renderExtent, static_cast<const uint16_t *>(capture.buffer.mapped),
                      halfToFloat, capture.channels)
            : savePfm(*path, renderExtent, static_cast<const uint8_t *>(capture.buffer.mapped),
                      [](uint8_t v) { return v / 255.0f; }, capture.channels);
    if (!saved) {
      std::fprintf(stderr, "Capture failed: %s\n", path->c_str());
    }
    impl_->destroyBuffer(capture.buffer);
    path.reset();
  }

  if (impl_->records) {
    impl_->records->write(*impl_, frame.renderFence);
  }

  if (capturing) {
    check(vkWaitForFences(dev, 1, &frame.renderFence, VK_TRUE, UINT64_MAX),
          "vkWaitForFences");
    check(vmaInvalidateAllocation(impl_->allocator, captureBuffer.allocation, 0,
                                  VK_WHOLE_SIZE),
          "vmaInvalidateAllocation");
    bool saved = false;
    if (hdrCapture) {
      saved = savePfm(*impl_->capturePath, extent,
                      static_cast<const uint16_t *>(captureBuffer.mapped), halfToFloat);
    } else {
      // The swapchain is BGRA8 sRGB, already display-encoded; PNG wants RGBA.
      basisu::image png(extent.width, extent.height);
      const auto *bgra = static_cast<const uint8_t *>(captureBuffer.mapped);
      for (uint32_t i = 0; i < extent.width * extent.height; ++i) {
        png.get_ptr()[i].set(bgra[i * 4 + 2], bgra[i * 4 + 1], bgra[i * 4],
                             255);
      }
      saved = basisu::save_png(impl_->capturePath->string(), png);
    }
    if (!saved) {
      std::fprintf(stderr, "Capture failed: %s\n", impl_->capturePath->c_str());
    }
    impl_->destroyBuffer(captureBuffer);
    impl_->capturePath.reset();
  }

  VkPresentInfoKHR present{};
  present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  present.waitSemaphoreCount = 1;
  present.pWaitSemaphores = &impl_->renderFinished[imageIndex];
  present.swapchainCount = 1;
  present.pSwapchains = &impl_->swapchain.swapchain;
  present.pImageIndices = &imageIndex;
  VkResult presented = vkQueuePresentKHR(impl_->graphicsQueue, &present);
  if (presented == VK_ERROR_OUT_OF_DATE_KHR ||
      presented == VK_SUBOPTIMAL_KHR) {
    impl_->swapchainOutOfDate = true;
  } else {
    check(presented, "vkQueuePresentKHR");
  }

  ++impl_->frameNumber;
}

} // namespace meridian
