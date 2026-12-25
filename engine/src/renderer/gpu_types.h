// GPU-side constants and data layouts. Structs marked "must match" mirror
// GLSL declarations in engine/shaders; change both together.
#pragma once

#include <meridian/renderer/renderer.h>
#include <meridian/sky/cloud_cover.h>
#include <meridian/sky/cloud_volume.h>
#include <meridian/sky/weather.h>
#include <meridian/sky/spectrum.h>

#include <vk_mem_alloc.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstddef>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#include <sanitizer/lsan_interface.h>
#define MERIDIAN_HAS_LSAN 1
#endif
#endif

namespace meridian {

// Two frames in flight: the CPU records frame N+1 while the GPU renders N.
constexpr uint32_t kFramesInFlight = 2;
// Named GPU timestamps per frame (renderer_frame.cpp); one more query starts the frame.
constexpr uint32_t kMaxPassTimes = 48;
constexpr VkFormat kDepthFormat = VK_FORMAT_D32_SFLOAT;
// 16-bit float keeps smooth gradients across the full HDR range.
constexpr VkFormat kHdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// Screen-space motion vectors for temporal anti-aliasing (and later DLSS).
constexpr VkFormat kMotionFormat = VK_FORMAT_R16G16_SFLOAT;
constexpr VkFormat kTransparencyMaskFormat = VK_FORMAT_R8_UNORM;
// Scene attachment 6, debug_id.glsl: kind | instance, nothing, distance, material.
constexpr VkFormat kDebugIdFormat = VK_FORMAT_R32G32B32A32_UINT;
// Ray Reconstruction guides: diffuse and specular albedo, world normal +
// perceptual roughness.
constexpr VkFormat kAlbedoFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat kNormalRoughnessFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kHitDistanceFormat = VK_FORMAT_R16_SFLOAT;
// Exposure for the very first frame, before any histogram exists: a sunny day.
constexpr float kInitialEv100 = 15.0f;
// An adaptation step long enough that exposure.comp lands on its target.
constexpr float kExposureSnapSeconds = 1000.0f;
// Capacities of the bindless material and texture tables.
constexpr uint32_t kMaxMaterials = 16384;
constexpr uint32_t kMaxTextures = 16384;
constexpr uint32_t kDfgLutSize = 128;
constexpr uint32_t kMaxBloomLevels = 8;
// Shared geometry pools (bump-allocated; real streaming will need an
// allocator with frees) grow by at least 1.5x when uploadMesh needs more,
// from kMinPoolBytes. What bounds them besides maxBufferSize: vertex offsets are int32,
// other offsets uint32; kMaxMeshes sizes the fixed mesh table.
constexpr VkDeviceSize kMinPoolBytes = 1u << 20;
constexpr VkBufferUsageFlags kPoolUsage =
    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr VkBufferUsageFlags kVertexPoolUsage =
    kPoolUsage | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags kIndexPoolUsage = kVertexPoolUsage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
constexpr uint32_t kMaxMeshes = 65536;

#ifdef NDEBUG
constexpr bool kEnableValidation = false;
#else
constexpr bool kEnableValidation = true;
#endif

struct Buffer {
  VkBuffer buffer = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  VkDeviceAddress address = 0;
  void *mapped = nullptr;
  VkDeviceSize size = 0;
};

struct Image {
  VkImage image = VK_NULL_HANDLE;
  VmaAllocation allocation = nullptr;
  VkImageView view = VK_NULL_HANDLE;
};

struct AccelerationStructure {
  VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
  Buffer buffer;
  VkDeviceAddress address = 0;
  VkDeviceSize size = 0;
};

// CPU-side record of an uploaded mesh; its geometry is a range of the shared
// pools.
struct GpuMesh {
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  int32_t vertexOffset = 0;
  uint32_t materialIndex = 0;
  AlphaMode alphaMode = AlphaMode::Opaque;
  bool doubleSided = false;
  uint32_t vertexCount = 0;
  // Bounding sphere (MeshInfo's), for placement's cell bounds.
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  // Bounding box half size around boundsCenter: the vertex dequantization.
  Vec3 halfExtent;
  float uvOffset[2] = {}, uvScale[2] = {1.0f, 1.0f}; // MeshInfo's
  float uvTriangle = 0.0f; // a triangle's width in texture coordinates, on average
  // Which parts of its leaves are leaf (renderer_micromap.cpp), where the GPU has that.
  VkMicromapEXT micromap = VK_NULL_HANDLE;
  Buffer micromapBuffer;
  VkMicromapUsageEXT micromapUsage{};
  // Bottom-level acceleration structure: the mesh's triangles for ray
  // tracing. Built when something first uses the mesh.
  AccelerationStructure blas;
};

// Must match AtmosphereParameters in common.glsl (std430).
struct GpuAtmosphere {
  // 1/km at kSpectrumWavelengths.
  std::array<float, 4> rayleighScattering{};
  std::array<float, 4> mieScattering{};
  std::array<float, 4> mieExtinction{};
  std::array<float, 4> absorptionExtinction{};
  Vec3 groundAlbedo;
  float miePhaseG = 0.0f;
  float bottomRadius = 0.0f;
  float topRadius = 0.0f;
  float rayleighDensityExpScale = 0.0f;
  float mieDensityExpScale = 0.0f;
  // The aerosol layer's smoothstep edges (km; low > 1e8 when there is no top),
  // and the free-troposphere density (fraction of the layer's) with its
  // exp scale.
  float mieLayerLow = 1e9f;
  float mieLayerHigh = 2e9f;
  float mieBackground = 0.0f;
  float mieBackgroundExpScale = 0.0f;
  float ozonePeak = 25.0f; // km; none ozoneHalfWidth above and below
  float ozoneHalfWidth = 15.0f;
  // Effects::aerialDistanceScale (lighting.glsl applyAerialPerspective).
  float aerialDistanceScale = 1.0f;
  float pad = 0.0f;
};
static_assert(sizeof(GpuAtmosphere) == 128);

inline GpuAtmosphere toGpu(const Atmosphere &a) {
  GpuAtmosphere g;
  g.bottomRadius = a.bottomRadius;
  g.topRadius = a.topRadius;
  g.rayleighScattering = toSpectrum(a.rayleighScattering);
  g.rayleighDensityExpScale = -1.0f / a.rayleighScaleHeight;
  g.mieScattering = toSpectrum(a.mieScattering);
  g.mieExtinction = toSpectrum(a.mieExtinction);
  g.mieDensityExpScale = -1.0f / a.mieScaleHeight;
  g.miePhaseG = a.miePhaseG;
  if (a.mieLayerTop > 0.0f) {
    const float fade = std::max(a.mieLayerFade, 1e-3f);
    g.mieLayerLow = a.mieLayerTop - 0.5f * fade;
    g.mieLayerHigh = a.mieLayerTop + 0.5f * fade;
  }
  g.mieBackground = a.mieBackground;
  g.mieBackgroundExpScale = -1.0f / a.mieBackgroundScaleHeight;
  for (size_t i = 0; i < kOzoneSpectrum.size(); ++i) {
    g.absorptionExtinction[i] = kOzoneSpectrum[i] * a.ozoneAbsorption.y / kOzoneGreen;
  }
  g.ozonePeak = a.ozonePeak;
  g.groundAlbedo = a.groundAlbedo;
  return g;
}

constexpr uint32_t kMaxHeightPyramidLevels = 16;
// How far a ray toward the sun is followed, m. Must match kShadowRayLength in common.glsl.
constexpr float kShadowRayLength = 20000.0f;

struct GpuTerrain {
  // Min/max pyramid levels >= 1 (min | max << 16), level k at pyramidOffsets[k].
  VkDeviceAddress pyramid = 0;
  uint32_t pyramidOffsets[kMaxHeightPyramidLevels] = {};
  uint32_t pyramidLevels = 0; // stored: 1..pyramidLevels
  uint32_t enabled = 0; // kMadeTerrain, kGreyTerrain (path_tracing.glsl) or 0: procedural colours
  // In the bindless table: the samples (R16_UNORM, row 0 = north) and the normal map
  // (RG16_SNORM normal x, z; mipmapped, mirrored repeat).
  uint32_t heightTexture = 0;
  uint32_t normalTexture = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  float spacing = 0.0f;
  float minHeight = 0.0f;
  float heightScale = 0.0f;
  float snowLine = 4000.0f; // m; snow fades in over the 40 m above it
  // The ground turns to rock as the normal's y falls from [1] (48 degrees) to [0] (58).
  float rockNormalY[2] = {0.530f, 0.669f};
};
static_assert(sizeof(GpuTerrain) == 120);

// Must match WindLandTexel, WindSource and WindFieldBuffer in common.glsl:
// WindField (wind_field.h) for the shaders.
struct GpuWindLand {
  uint32_t flowXX = 0, flowZZ = 0, slope = 0;
  uint32_t open[2] = {};
};
static_assert(sizeof(GpuWindLand) == 20);
struct GpuWindSource {
  float positionRadius[4] = {};
  float velocityOutward[4] = {};
  float swirl[4] = {};
};
struct GpuWindField {
  float landPeriod[2] = {1.0f, 1.0f};
  float coverOrigin[2] = {};
  uint32_t landSize = 0;
  uint32_t coverWidth = 0, coverHeight = 0;
  float coverCell = 1.0f;
  VkDeviceAddress land = 0;
  VkDeviceAddress cover = 0;
  uint32_t sourceCount = 0;
  uint32_t pad[3] = {};
  GpuWindSource sources[kMaxWindSources];
};
static_assert(offsetof(GpuWindField, land) == 32);
static_assert(offsetof(GpuWindField, sources) == 64);
static_assert(kMaxWindSources == 16);

// Must match Wind in common.glsl (see wind.glsl): Air (wind_field.h).
struct GpuWind {
  float direction[2] = {1.0f, 0.0f};
  float speed10m = 0.0f;
  float gustiness = 0.0f;
  float offset[2] = {};
  float travel = 0.0f;
  float time = 0.0f; // s, wrapping every kWindTimePeriod
  VkDeviceAddress field = 0; // GpuWindField, in the frame's buffer
  float heating = 0.0f;
  float pad = 0.0f;
};
static_assert(sizeof(GpuWind) == 48);
// Must match kWindTimePeriod in common.glsl.
constexpr double kWindTimePeriod = 1024.0;

// Must match Weather in common.glsl (see weather.glsl). History samples are
// oldest first, their travel relative to the current travel (<= 0) so it
// stays precise however far the air has moved.
struct GpuWeather {
  float coverage = 0.0f;
  float type = 1.0f;
  float precipitation = 0.0f;
  float frontLineUpwind = kFrontLineUpwind;
  uint32_t historyCount = 0;
  uint32_t pad = 0;
  VkDeviceAddress history = 0;
};
static_assert(sizeof(GpuWeather) == 32);

// Clouds (clouds.glsl). Layer heights above sea level (m). The weather map:
// 512^2 texels over a 60 km window around the camera, texel-snapped.
constexpr float kCumulusBottom = 2800.0f;
constexpr float kCumulusTop = 4800.0f;
constexpr float kStratusBottom = 1700.0f;
constexpr float kStratusTop = 2800.0f;
constexpr uint32_t kWeatherMapResolution = 512;
constexpr double kWeatherMapSize = 60000.0;
// The weather map and the noise volumes move with the wind at this altitude.
constexpr float kCloudWindAltitude = 3000.0f;
// World-space tile periods (m). Every cloud noise tiles with kCloudNoisePeriod,
// so the wind offset is uploaded modulo it and stays precise however far the
// air has moved.
constexpr uint32_t kCloudNoisePeriod = 1u << 18;
constexpr uint32_t kWeatherCell = 4096;
constexpr uint32_t kBaseNoisePeriod = 8192;
constexpr uint32_t kDetailNoisePeriod = 256;
constexpr uint32_t kCurlNoisePeriod = 4096;
static_assert(kCloudNoisePeriod % kWeatherCell == 0 && kCloudNoisePeriod % kBaseNoisePeriod == 0 &&
              kCloudNoisePeriod % kDetailNoisePeriod == 0 &&
              kCloudNoisePeriod % kCurlNoisePeriod == 0);
// Volume sizes in texels (cloud_noise.comp).
constexpr uint32_t kBaseNoiseSize = 128;
constexpr uint32_t kDetailNoiseSize = 64;
constexpr uint32_t kEddyNoiseSize = 64;
constexpr uint32_t kCurlNoiseSize = 128;
// The weather noise's time coordinate: one lattice unit per this many game
// seconds (cells form and dissolve), periodic every kWeatherTimePeriod units.
constexpr double kWeatherCellLifetime = 1800.0;
constexpr uint32_t kWeatherTimePeriod = 64;
// The cloud shadow map: 1024^2 texels over 30 km (30 m texels) across the
// sun, centered on the camera, texel-snapped in the sun's frame.
constexpr uint32_t kCloudShadowResolution = 1024;
constexpr double kCloudShadowSize = 30720.0;
// Grown clouds use its two images as cloud_shade.glsl's maps, near and far.
constexpr float kCloudShadeTexel[2] = {25.0f, 160.0f};
// The sky capture (sky_capture.comp): an octahedral map of the whole sphere
// around the camera; each frame updates one texel of every 2x2 block.
constexpr uint32_t kSkyCaptureResolution = 64;
// The sky-view table (kSkyViewLutSize in atmosphere.glsl).
constexpr uint32_t kSkyViewSize[2] = {384, 432};

// The head of the grown clouds' buffer; the index entries follow. Must match
// CloudVolumeBuffer in common.glsl.
struct GpuCloudVolume {
  uint32_t atlas = 0;
  uint32_t sunDepth = 0;
  uint32_t sunScattered = 0;
  uint32_t skyScattered = 0;
  uint32_t atlasBricks[3] = {};
  uint32_t lightLevel = 0;
  uint32_t lightAcross = 0;
  uint32_t lightUp = 0;
  float lightCell = 0.0f;
  float lightCellUp = 0.0f;
  float ground = 0.0f;
  float bottom = 0.0f;
  float top = 0.0f;
  float peak = 0.0f;
  // The wind the clouds move in (CloudWind), its texture; `interval`: seconds to
  // the series' next moment.
  uint32_t wind = 0;
  uint32_t windAcross = 0;
  uint32_t windUp = 0;
  float windCell = 1.0f;
  float windCellUp = 1.0f;
  float windFloor = 0.0f;
  float windPeak = 0.0f;
  float interval = 0.0f;
  uint32_t air = 0;
  uint32_t room = 0;
  CloudVolumeLevel levels[kMaxCloudLevels];
};
static_assert(sizeof(GpuCloudVolume) == 224);

// Must match the push constants in cloud_light.comp.
struct CloudLightConstants {
  VkDeviceAddress sceneBuffer = 0;
  uint32_t pass = 0;
  float weight = 1.0f;
  uint32_t share = 1;
  uint32_t sky = 0;
  uint32_t sunOnly = 0;
  uint32_t pad = 0;
};

// Grown clouds of one height, and one series of them; which lies where is in the
// tiles after them (CloudTile). Must match GrownCloudsBuffer in common.glsl.
constexpr uint32_t kMaxCloudLayers = kCloudHeights;
constexpr uint32_t kMaxCloudSkies = 12;
static_assert(kMaxCloudSkies <= kNoSky);
struct GpuCloudLayer {
  // Where the first tile's corner lies (world xz, m).
  float offset[2] = {};
  // World heights that hold cloud (m).
  float bottom = 0.0f;
  float top = 0.0f;
  // Its skies' width, and how many corners of tiles kCloudTilePeriod of it hold.
  float tileBlock = 0.0f;
  uint32_t tiles = 0;
  uint32_t firstTile = 0;
  uint32_t spare = 0;
  // The finest cells, the largest extinction of any, the tallest light cell.
  float cell = 1.0f;
  float cellUp = 1.0f;
  float peak = 1.0f;
  float lightCellUp = 1.0f;
  float wind[2] = {1.0f, 0.0f};
  uint32_t levels = 0;
  uint32_t pad = 0;
  // Its windows on the shade maps, near and far.
  float shadeCorner[2][2] = {};
  float shadeBase[2][2] = {};
};
static_assert(sizeof(GpuCloudLayer) == 96);
struct GpuCloudSky {
  // GpuCloudVolume of the moment before now and of the one after.
  VkDeviceAddress volume = 0;
  VkDeviceAddress next = 0;
  // How far (0-1) from one moment to the other; below 0: still.
  float phase = -1.0f;
  float shade = 0.0f;
  uint32_t pad[2] = {};
};
static_assert(sizeof(GpuCloudSky) == 32);
struct GpuGrownClouds {
  GpuCloudLayer layers[kMaxCloudLayers];
  GpuCloudSky skies[kMaxCloudSkies];
};
static_assert(sizeof(GpuGrownClouds) == 768);
constexpr VkDeviceSize kCloudTileBytes =
    VkDeviceSize{kCloudTiles} * kCloudTiles * sizeof(CloudTile);

// Must match WeatherHistorySample in common.glsl.
struct GpuWeatherHistorySample {
  float travel = 0.0f;
  float coverage = 0.0f, type = 0.0f, precipitation = 0.0f;
};
static_assert(sizeof(GpuWeatherHistorySample) == 16);

// Must match Clouds in common.glsl (see clouds.glsl).
struct GpuClouds {
  float cumulusBottom = kCumulusBottom;
  float cumulusTop = kCumulusTop;
  float stratusBottom = kStratusBottom;
  float stratusTop = kStratusTop;
  float mapOrigin[2] = {};
  float mapSize = static_cast<float>(kWeatherMapSize);
  uint32_t mapResolution = kWeatherMapResolution;
  float windOffset[2] = {};
  float time = 0.0f;
  float timePeriod = static_cast<float>(kWeatherTimePeriod);
  float noisePeriod = static_cast<float>(kCloudNoisePeriod);
  float weatherCell = static_cast<float>(kWeatherCell);
  float baseNoisePeriod = static_cast<float>(kBaseNoisePeriod);
  float detailNoisePeriod = static_cast<float>(kDetailNoisePeriod);
  float curlNoisePeriod = static_cast<float>(kCurlNoisePeriod);
  uint32_t weatherMap = 0;
  uint32_t baseNoise = 0;
  uint32_t detailNoise = 0;
  uint32_t curlNoise = 0;
  uint32_t skyCapture = 0;
  // How far the cloud air moved since last frame (xz, m), for reprojection
  // and motion vectors.
  float windDisplacement[2] = {};
  // The cloud shadow map's frame (cloudShadowBasis), its size across the sun
  // (m; 0 = no cloud shadows), and the camera's offset from the map's center
  // in (right, up) (m).
  float shadowRight[3] = {};
  float shadowSize = 0.0f;
  float shadowUp[3] = {};
  uint32_t shadowResolution = kCloudShadowResolution;
  float shadowForward[3] = {};
  uint32_t shadowMap = 0;
  float shadowCamera[2] = {};
  // Coverage at the camera: the ground bounce's sunlit fraction.
  float groundCoverage = 0.0f;
  // How much of the cloud shadow surfaces take (Effects::cloudShadowStrength).
  float shadowStrength = 1.0f;
  // The grown clouds: how many layers (0 = none), the lowest first.
  uint32_t grownLayers = 0;
  uint32_t eddyNoise = 0;
  VkDeviceAddress grown = 0; // GpuGrownClouds
  float eddies = 0.0f; // CloudSettings::eddies
  float ground = 0.0f; // height (m) of the ground they grew over
  uint32_t shade = 0; // cloud_shade.glsl's maps in the texture table
  float stride = 1.0f; // CloudSettings::stride
};
static_assert(sizeof(GpuClouds) == 192);
static_assert(offsetof(GpuClouds, grown) == 168);
static_assert(offsetof(GpuClouds, windDisplacement) == 88);
static_assert(offsetof(GpuClouds, shadowRight) == 96);

// Must match Night in common.glsl. Light is relative to the main one's.
struct alignas(16) GpuNight {
  Vec3 otherDirection;
  float moonRadius = 0.0f;
  Vec3 other; // 0: nothing to see of it
  float stars = 0.0f;
  Vec3 moonDirection;
  float milkyWay = 0.0f;
  Vec3 sunDirection;
  float turn = 0.0f;
  Vec3 moonLuminance; // of its sunlit face
  uint32_t moonIsMain = 0;
  Vec3 airglow;
  float pad = 0.0f;
  Vec3 pole;
  float pad2 = 0.0f;
};

// The path tracer's radiance cache: kRadianceCells of a key (uint), the frame's
// sums (uvec4) and the mean (vec4) each. Must match RadianceCache in common.glsl
// and radiance_cache.glsl, the block radiance_cache_update.comp.
constexpr uint32_t kRadianceCells = 1u << 21;
constexpr uint32_t kRadianceBlock = 4;
struct GpuRadianceCache {
  VkDeviceAddress keys = 0;
  VkDeviceAddress sums = 0;
  VkDeviceAddress cells = 0;
  float angle = 0.025f;
  uint32_t on = 0;
  VkDeviceAddress rays = 0; // PathRay, one a pixel
  VkDeviceAddress ground = 0; // GpuLandTile, 0: none
  VkDeviceAddress land = 0;   // GpuLandLook, 0: none
  VkDeviceAddress loose = 0;  // GpuLooseHead, 0: nothing has left the land
};
static_assert(sizeof(GpuRadianceCache) == 64);
constexpr VkDeviceSize kPathRayBytes = 32;

// Must match SceneBuffer in the shaders (std430: each vec3 takes 16 bytes).
struct SceneData {
  Mat4 viewProjection;
  Mat4 currentViewProjection; // without the jitter
  Mat4 previousViewProjection;
  Vec3 sunDirection;
  float mipBias = 0.0f;
  Vec3 sunIlluminance;
  uint32_t frameIndex = 0;
  Vec3 cameraPosition;
  float sunAngularRadius = 0.0f;
  Vec3 previousCameraPosition;
  uint32_t whiteNoise = 0;
  VkDeviceAddress tlas = 0;
  VkDeviceAddress exposure = 0;
  VkDeviceAddress skyIrradiance = 0;
  float inverseResolution[2] = {};
  VkDeviceAddress vertices = 0;
  VkDeviceAddress indices = 0;
  VkDeviceAddress meshes = 0;
  VkDeviceAddress instances = 0;
  VkDeviceAddress materials = 0;
  alignas(16) GpuAtmosphere atmosphere;
  GpuTerrain terrain;
  alignas(16) Mat4 view; // without the jitter
  float projectionScale[2] = {};
  float nearPlane = 0.0f;
  // The terrain shadow-height map (common.glsl says what is what), and its far window.
  uint32_t terrainShadowMode = 0;
  VkDeviceAddress terrainShadowTexels = 0;
  float terrainShadowOrigin[2] = {};
  float terrainShadowAlong[2] = {};
  float terrainShadowAcross[2] = {};
  float terrainShadowTexel = 0.0f;
  uint32_t terrainShadowSize = 0;
  float terrainShadowPenumbra = 0.0f;
  uint32_t terrainShadowFarSize = 0;
  VkDeviceAddress terrainShadowFarTexels = 0;
  float terrainShadowFarOrigin[2] = {};
  float terrainShadowFarTexel = 0.0f;
  uint32_t pad0 = 0;
  GpuWind wind; // this frame's and the last one's, for motion
  GpuWind previousWind;
  GpuWeather weather;
  alignas(16) GpuClouds clouds;
  GpuNight night;
  GpuRadianceCache radiance;
};
// The members at their std430 offsets in common.glsl (spirv-dis).
static_assert(offsetof(SceneData, materials) == 320);
static_assert(offsetof(SceneData, atmosphere) == 336);
static_assert(offsetof(SceneData, terrain) == 464);
static_assert(offsetof(SceneData, view) == 592);
static_assert(offsetof(SceneData, terrainShadowTexels) == 672);
static_assert(offsetof(SceneData, terrainShadowFarTexels) == 720);
static_assert(offsetof(SceneData, wind) == 744);
static_assert(offsetof(SceneData, previousWind) == 792);
static_assert(offsetof(SceneData, weather) == 840);
static_assert(offsetof(SceneData, clouds) == 880);
static_assert(offsetof(SceneData, night) == 1072);
static_assert(offsetof(SceneData, radiance) == 1184);
static_assert(sizeof(SceneData) == 1248);

// Must match MeshInfo in common.glsl.
struct MeshInfo {
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  int32_t vertexOffset = 0;
  uint32_t materialIndex = 0;
  Vec3 halfExtent;
  float uvPerMetre = 0.0f; // on average over its surface, at size 1
  // uv = uvOffset + uvScale * the vertex's unorm16 pair (vertex_pack.h).
  float uvOffset[2] = {0.0f, 0.0f};
  float uvScale[2] = {1.0f, 1.0f};
};
static_assert(sizeof(MeshInfo) == 64);

// Must match InstanceData in common.glsl.
struct InstanceData {
  Mat4 transform;
  uint32_t meshIndex = 0;
  uint32_t pad[3] = {};
};
static_assert(sizeof(InstanceData) == 80);

// What a ray has met says its custom index in the traced scene, which has 24 bits: below
// kMaxInstances a hand-placed thing (InstanceData), then the land's tiles, then what stands on it.
constexpr uint32_t kMaxInstanceId = (1u << 24) - 1;
static_assert([] {
  VkAccelerationStructureInstanceKHR instance{};
  instance.instanceCustomIndex = kMaxInstanceId;
  return instance.instanceCustomIndex == kMaxInstanceId;
}());
static_assert(sizeof(VkAccelerationStructureInstanceKHR) == 64);
// Tiles of the land (renderer_land.cpp): custom indices from kLandBase name one. Must match
// kLandBase in common.glsl.
constexpr uint32_t kLandBase = 3u << 22;
constexpr uint32_t kMaxLandTiles = 1u << 14;
// What stands on the land (renderer_stands.cpp): from here on a custom index is a kind times
// kStandMeshes, and its mesh. Must match common.glsl.
constexpr uint32_t kStandBase = kLandBase + kMaxLandTiles;
constexpr uint32_t kStandMeshes = 1u << 14;
static_assert(kStandBase + kStandMeshes * 255 <= (1u << 24));
// Must match LandTile in common.glsl.
struct GpuLandTile {
  float corner[3] = {}; // its place in the world
  float step = 0;       // between texels as seen from above, m
  float drawn = 1;      // how much longer they are on its slope
  float wearMetres = 1.0f;
  uint32_t wearSize = 0;
  uint32_t material = 0;
  VkDeviceAddress texels = 0; // TileTexels
  VkDeviceAddress wear = 0;   // surfaceTexels() of what its sides wear
  VkDeviceAddress vertices = 0; // TileNet::Vertex
  VkDeviceAddress indices = 0;
};
static_assert(sizeof(GpuLandTile) == 64);
// The land from afar (terrain/ground_cover.h). Must match LandLook in common.glsl.
struct GpuLandLook {
  VkDeviceAddress colours = 0; // GroundCover::farColours()
  VkDeviceAddress bands = 0;   // the rock's beds: colour, how far out; every level after the other
  uint32_t width = 0, height = 0;
  float spacing = 1.0f;
  float bandBottom = 0.0f, bandStep = 0.1f;
  uint32_t bandCount = 0; // of the finest level, a power of two
  float dip[2] = {};
  VkDeviceAddress stands = 0; // eight floats a kind of what stands on it: tint, how much it varies; how coarse a stone's own picture is, uneven, sunk, sway
  VkDeviceAddress wear = 0;   // surfaceTexels() of the rock's scan
  uint32_t wearSize = 0;
  float wearMetres = 1.0f;
  VkDeviceAddress causes = 0; // GroundCover::causeTexels()
  VkDeviceAddress kinds = 0;  // GpuStand, all that stands on it
  uint32_t kindCount = 0;
  float seen = 1.0f; // things are there up to so many times their extent away; beyond, painted
  VkDeviceAddress shapes = 0; // GpuStandMesh
  float sway = 1.0f;  // the wind's strength, for plants
  uint32_t whole = 0; // tiles cover all the land there is: rays needn't look for it elsewhere
  uint32_t relief = 1; // LandSettings::relief
  float leafPixels = 1; // LandSettings::leafPixels
  VkDeviceAddress fars = 0; // GpuFarShape, one after the other
  VkDeviceAddress crumbs = 0; // surfaceHalves() of the first layer: what lies where nothing else does
  uint32_t crumbSize = 0;
  float crumbMetres = 1.0f;
  float crumbLow = 0.0f, crumbSpread = 1.0f; // its hollows, and how much its grains stand over them, m
  float crumbMean[3] = {1.0f, 1.0f, 1.0f};
  uint32_t spare2 = 0;
  VkDeviceAddress wearHeights = 0; // surfaceHalves() of the rock's scan
  VkDeviceAddress gusts = 0;       // the wind around the eye, this frame's and the last one's
  float rockMean[3] = {1.0f, 1.0f, 1.0f}; // RockFace::meanColour()
  uint32_t spare3 = 0;
  VkDeviceAddress fallen = 0; // GroundCover::fallenTexels()
  VkDeviceAddress cover = 0, coverTints = 0; // PlantCoverMap::texels(), four floats a cover; 0: none
  VkDeviceAddress moves = 0; // LandTrees::moves; 0: no trees
};
static_assert(sizeof(GpuLandLook) == 232);
// FarShape (far_shape.h) in 44 numbers. Must match farOf() in path_tracing.glsl.
struct GpuFarShape {
  std::array<uint32_t, 4> head{};    // two halves each: radius, tall; upward, through; above, beside; thinned for either
  std::array<uint32_t, 32> leaf{};   // two halves each, ring by ring, layer after layer
  std::array<uint32_t, 8> colour{};  // of each layer, square roots, unorm8
};
static_assert(sizeof(GpuFarShape) == 176);
// Must match land_stands.comp.
struct GpuStand {
  float every = 1, often = 1, low = 1, high = 1, extent = 1, sunk = 0, upright = 0, tilt = 0, clump = 1, clumped = 0;
  uint32_t firstMesh = 0, meshCount = 0;
  uint32_t levels = 1;
  float uneven = 0, dense = 1;
  float steepness[4] = {}, debris[4] = {}, water[4] = {}, stream[4] = {}, altitude[4] = {};
  float look[3] = {}, wide = 0;
  float sway = 0, beside = 0;
  uint32_t stones = 0;
  uint32_t far = 0;   // GpuFarShapes: the mean of its shapes
  float squares = 1;  // the mean of their sizes squared
  float blade = 0;    // how wide its blades and leaves are, m at size 1 (leafWidth())
  uint32_t layer = 0; // GroundStand::layer
  std::array<uint32_t, 2> covers{}; // PlantCoverMap::packed(); all 0: they don't matter to it
  uint32_t parts = 0; // one more than its place among the GpuTreeShapes; 0: it is no tree
  std::array<uint32_t, 2> buried{}; // as `covers`: the share of it that lies hidden there
  float bends = 0; // a tree: how easily it does so in the wind (TreeSpecies::sway)
};
static_assert(sizeof(GpuStand) == 208);
struct GpuStandMesh {
  std::array<std::array<float, 4>, 3> rows{};
  VkDeviceAddress structure = 0;
  float low = 0, high = 0;
  uint32_t customIndex = 0;
  float look[3] = {};
  float stray = 0; // from the finest one of its shape, m at size 1 (stray.h)
  uint32_t far = 0; // of its shape, what is left of it from afar
  float leaf = 0;   // how wide a cell of its leaves' opacity map is, m at size 1; 0: it has none
  float spare = 0;
};
static_assert(sizeof(GpuStandMesh) == 96);
struct GpuStandPush {
  VkDeviceAddress make = 0, stands = 0, meshes = 0, records = 0, counter = 0;
  float seen = 1; // times each kind's own
  float sway = 1;
  float eye[3] = {};
  uint32_t stand = 0; // and from bit 16 on how many squares wide
  int32_t from[2] = {};
  float pixel = 0; // its width over its distance
  uint32_t most = 0;
  VkDeviceAddress gusts = 0;
  uint32_t turn = 0; // whose frame of them
  float time = 0;    // the wind's
};
// A tree of the forest and what goes through them. Must match land_trees.comp.
struct GpuTree {
  float at[3] = {};      // where its model has its zero
  uint32_t scale = 0;    // sideways and up, times its model's own (half floats)
  uint32_t kindTurn = 0; // which of `stands`, and from bit 16 on which way it looks
  uint32_t key = 0;      // all of its chances come from it
};
static_assert(sizeof(GpuTree) == 24);
// A tree right before the eye is set together: each bough moves as one. Must match land_trees.comp.
struct GpuTreePiece {
  float at[3] = {}; // where it is held, in its model
  float length = 0;
  float along[3] = {};
  uint32_t trunk = 0;
  float low = 0, high = 0; // the straight length of trunk it is or stands on: from and to which height of its model
};
static_assert(sizeof(GpuTreePiece) == 40);
struct GpuTreeBit {
  float rows[12] = {}; // where it stands in its model
  VkDeviceAddress structure = 0;
  uint32_t customIndex = 0;
  uint32_t piece = 0; // of the shape's; and from bit 16 on GpuStandMesh::leaf, a half float
};
static_assert(sizeof(GpuTreeBit) == 64);
// What a shape is made of. Behind each other: pieces as they are seen from some metres off; then what is there of
// them right before the eye, wood and branches.
struct GpuTreeShape {
  VkDeviceAddress pieces = 0, bits = 0;
  uint32_t far = 0, all = 0;
};
static_assert(sizeof(GpuTreeShape) == 24);
// Trees that stand close together, asked for as one first. Must match land_trees.comp.
struct GpuTreePatch {
  float x = 0, top = 0, z = 0; // the middle of their feet, and the highest of them
  float bottom = 0;            // the lowest
  float radius = 0;            // of the circle around their feet, m
  float tall = 0;              // the most of any, or its width where that is more, m
  uint32_t first = 0, count = 0;
};
static_assert(sizeof(GpuTreePatch) == 32);
struct GpuTreePush {
  VkDeviceAddress stands = 0, meshes = 0, records = 0, counter = 0, trees = 0, patches = 0, found = 0;
  float pixel = 0;   // its width over its distance
  uint32_t most = 0; // records there is room for
  float eye[3] = {};
  uint32_t count = 0;
  float pixels = 1; // so many a tree has to be tall, or it isn't there
  float near = 0;   // so near a bough is seen with all its needles, m
  VkDeviceAddress horizon = 0; // LandHorizon; 0: what the land hides isn't left out
  VkDeviceAddress shapes = 0;  // GpuTreeShapes
  uint32_t bounces = 0;        // the finest level that bounced light meets
  float pieces = 0;            // so near a tree is seen as its pieces, m
  VkDeviceAddress air = 0;     // GpuTreeWind
  VkDeviceAddress moves = 0;   // LandTrees::moves
};
static_assert(sizeof(GpuTreePush) <= 128);
// The trees' wind. Must match tree_wind.glsl.
struct GpuTreeWind {
  VkDeviceAddress gusts = 0;
  float time = 0, before = 0; // now, and a frame ago
  uint32_t turn = 0;          // whose frame of the gusts is now
  float strength = 0;         // 0: nothing moves
  float reach = 80;           // m: further off none does
  uint32_t pad = 0;
};
static_assert(sizeof(GpuTreeWind) == 32);
// Must match land_horizon.comp.
struct GpuHorizonPush {
  VkDeviceAddress make = 0, horizon = 0;
  float eye[3] = {};
  uint32_t pad = 0;
};
// Must match land_gusts.comp and stand_wind.glsl.
constexpr uint32_t kGustCells = 256;
struct GpuGustPush {
  GpuWind wind;
  VkDeviceAddress gusts = 0;
  float eye[2] = {};
  uint32_t turn = 0, pad = 0;
};
// Behind the winds: what presses the plants around the eye. Must match stand_wind.glsl and land_press.comp.
constexpr int32_t kPressCells = 256;
constexpr float kPressCell = 0.125f; // m
constexpr VkDeviceSize kPressHead = (VkDeviceSize{2} * kGustCells * kGustCells + VkDeviceSize{1} * kPressCells * kPressCells) * 8, kGustBytes = kPressHead + 16;
struct GpuPresser {
  float at[4] = {}; // its middle, and how wide
  float velocity[4] = {};
};
struct GpuPressPush {
  VkDeviceAddress gusts = 0, pressers = 0;
  int32_t centre[2] = {}, before[2] = {};
  uint32_t count = 0, turn = 0;
  float seconds = 0;
  uint32_t pad = 0;
};
// What land_stands.comp counts, and what is in view. Must match its Counter.
struct GpuStandView {
  uint32_t count = 0;
  float shadow = 1; // a thing's shadow is up to so many times as long as the thing
  VkDeviceAddress left = 0; // GpuLeftSquare: where nothing stands any more; 0: nowhere
  float sides[4][4] = {}; // the view's, from the eye, pointing inwards
  float light[4] = {0, 1, 0, 0}; // the way to the sun, or the moon: where shadows come from
};
static_assert(sizeof(GpuStandView) == 96);
// A square whose stone has left it. The first of a table is its head: `layer`, what to mask the hash
// of a square with. Must match LeftSquares in land_stands.comp.
struct GpuLeftSquare {
  int32_t i = 0, j = 0;
  uint32_t layer = 0;
  uint32_t there = 0;
};
// What has left the land and moves by itself, by its place in the traced scene (renderer_loose.cpp).
// Must match LooseThings in common.glsl.
struct GpuLooseHead {
  uint32_t first = 0, count = 0; // its records in the traced scene
  uint32_t pad[2] = {};
};
struct GpuLooseThing {
  float now[3][4] = {}, before[3][4] = {}; // from its own space to the world's, seen from the eye; this frame and the one before
  float soil = 1; // how much of what lay on it is left
  float pad[3] = {};
};
static_assert(sizeof(GpuLooseHead) == 16 && sizeof(GpuLooseThing) == 112);
static_assert(offsetof(GpuStandPush, eye) == 48 && sizeof(GpuStandPush) == 96);
// What land_tile.comp makes the land from: must match land_make.glsl.
struct GpuMadeSurface {
  VkDeviceAddress texels = 0; // surfaceHalves()
  uint32_t size = 0;
  float metres = 1.0f;
};
struct GpuGroundLayer {
  GpuMadeSurface scan;
  float piece = 1, relief = 1, rockColour = 0, damp = 1, low = 0, spread = 1, ofBeds = 0, cushionHigh = 0;
  float steepness[4] = {}, debris[4] = {}, water[4] = {}, stream[4] = {}, altitude[4] = {};
  std::array<uint32_t, 2> covers{}; // as GpuStand's
  float cushionWide = 0, middle = 0;
};
static_assert(sizeof(GpuGroundLayer) == 144);
struct GpuLandMake {
  VkDeviceAddress beds = 0, loud = 0, causes = 0;
  uint32_t heightTexture = 0, heightLevels = 0;
  VkDeviceAddress bands = 0;
  GpuMadeSurface worn;
  uint32_t bedCount = 0, loudSize = 0;
  float massiveBed = 1, lean = 0, longCracks = 1, gullies = 0, gullyDepth = 0, slabs = 0, roughness = 0, weather = 0;
  uint32_t faceCount = 0;
  float faces[12] = {};
  float dip[2] = {}, mean[3] = {}, rockSteepness[2] = {};
  uint32_t causesWidth = 0, causesHeight = 0;
  float causesSpacing = 1;
  uint32_t heightsWidth = 0, heightsHeight = 0;
  float heightsSpacing = 1, minHeight = 0, heightScale = 1, bandBottom = 0, bandStep = 1;
  uint32_t bandCount = 0, layerCount = 0;
  float rockMean = 0, upright = 0;
  GpuGroundLayer layers[10];
  VkDeviceAddress kinds = 0; // GpuStand, all that stands on it
  uint32_t kindCount = 0, spare = 0;
  VkDeviceAddress fallen = 0; // GroundCover::fallenTexels()
  VkDeviceAddress cover = 0, coverTints = 0; // as GpuLandLook's
};
static_assert(offsetof(GpuLandMake, layers) == 232 && sizeof(GpuLandMake) == 232 + 10 * 144 + 40);
struct GpuLandJob {
  VkDeviceAddress scratch = 0, heights = 0, corners = 0, texels = 0;
  float x = 0, y = 0, cell = 0, spare = 0;
};
static_assert(sizeof(GpuLandJob) == 48);
struct GpuLandPush {
  VkDeviceAddress make = 0, jobs = 0;
};

// Must match the push constants in terrain_shadow.comp: one workgroup per
// line of the map.
struct TerrainShadowConstants {
  VkDeviceAddress scene = 0;
  VkDeviceAddress texels = 0;
  float origin[2] = {};
  float along[2] = {};
  float across[2] = {};
  float texel = 0.0f;
  uint32_t size = 0;
  float tanE = 0.0f;
  float maxLength = 0.0f;
};
static_assert(sizeof(TerrainShadowConstants) == 56);

// Must match ReferenceConstants in reference.comp.
struct ReferenceConstants {
  VkDeviceAddress sceneBuffer = 0;
  VkDeviceAddress sum = 0;
  VkDeviceAddress squares = 0;
  uint32_t frame = 0;
  uint32_t mode = 0;
  float cameraRight[3] = {};
  float tanHalfFovY = 0.0f;
  float cameraUp[3] = {};
  float aspect = 0.0f;
  float cameraForward[3] = {};
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t pad = 0;
};
static_assert(offsetof(ReferenceConstants, cameraRight) == 32);
static_assert(offsetof(ReferenceConstants, cameraUp) == 48);
static_assert(offsetof(ReferenceConstants, cameraForward) == 64);
static_assert(offsetof(ReferenceConstants, height) == 80);

// TLAS instance masks: shadow rays only test shadow casters.
constexpr uint8_t kShadowCasterMask = 0x01;
constexpr uint8_t kNonCasterMask = 0x02;
// What bounced light meets.
constexpr uint8_t kWholeMask = 0x08;

// Must match SkyIrradianceBuffer in exposure.glsl (std430: each vec3 takes 16
// bytes).
struct SkyIrradiance {
  float irradiance[3];
  float openIlluminance = 0.0f;
  float clearIrradiance[3];
  float daylight = 0.0f;
  float skyGlow[4];
  float skyDark[4];
  float openLight[4];
  float fading[4];
};
static_assert(sizeof(SkyIrradiance) == 96);

// Must match ExposureBuffer in exposure.glsl.
struct ExposureState {
  float exposure = 0.0f;
  float ev100 = 0.0f;
  float previousExposure = 0.0f;
  float whiteRed = 0.0f, whiteBlue = 0.0f; // log2 against green, of the light near the camera
  float whiteGain[3] = {1.0f, 1.0f, 1.0f};
  float card = 0.0f;   // cd/m^2 of a white card in the light near the camera
  float chroma = 1.0f; // times as strong as they are, what colours are shown with
};
static_assert(sizeof(ExposureState) == 40);

// Eye and Screen (post/eye.h). Must match EyeBuffer in post.glsl.
struct GpuEye {
  uint32_t on = 0;
  uint32_t lightKnown = 0; // light and the surfaces' own colour are known apart
  float lighter = 0, open = 0, highlights = 0, colour = 0;
  float whiteCool = 0, whiteWarm = 0, whiteOpen = 0, whitePace = 0;
  float screenWhite = 200;
  float brightFrom = 0;
  bool operator==(const GpuEye &) const = default;
};
static_assert(sizeof(GpuEye) == 48);

constexpr uint32_t kHistogramBins = 256;

// Must match the push_constant block in post.glsl.
// Must match BloomConstants in bloom.comp.
struct BloomConstants {
  float scatter = 0.0f;
  float intensity = 0.0f;
};
static_assert(sizeof(BloomConstants) == 8);

struct PostConstants {
  float deltaSeconds = 0.0f;
  VkDeviceAddress histogram = 0;
  VkDeviceAddress exposure = 0;
  float exposureCompensation = 0.0f;
  // The grade's exposure (Grade::exposureEv), applied in the LUT after the
  // meter; exposure.comp gives it back to views held at the shade bound.
  float gradeExposureEv = 0.0f;
  VkDeviceAddress skyIrradiance = 0;
  // Effects::exposureShade.
  float exposureShade = 0.0f;
  // Exposure (renderer.h).
  float adaptation = 0;
  float lowestEv = 0;
  float highestEv = 0;
  float bias = 0;
  float highlights = 0;
  float shadeLift = 0;
  uint32_t daylightMeter = 0;
  float daylightBias = 0;
  float duskFrom = 0;
  float duskFade = 0;
  float duskMost = 0;
  float glare = 0;
  float localFrom = 0;
  float localHighlights = 1;
  float localShadows = 1;
  float glareFade = 0;
  float nightSight = 0;
  uint32_t motionSharpness = 0; // tonemap.frag; halves: how much, and frames a second
  float restSharpness = 0;
  VkDeviceAddress eye = 0; // GpuEye
};
static_assert(offsetof(PostConstants, gradeExposureEv) == 28);
static_assert(offsetof(PostConstants, exposureShade) == 40);
static_assert(offsetof(PostConstants, localFrom) == 92);
static_assert(sizeof(PostConstants) == 128);

// The grid of brightness across the picture (local_light.comp); its depth is
// kLocalLightBins in post.glsl.
constexpr VkExtent3D kLocalLightSize{48, 32, 32};

// Must match GradeBuffer in grade_lut.comp: Grade with the white balance as
// a matrix and the exposure as a scale, both computed on the CPU.
struct GpuGrade {
  float whiteBalance[3][4] = {}; // rows; w unused
  float slope[4] = {};
  float offset[4] = {};
  float power[4] = {};
  float exposureScale = 1.0f;
  float contrast = 1.0f;
  float saturation = 1.0f;
  float highlightChroma = 0.0f;
  // Greens, blues, browns: centre and half-width (degrees), hue shift
  // (degrees), saturation.
  float bands[3][4] = {};
  float straight = 0.0f; // Grade::straight
  float hueHold = 0.0f;
  float depth = 0.0f;
  float peak = 0.0f; // Grade::peak
};
static_assert(sizeof(GpuGrade) == 176);

// Must match the push_constant block in grade_lut.comp.
struct GradeConstants {
  VkDeviceAddress grade = 0;
};
static_assert(sizeof(GradeConstants) == 8);

// Must match the push_constant block in the shaders.
struct PushConstants {
  VkDeviceAddress sceneBuffer = 0;
  // Two numbers of the pass's own (paths: bounces | samples << 8; the light cache: rows).
  uint32_t drawList = 0;
  float value = 0.0f;
};
static_assert(sizeof(PushConstants) == 16);

// Must match CloudConstants in clouds_temporal.glsl.
struct CloudConstants {
  VkDeviceAddress sceneBuffer = 0;
  // 0 on the first frame at this cloud resolution (no usable history).
  uint32_t historyValid = 0;
  uint32_t inLayer = 0;
  // Effects::cloudOutline (the composite's sharpening).
  float outline = 0.0f;
  // Effects::cloudFootprint (the view march's jitter and detail noise mip).
  uint32_t footprint = 0;
  // Effects::cloudBaseLight (the view march's and the sky capture's lighting).
  float baseLight = 0.0f;
  // Effects::cloudCirrusBreakup (the view march's cirrus).
  float cirrusBreakup = 0.0f;
  // Effects::cloudFlatBase (the view march and the sky capture).
  float flatBase = 0.0f;
  // Effects::cloudCirrusVeil (the view march's cirrus).
  float cirrusVeil = 0.0f;
  // Effects::cloudSunMarch (the view march and the sky capture).
  uint32_t sunMarch = 0;
  // Effects::cloudForwardDiffuse (the view march and the sky capture).
  float forwardDiffuse = 0.0f;
  // CloudSettings::steps (the view march through grown clouds).
  uint32_t steps = 0;
  // CloudSettings::skylight (the view march and the sky capture).
  float skylight = 1.0f;
  // CloudSettings::block (the view march and the resolve).
  uint32_t block = 1;
  // The blocks marched a frame (CloudSettings::looks), of all.
  float share = 1.0f;
  // The blocks to march (clouds_plan.comp).
  VkDeviceAddress list = 0;
  // CloudSettings::rest.
  uint32_t restMost = 0;
  float shares = 0.0f; // of all frames so far, modulo 8
  uint32_t layers = ~0u; // marched, a bit each
  uint32_t far = 0; // of the far clouds' picture: 1 this is it, 2 it goes with this
  uint32_t stillFor = 0; // frames, the last ones, that together moved the view less than a pixel
};
static_assert(sizeof(CloudConstants) == 96);

// Must match Material in common.glsl.
constexpr uint32_t kNoTexture = 0xFFFFFFFFu;
constexpr uint32_t kMaterialAlphaMask = 2u;

struct GpuMaterial {
  float baseColorFactor[4] = {};
  Vec3 emissiveFactor;
  float metallicFactor = 0.0f;
  float roughnessFactor = 0.0f;
  float normalScale = 0.0f;
  float occlusionStrength = 0.0f;
  float alphaCutoff = 0.0f;
  uint32_t baseColorTexture = kNoTexture;
  uint32_t metallicRoughnessTexture = kNoTexture;
  uint32_t normalTexture = kNoTexture;
  uint32_t occlusionTexture = kNoTexture;
  uint32_t emissiveTexture = kNoTexture;
  uint32_t flags = 0;
  float diffuseTransmission = 0.0f;
  uint32_t diffuseTransmissionColorTexture = kNoTexture;
  Vec3 diffuseTransmissionColor;
  float pad = 0.0f;
};
static_assert(sizeof(GpuMaterial) == 96);
static_assert(offsetof(GpuMaterial, diffuseTransmissionColor) == 80);

inline uint32_t textureIndex(const std::optional<TextureId> &texture) {
  return texture ? texture->index : kNoTexture;
}

inline GpuMaterial toGpu(const MaterialData &m) {
  GpuMaterial g;
  std::copy(std::begin(m.baseColorFactor), std::end(m.baseColorFactor),
            g.baseColorFactor);
  g.emissiveFactor = m.emissiveFactor;
  g.metallicFactor = m.metallicFactor;
  g.roughnessFactor = m.roughnessFactor;
  g.normalScale = m.normalScale;
  g.occlusionStrength = m.occlusionStrength;
  g.baseColorTexture = textureIndex(m.baseColorTexture);
  g.metallicRoughnessTexture = textureIndex(m.metallicRoughnessTexture);
  g.normalTexture = textureIndex(m.normalTexture);
  g.occlusionTexture = textureIndex(m.occlusionTexture);
  g.emissiveTexture = textureIndex(m.emissiveTexture);
  g.alphaCutoff = m.alphaCutoff;
  g.flags = m.alphaMode == AlphaMode::Mask ? kMaterialAlphaMask : 0u;
  g.diffuseTransmission = m.diffuseTransmission;
  g.diffuseTransmissionColorTexture = textureIndex(m.diffuseTransmissionColorTexture);
  g.diffuseTransmissionColor = m.diffuseTransmissionColor;
  return g;
}
constexpr VkShaderStageFlags kScenePushStages =
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

struct FrameData {
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
  VkFence renderFence = VK_NULL_HANDLE;
  VkSemaphore imageAvailable = VK_NULL_HANDLE;
  Buffer sceneBuffer;
  // CPU-written when hand-placed instances change: their table (InstanceData) and their TLAS
  // records (copied into Renderer::Impl::tlasRecords). Per frame because the CPU may write them
  // while the other frame's commands still read its own.
  Buffer instanceStaging;
  Buffer instanceBuffer;
  // GpuWeather::history: kWeatherHistoryCapacity WeatherHistorySamples.
  Buffer weatherHistory;
  Buffer grownClouds; // GpuGrownClouds, then every layer's tiles
  Buffer windField; // two GpuWindField: this frame's, the last one's
};

// The NVIDIA driver leaks a few KB during device creation and on the first
// acceleration structure build in each command buffer. LeakSanitizer ignores
// allocations made while one of these lives; elsewhere it's a no-op.
#ifdef MERIDIAN_HAS_LSAN
using DriverLeakScope = __lsan::ScopedDisabler;
#else
struct DriverLeakScope {};
#endif

} // namespace meridian
