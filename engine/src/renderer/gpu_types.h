// GPU-side constants and data layouts. Structs marked "must match" mirror
// GLSL declarations in engine/shaders; change both together.
#pragma once

#include <meridian/cluster_lod/cluster.h>
#include <meridian/far_forest/far_forest.h>
#include <meridian/placement/placement.h>
#include <meridian/renderer/renderer.h>
#include <meridian/lighting/shadow_cascades.h>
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
// The sun's exposed radiance per pixel, for the contact shadow pass.
// RGBA16F, not B10G11R11: rounding up in the packed format would remove
// more sun than the pixel got and tint the contact shadow.
constexpr VkFormat kSunLightFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
// Scene attachment 7, debug_id.glsl: kind | instance, cluster, distance, material.
constexpr VkFormat kDebugIdFormat = VK_FORMAT_R32G32B32A32_UINT;
// Scene attachment 7 with the visibility buffer (visibility_buffer.h).
constexpr VkFormat kVisibilityIdFormat = VK_FORMAT_R32G32_UINT;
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
// Depth pyramid levels: enough for a 32768-pixel-wide screen.
constexpr uint32_t kMaxPyramidLevels = 16;
constexpr uint32_t kMaxBloomLevels = 8;
// Shared geometry pools (bump-allocated; real streaming will need an
// allocator with frees) grow by at least 1.5x when uploadMesh needs more,
// from kMinPoolBytes. What bounds them besides maxBufferSize: work
// items pack a first cluster index into 26 bits (cull.glsl), vertex offsets
// are int32, other offsets uint32; kMaxMeshes sizes the fixed mesh table.
constexpr VkDeviceSize kMinPoolBytes = 1u << 20;
constexpr VkBufferUsageFlags kPoolUsage =
    VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
    VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
constexpr VkBufferUsageFlags kVertexPoolUsage =
    kPoolUsage | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
constexpr VkBufferUsageFlags kIndexPoolUsage = kVertexPoolUsage | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
constexpr uint32_t kMaxClusterIndex = 1u << 26;
constexpr uint32_t kMaxMeshes = 65536;
// Cluster draw lists: opaque, opaque double-sided, masked, masked
// double-sided. Blended meshes (kDrawBucketBlended) are drawn from the CPU,
// sorted back to front.
constexpr uint32_t kDrawBuckets = 4;
// Per culling phase: work items (up to 64 clusters of one instance each) and
// drawn clusters per draw list; clusters to retest in phase 1. Overflow is
// dropped and counted, and the counts that size indirect dispatches stay at
// capacity (the device must allow dispatches that large).
// List caps: the most the six evidence views need at 1440p, plus 50%
// (decisions.md "Cull list caps from measured need").
constexpr uint32_t kMaxWorkItems = 8950000;
// Per culling phase: instance chunks (up to 64 consecutive ids) the cell cull
// emits. Every cell of the crop visible needs ~55K + 2.9M / 64 = ~100K.
constexpr uint32_t kMaxChunks = 1u << 17;
constexpr uint32_t kMaxDrawnClusters = 1u << 21;
constexpr uint32_t kMaxRetestClusters = 1u << 20;
// The cluster BVH traversal: kBvhDepths dispatches per phase at most, over
// three node queues of (instance, node) entries (cluster_traverse.comp).
constexpr uint32_t kBvhDepths = 12;
constexpr uint32_t kMaxTraversalNodes = 5460000;
constexpr uint32_t kDrawBucketBlended = 4;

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
  uint32_t drawBucket = 0;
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
  // tracing. Built when an instance first uses the mesh (placed prototypes
  // have their own).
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
  // Earth's ozone: densest at 25 km, none 15 km above and below.
  float ozonePeak = 25.0f;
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
  g.groundAlbedo = a.groundAlbedo;
  return g;
}

// Must match TerrainLayer in common.glsl.
struct GpuTerrainLayer {
  uint32_t baseColor = 0;
  uint32_t normal = 0;
  uint32_t arm = 0;
  uint32_t height = 0;
  float tileSize = 0.0f;
  float heightScale = 0.0f;
  // The camera position wrapped by the layer's period (renderer_frame.cpp).
  float offset[3] = {};
  float occlusionStrength = 1.0f;
  float albedoScale[3] = {1.0f, 1.0f, 1.0f};
};
static_assert(sizeof(GpuTerrainLayer) == 52);

// Terrain texture coordinates (mesh.frag) are the camera-relative position
// plus the camera position wrapped by a period, so they stay small and
// precise anywhere on the map. Layers repeat every kTerrainWrapTiles tiles;
// along the hex rows (z for the planar layers, y for the rock's hex-tiled
// sides) they repeat every kTerrainHexWrapRows rows of hex cells (sqrt(3)/4
// tiles each, so 256.3 tiles), since no whole number of tiles is a whole
// number of rows. The ground's mix noise repeats
// every kTerrainNoiseWrap meters.
// Must match kHexCellsPerRepeat, kHexWrapColumns, kHexWrapRows,
// kNoiseCell and kNoiseWrapCells in mesh.frag.
constexpr int kTerrainWrapTiles = 256;
constexpr int kTerrainHexCellsPerRepeat = 2;
constexpr int kTerrainHexWrapColumns = 512;
constexpr int kTerrainHexWrapRows = 592;
constexpr double kTerrainNoiseCell = 40.0;
constexpr int kTerrainNoiseWrapCells = 100;
constexpr double kTerrainNoiseWrap = kTerrainNoiseCell * kTerrainNoiseWrapCells;
static_assert(kTerrainHexWrapColumns == kTerrainHexCellsPerRepeat * kTerrainWrapTiles);
static_assert(kTerrainHexWrapRows % 2 == 0,
              "a period along z is the hex lattice step (-rows / 2, rows)");
static_assert(kTerrainNoiseWrapCells % 10 == 0,
              "mesh.frag's noise octaves at 0.1x to 8x need whole cells per wrap");

// CDLOD terrain quadtree (terrain.glsl): level 0 nodes are 16 m, 32x32
// quads of 0.5 m; each level doubles. The root covers 1049 km around the
// origin: the horizon up to ~20 km altitude. Level 0's LOD range in meters;
// each level's range doubles.
constexpr uint32_t kTerrainRootLevel = 16;
// Taller than any placed object or model above the terrain, for the sun
// shadow cascades' depth range.
constexpr double kTallestCaster = 150.0;
static_assert(kTerrainRootLevel <= 16,
              "terrain node encoding (terrain.glsl) holds 16-bit x/z and a 5-bit level");
constexpr float kTerrainLodRange0 = 80.0f;
// Must match terrain.glsl. Capacity of each selection list and of the
// terrain draw list. Overflow is dropped and counted in
// DrawCounters::overflow.
constexpr uint32_t kMaxTerrainNodes = 8192;
// Must match terrain.glsl. Mesh shader workgroups per drawn node (4x4
// blocks of 8x8 quads).
constexpr uint32_t kTerrainTasksPerNode = 16;
constexpr uint32_t kMaxHeightPyramidLevels = 16;

// Must match Terrain in common.glsl. Layers grouped by TerrainRole, in
// role order; rock (triplanar) last.
constexpr int kTerrainRoles = static_cast<int>(TerrainRole::Count);
struct GpuTerrain {
  GpuTerrainLayer layers[kMaxTerrainLayers];
  // Per TerrainRole: its first layer | variant count << 8.
  uint32_t roles[kTerrainRoles] = {};
  uint32_t layerCount = 0;
  // A TerrainMaterial is set (procedural colors otherwise).
  uint32_t enabled = 0;
  float snowLine = TerrainMaterial{}.snowLine;
  // Bindless texture indices: the samples (R16_UNORM, row 0 = north) and
  // the normal map (RG16_SNORM normal x, z; mipmapped, mirrored repeat).
  uint32_t heightTexture = 0;
  uint32_t normalTexture = 0;
  // Min/max pyramid levels >= 1 (min | max << 16), level k at
  // pyramidOffsets[k].
  VkDeviceAddress pyramid = 0;
  // This frame's selected nodes (terrain_select.comp -> terrain.mesh).
  VkDeviceAddress nodes = 0;
  uint32_t pyramidOffsets[kMaxHeightPyramidLevels] = {};
  // Stored levels: 1..pyramidLevels.
  uint32_t pyramidLevels = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  float spacing = 0.0f;
  float minHeight = 0.0f;
  float heightScale = 0.0f;
  float lodRange0 = 0.0f;
  uint32_t rootLevel = 0;
  // The camera's x/z wrapped by kTerrainNoiseWrap.
  float noiseOffset[2] = {};
  float rockNormalY[2] = {kRockNormalY[0], kRockNormalY[1]};
  // The forest floor (surface.glsl forestDensity), when forestEnabled: the
  // forest layer's density per geo texel (R16_UNORM, bindless, linear
  // clamp), baked at setPlacement. forestEnabled 2: the floor under closed
  // canopy only (TerrainMaterial::forestFloorClosedOnly).
  uint32_t forestTexture = 0;
  uint32_t forestEnabled = 0;
  // The sward (surface.glsl swardDensity), when swardEnabled: its placement
  // layer's density per geo texel (R8_UNORM, bindless, linear clamp).
  uint32_t swardTexture = 0;
  uint32_t swardEnabled = 0;
  float detailScale = 1.0f; // terrain_detail.glsl: 0 turns the detail relief off
  // TerrainMaterial::sward; depth 0 = off.
  float swardClumpSize = 0.0f;
  float swardDepth = 0.0f;
  float swardExtinction = 0.0f;
  float swardTransmission = 0.0f;
  float swardFullDistance = 0.0f;
  float swardColor[3] = {};
  // Sward::clumpsPerArea x the clump area (surface.glsl swardCover).
  float swardCoverScale = 0.0f;
  // Effects::swardCanopy: 1 = the canopy BRDF, 0 = Lambert.
  float swardCanopy = 1.0f;
  // TerrainMaterial::swardMottle (surface.glsl).
  float swardMottle = 0.0f;
  // TerrainMaterial::swardNearScale, 10:10:10 bits of 0..2 (surface.glsl
  // terrainSurface), and swardFarDistance; 0 = one colour at every distance.
  // Bits 30-31 of swardNearScale: TerrainMaterial::swardGrain x 3.
  uint32_t swardNearScale = 0;
  float swardFarDistance = 0.0f; // ends the struct on a 16-byte boundary
};
static_assert(sizeof(GpuTerrain) == 1088);

inline GpuTerrainLayer toGpu(const TerrainLayer &layer) {
  return {layer.baseColor.index, layer.normal.index, layer.arm.index,
          layer.height.index, layer.tileSize, layer.heightScale, {}, layer.occlusionStrength,
          {layer.albedoScale[0], layer.albedoScale[1], layer.albedoScale[2]}};
}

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

// Must match SunShadowCascade in common.glsl. `origin` is the cascade's
// center relative to the camera; the light basis is shared (GpuSunShadows).
struct alignas(16) GpuSunShadowCascade {
  float origin[3] = {};
  float halfSize = 0.0f;
  float texel = 0.0f;
  float depthNear = 0.0f;
  float depthFar = 0.0f;
  uint32_t texture = 0;
  float radius = 0.0f;
  uint32_t valid = 0;
  uint32_t pad[2] = {};
};
static_assert(sizeof(GpuSunShadowCascade) == 48);

// Must match SunShadows in common.glsl: the light basis (u, v across the
// map, d away from the sun) and one cascade per kShadowCascades.
struct alignas(16) GpuSunShadows {
  GpuSunShadowCascade cascades[kShadowCascades];
  float u[3] = {};
  float pad0 = 0.0f;
  float v[3] = {};
  float pad1 = 0.0f;
  float d[3] = {};
  float pad2 = 0.0f;
};
static_assert(sizeof(GpuSunShadows) == 432);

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

// SceneData.voxelCoverage holds the jitter phase in 8 bits: past this many
// phases (render scale under about 0.177) the voxel phase sequence cycles
// over this many frames instead of the jitter cycle.
constexpr uint32_t kMaxVoxelCoveragePhases = 256;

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
  Mat4 currentViewProjection;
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
  uint32_t instanceCount = 0;
  uint32_t pad1 = 0;
  float frustumPlanes[6][4] = {};
  GpuAtmosphere atmosphere;
  GpuTerrain terrain;
  // For occlusion culling: unjittered view (this frame's and last frame's,
  // which made the pyramid phase 0 tests against) and the projection's x/y
  // scale and near plane.
  Mat4 view;
  Mat4 previousView;
  float projectionScale[2] = {};
  float nearPlane = 0.0f;
  // LOD selection: the largest allowed simplification error on screen.
  float lodErrorPixels = 1.0f;
  // Cluster hierarchies and the culled cluster draw lists.
  VkDeviceAddress clusters = 0;
  VkDeviceAddress clusterVertices = 0;
  VkDeviceAddress clusterTriangles = 0;
  VkDeviceAddress drawLists = 0;
  // Placement (renderer_placement.cpp): the placed table, the cell table
  // and the cell grid (PlacementGrid).
  VkDeviceAddress placedInstances = 0;
  VkDeviceAddress cells = 0;
  int32_t cellGrid[2] = {};
  uint32_t cellGridSize[2] = {};
  // PrototypeInfo per prototype and the mesh lists they index.
  VkDeviceAddress prototypes = 0;
  VkDeviceAddress prototypeMeshes = 0;
  // The static placed instances; the streamed ring's ids follow them.
  uint32_t placedCount = 0;
  // Cells: the largest layer draw distance (0: some layer has none) and how
  // far instances' bounds reach past their cell horizontally.
  float cellDrawDistance = 0.0f;
  float cellMargin = 0.0f;
  // Bit 0: farField is set, cells past the far switch draw their voxels.
  // Bit 1: forest patches draw (built, and Effects::forestPatches).
  uint32_t farFieldEnabled = 0;
  // Streamed placement: the ring's instances, the streamed cell records
  // (after the grid's cells in `cells`), and per streamed layer
  // (fullDensity, maxDistance), per ring instance threshold | layer << 16,
  // per record its cell coordinates.
  uint32_t ringCount = 0;
  uint32_t streamRecordCount = 0;
  float cutoutMipBias = 0.0f;
  // Effects: the GI probes' canopy clumping index (gi_probes.comp).
  float giCanopyClumping = 1.0f;
  VkDeviceAddress streamLayers = 0;
  VkDeviceAddress streamThresholds = 0;
  VkDeviceAddress streamCoords = 0;
  // Every mesh's cluster group BVH nodes and DAG levels.
  VkDeviceAddress clusterNodes = 0;
  VkDeviceAddress clusterLevels = 0;
  float parallaxDepthScale = 1.0f;
  float parallaxSelfShadow = 1.0f;
  float microShadowStrength = 1.0f;
  float contactLengthScale = 1.0f;
  // The global wind, this frame's and last frame's (for motion vectors).
  GpuWind wind;
  GpuWind previousWind;
  GpuWeather weather;
  // std430 aligns Clouds (vec3 members) to 16 bytes.
  alignas(16) GpuClouds clouds;
  // The far field (GpuFarField) and the list of far cells the cell cull
  // appends for voxel.mesh (cell | level << 30, one per cell).
  VkDeviceAddress farField = 0;
  VkDeviceAddress farCellList = 0;
  // Whether receivers beyond kFarShadowDistance (lighting.glsl) trace the
  // far field instead of the TLAS's far-field trees (needs farField).
  uint32_t voxelFarShadows = 0;
  // GI (gi.glsl): 0 off, 1 probes; the probe buffer (GpuGiHeader + probes).
  uint32_t giMode = 0;
  VkDeviceAddress gi = 0;
  // The far shadow map receivers read (far_forest.h): its texels (two 16-bit
  // depths per word), the frame (u, v, d axes, minima, texel and depth
  // meters, size) and whether it serves this frame.
  VkDeviceAddress farShadowTexels = 0;
  float farShadowU[3] = {};
  float farShadowV[3] = {};
  float farShadowD[3] = {};
  float farShadowMinU = 0.0f, farShadowMinV = 0.0f, farShadowMinD = 0.0f;
  float farShadowTexel = 0.0f, farShadowDepth = 0.0f;
  uint32_t farShadowWidth = 0, farShadowHeight = 0;
  uint32_t farShadowMode = 0;
  // Renderer::setFoliageRoughnessFloor.
  float foliageRoughnessFloor = 0.0f;
  // Raster sun shadows: 1 in a cascade's own copy (orthographic view: no
  // curvature, no occlusion culling), the copy's pixels per meter (0 =
  // perspective), the sun shadow mode (0 raster, 1 rt) and the cascades.
  uint32_t shadowView = 0;
  float orthoPixelsPerMeter = 0.0f;
  uint32_t shadowMode = 0;
  // A shadow view's draw distances grow by the camera's largest drift
  // before the cascade re-centres, so its casters cover what the main view
  // draws until then.
  float shadowDrawMargin = 0.0f;
  GpuSunShadows sunShadows;
  // The voxel pools (GpuVoxelPools), the voxel lists (per phase
  // kMaxVoxelInstances entries (instance, voxel cluster), then per phase
  // kMaxVoxelQuads entries (cluster entry | terrain sun << 31, pool brick
  // << 6 | voxel)) and the DrawCounters (voxel_instance.mesh reads its
  // counts). voxelLod: voxel clusters replace triangles (VoxelLod: 0
  // triangles everywhere, 1 on; voxelLodAt in common.glsl).
  VkDeviceAddress voxelPools = 0;
  VkDeviceAddress voxelInstances = 0;
  VkDeviceAddress drawCounters = 0;
  uint32_t voxelLod = 0;
  // The terrain shadow-height map (renderer_terrain_shadow.cpp): whether it
  // serves, its texels (RG32F: the height the terrain lets the sun through
  // above, the distance to that occluder), the window's origin (x, z), unit
  // axes away from the sun and across it, texel meters, size (square) and
  // the penumbra width per meter of occluder distance.
  uint32_t terrainShadowMode = 0;
  VkDeviceAddress terrainShadowTexels = 0;
  float terrainShadowOrigin[2] = {};
  float terrainShadowAlong[2] = {};
  float terrainShadowAcross[2] = {};
  float terrainShadowTexel = 0.0f;
  uint32_t terrainShadowSize = 0;
  float terrainShadowPenumbra = 0.0f;
  // 1 in the coarsest cascade's copy: its trees cast as their far cells'
  // voxels (cell_cull.comp, voxel_shadow.frag).
  uint32_t shadowFarCells = 0;
  // Debug only (debug_id.glsl): solo/hide (mode << 30 | target id) and the
  // per-pixel light split buffer; 0 unless a debug view, the report or a
  // filter is on.
  uint32_t debugFilter = 0;
  uint32_t debugLightStride = 0;
  VkDeviceAddress debugLight = 0;
  // The main view keeps the triangles of instances within this many meters
  // (Renderer::setVoxelNear).
  float voxelNear = 0.0f;
  // The main view's voxel coverage rule (VoxelCoverage) | jitter phase << 8
  // | phases per cycle << 16 (voxel_lod.glsl), the cycle at most
  // kMaxVoxelCoveragePhases.
  uint32_t voxelCoverage = 0;
  // Renderer::setFoliageSpecularAa.
  uint32_t foliageSpecularAa = 0;
  // Renderer::setLeafLight.
  uint32_t leafLight = 0;
  uint32_t pad6 = 0;
  // Renderer::setCrownFill.
  uint32_t crownFill = 0;
  // Renderer::setVoxelSelfShadow.
  float voxelSelfShadow = 0.0f;
  // Renderer::setCascadeBlend.
  float cascadeBlend = 0.15f;
  // The far window of the shadow-height map (same axes and penumbra; size
  // 0: none): texels, origin, texel meters, size.
  VkDeviceAddress terrainShadowFarTexels = 0;
  float terrainShadowFarOrigin[2] = {};
  float terrainShadowFarTexel = 0.0f;
  uint32_t terrainShadowFarSize = 0;
  // GiMode::Hybrid: the texture table index of last frame's near field
  // (lighting.glsl nearFieldAt); its bounce is at nearField + 1.
  uint32_t nearField = 0;
  // A scrolling cascade's copy (--shadow-scroll): instances with a draw
  // distance cast at any distance if their bounding radius is at least
  // this, else not at all, so its texels don't depend on where they were
  // rendered from (0: the draw distance plus shadowDrawMargin applies).
  float shadowCasterRadius = 0.0f;
  // Renderer::setVoxelFine (common.glsl voxelPixelsAt).
  float voxelFine = 0.0f;
  // Renderer::setVoxelLeafAmbient.
  uint32_t voxelLeafAmbient = 0;
  // Renderer::setSkyReflection.
  uint32_t skyReflection = 0;
  // Renderer::setShadeLight.
  uint32_t shadeLight = 0;
  // Effects::farMatte.
  uint32_t farMatte = 0;
  // Effects::groundCanopy.
  uint32_t groundCanopy = 0;
  // GpuMoving while plants move in the TLAS, else 0.
  VkDeviceAddress moving = 0;
  GpuNight night;
  GpuRadianceCache radiance;
};
// The struct members at their std430 offsets in common.glsl (spirv-dis).
static_assert(offsetof(SceneData, atmosphere) == 432);
static_assert(offsetof(SceneData, terrain) == 560);
static_assert(offsetof(SceneData, wind) == 1960);
static_assert(offsetof(SceneData, previousWind) == 2008);
static_assert(offsetof(SceneData, weather) == 2056);
static_assert(offsetof(SceneData, clouds) == 2096);
static_assert(offsetof(SceneData, farField) == 2288);
static_assert(offsetof(SceneData, gi) == 2312);
static_assert(offsetof(SceneData, farShadowTexels) == 2320);
static_assert(offsetof(SceneData, farShadowMode) == 2392);
static_assert(offsetof(SceneData, shadowView) == 2400);
static_assert(offsetof(SceneData, sunShadows) == 2416);
static_assert(offsetof(SceneData, voxelPools) == 2848);
static_assert(offsetof(SceneData, terrainShadowTexels) == 2880);
// vec2 in GLSL (8-aligned), float[2] here: these hold only while the
// 8-byte address before them keeps them on 8-byte boundaries.
static_assert(offsetof(SceneData, terrainShadowOrigin) == 2888);
static_assert(offsetof(SceneData, terrainShadowAlong) == 2896);
static_assert(offsetof(SceneData, terrainShadowAcross) == 2904);
static_assert(offsetof(SceneData, debugLight) == 2936);
static_assert(offsetof(SceneData, voxelNear) == 2944);
static_assert(offsetof(SceneData, voxelCoverage) == 2948);
static_assert(offsetof(SceneData, foliageSpecularAa) == 2952);
static_assert(offsetof(SceneData, leafLight) == 2956);
static_assert(offsetof(SceneData, pad6) == 2960);
static_assert(offsetof(SceneData, crownFill) == 2964);
static_assert(offsetof(SceneData, terrainShadowFarTexels) == 2976);
static_assert(offsetof(SceneData, terrainShadowFarOrigin) == 2984);
static_assert(offsetof(SceneData, terrainShadowFarTexel) == 2992);
static_assert(offsetof(SceneData, terrainShadowFarSize) == 2996);
static_assert(offsetof(SceneData, nearField) == 3000);
static_assert(offsetof(SceneData, shadowCasterRadius) == 3004);
static_assert(offsetof(SceneData, voxelFine) == 3008);
static_assert(offsetof(SceneData, voxelLeafAmbient) == 3012);
static_assert(offsetof(SceneData, skyReflection) == 3016);
static_assert(offsetof(SceneData, shadeLight) == 3020);
static_assert(offsetof(SceneData, farMatte) == 3024);
static_assert(offsetof(SceneData, groundCanopy) == 3028);
static_assert(offsetof(SceneData, moving) == 3032);
static_assert(offsetof(SceneData, night) == 3040);
static_assert(offsetof(SceneData, radiance) == 3152);
static_assert(sizeof(SceneData) == 3216);

// Must match MeshInfo in common.glsl.
struct MeshInfo {
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  int32_t vertexOffset = 0;
  uint32_t materialIndex = 0;
  uint32_t drawBucket = 0;
  uint32_t firstCluster = 0;
  uint32_t clusterCount = 0;
  uint32_t firstLevel = 0;
  uint32_t levelCount = 0;
  Vec3 halfExtent;
  // uv = uvOffset + uvScale * the vertex's unorm16 pair (vertex_pack.h).
  float uvOffset[2] = {0.0f, 0.0f};
  float uvScale[2] = {1.0f, 1.0f};
  float uvPerMetre = 0.0f; // on average over its surface, at size 1
  float spare[3] = {};
};
static_assert(sizeof(MeshInfo) == 96);

// Must match ClusterInfo in common.glsl. See meridian::Cluster.
struct ClusterInfo {
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  Vec3 selfCenter;
  float selfRadius = 0.0f;
  Vec3 refinedCenter;
  float refinedRadius = 0.0f;
  float selfError = 0.0f;
  float refinedError = 0.0f;
  // Into the cluster vertex pool (mesh-local vertex indices) and the
  // triangle pool (three 8-bit cluster-local indices per uint).
  uint32_t firstVertex = 0;
  uint32_t firstTriangle = 0;
  uint32_t vertexCount = 0;
  uint32_t triangleCount = 0;
  // The mesh it belongs to: placed instances name only a prototype.
  uint32_t mesh = 0;
  // A voxel cluster's lattice edge (> 0): then firstTriangle and
  // triangleCount are its bricks in the voxel brick pool (GpuVoxelBrick)
  // and vertexCount is 1 when the group it replaces is triangles;
  // firstVertex is its coverage seed (MeshData::voxelSeed ^ its index in
  // the mesh's ClusterLod), stable across cache rebuilds and load order.
  // 0 for triangles, -1 for triangles whose group voxel clusters replace
  // (with voxel LOD off that group is never replaced).
  float voxelEdge = 0.0f;
};
static_assert(sizeof(ClusterInfo) == 80);

// Must match ClusterNodeInfo in common.glsl. See meridian::ClusterBvhNode;
// firstChild indexes the node pool (inner nodes) or the cluster pool
// (leaves).
struct ClusterNodeInfo {
  Vec3 lodCenter;
  float lodRadius = 0.0f;
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  float lodError = 0.0f;
  uint32_t firstChild = 0;
  uint32_t childCount = 0;
  uint32_t leaf = 0;
};
static_assert(sizeof(ClusterNodeInfo) == 48);

// Must match ClusterLevelGpu in common.glsl. See meridian::ClusterLevelInfo;
// rootNode indexes the node pool.
struct ClusterLevelGpu {
  uint32_t rootNode = 0;
  float minError = 0.0f;
  float maxError = 0.0f;
  float minGroupRadius = 0.0f;
};
static_assert(sizeof(ClusterLevelGpu) == 16);

// Must match PrototypeInfo in common.glsl. A placed prototype: its meshes
// (prototypeMeshes[firstMesh..]; a ray hit's geometry index counts from
// firstMesh), their combined bounding sphere and the BLAS holding them.
// tlasMask: its TLAS records' instance mask (kShadowCasterMask, or
// kFarFieldCasterMask in a far-field layer). maxDrawDistance: the largest of
// its layers' (0: none).
struct PrototypeInfo {
  uint32_t firstMesh = 0;
  uint32_t meshCount = 0;
  uint32_t tlasMask = 0;
  // Prototype::tint, RGB unorm8 of tint / 2 (unpackPrototypeTint).
  uint32_t tint = 0;
  Vec3 boundsCenter;
  float boundsRadius = 0.0f;
  VkDeviceAddress blasAddress = 0;
  uint32_t plant = 0; // its GpuMovingPlant + 1; 0: it stands still
  float maxDrawDistance = 0.0f;
};
static_assert(sizeof(PrototypeInfo) == 48);
static_assert(offsetof(PrototypeInfo, boundsCenter) == 16);
static_assert(offsetof(PrototypeInfo, blasAddress) == 32);

// Must match DrawCounters in cull.glsl. Indirect arguments and statistics
// written by the culling passes, reset every frame.
struct DrawCounters {
  // Per phase: vkCmdDispatchIndirect arguments for the cluster cull, one
  // workgroup per work item.
  uint32_t workDispatch[2][3];
  // Per phase and draw list: vkCmdDrawMeshTasksIndirectEXT arguments, one
  // mesh workgroup per cluster.
  uint32_t meshTasks[2][kDrawBuckets][3];
  // Phase 1's retest of the clusters phase 0 found occluded: dispatch
  // arguments (one workgroup per 64 entries) and the entry count.
  uint32_t retestDispatch[3];
  uint32_t instances;
  uint32_t triangles;
  uint32_t overflow;
  uint32_t retestCount;
  // Nodes terrain_select.comp put in the terrain draw list.
  uint32_t terrainNodes;
  // Placement cells visible in phase 1.
  uint32_t cells;
  // Per phase: the instance cull's dispatch arguments, one workgroup per
  // chunk.
  uint32_t chunkDispatch[2][3];
  // What overflow counts, per list: chunks, work items, cluster draw list
  // entries, terrain nodes, traversal nodes.
  uint32_t drops[5];
  // BVH nodes the traversal visited, both phases.
  uint32_t bvhNodes;
  uint32_t pad;
  // Per phase and BVH depth: the traversal's dispatch arguments (one
  // workgroup per 64 nodes) and node count.
  uint32_t traverseDispatch[2][kBvhDepths][3];
  uint32_t traverseCount[2][kBvhDepths];
  // vkCmdDrawMeshTasksIndirectEXT arguments for the far cells, one voxel.mesh
  // workgroup per cell (x counts the far cells drawn).
  uint32_t farTasks[3];
  uint32_t pad2;
  // Per phase: voxel_bricks.comp's dispatch (x = voxel trees, one
  // workgroup each); per phase and list (0: trees past the switch band, 1:
  // in it, drawn with the dither discard) voxel_instance.mesh's task
  // arguments (one workgroup per 64 voxels); the bricks listed per phase,
  // the voxels per phase and list; then the entries dropped from full lists.
  uint32_t voxelDispatch[2][3];
  uint32_t voxelTasks[2][2][3];
  uint32_t voxelBricks[2];
  uint32_t voxelQuads[2][2];
  uint32_t voxelDrops;
  // The listed voxel quads' screen area in 1/16 px, and how many cover
  // under one pixel (voxel_bricks.comp; both phases).
  uint32_t voxelArea;
  uint32_t voxelSubpixel;
  // The brick retest's dispatch (x = records, Effects::voxelBrickHiz) and
  // the bricks phase 0 hid with the record list full (drawn in phase 0).
  uint32_t brickRetestDispatch[3];
  uint32_t brickRetestDrops;
};
static_assert(sizeof(DrawCounters) == (56 + 8 * kBvhDepths + 31) * 4);
// The shaders index DrawCounters as a uint array (cull.glsl,
// terrain_select.comp).
static_assert(offsetof(DrawCounters, meshTasks) == 6 * 4);
static_assert(offsetof(DrawCounters, retestDispatch) == 30 * 4);
static_assert(offsetof(DrawCounters, instances) == 33 * 4);
static_assert(offsetof(DrawCounters, triangles) == 34 * 4);
static_assert(offsetof(DrawCounters, overflow) == 35 * 4);
static_assert(offsetof(DrawCounters, retestCount) == 36 * 4);
static_assert(offsetof(DrawCounters, terrainNodes) == 37 * 4);
static_assert(offsetof(DrawCounters, cells) == 38 * 4);
static_assert(offsetof(DrawCounters, chunkDispatch) == 39 * 4);
static_assert(offsetof(DrawCounters, drops) == 45 * 4);
static_assert(offsetof(DrawCounters, bvhNodes) == 50 * 4);
static_assert(offsetof(DrawCounters, traverseDispatch) == 52 * 4);
static_assert(offsetof(DrawCounters, traverseCount) == (52 + 6 * kBvhDepths) * 4);
static_assert(offsetof(DrawCounters, farTasks) == (52 + 8 * kBvhDepths) * 4);
// voxel_lod.glsl's kCounterVoxel*.
static_assert(offsetof(DrawCounters, voxelDispatch) == 152 * 4);
static_assert(offsetof(DrawCounters, voxelTasks) == 158 * 4);
static_assert(offsetof(DrawCounters, voxelBricks) == 170 * 4);
static_assert(offsetof(DrawCounters, voxelQuads) == 172 * 4);
static_assert(offsetof(DrawCounters, voxelDrops) == 176 * 4);
static_assert(offsetof(DrawCounters, voxelArea) == 177 * 4);
static_assert(offsetof(DrawCounters, brickRetestDispatch) == 179 * 4);
static_assert(offsetof(DrawCounters, brickRetestDrops) == 182 * 4);

// Must match InstanceData in common.glsl.
struct InstanceData {
  Mat4 transform;
  uint32_t meshIndex = 0;
  uint32_t pad[3] = {};
};
static_assert(sizeof(InstanceData) == 80);

// One instance id space (see loadInstance in common.glsl): ids below
// kPlacedBase index InstanceData, the rest are placed instances. Every id is
// also a TLAS instance custom index, which has 24 bits.
constexpr uint32_t kMaxInstanceId = (1u << 24) - 1;
// Must match kPlacedBase in common.glsl.
constexpr uint32_t kPlacedBase = kMaxInstances;
// The forest patches' identity instance id (common.glsl kPatchInstance).
constexpr uint32_t kPatchInstance = kPlacedBase - 1;
static_assert(kPlacedBase - 1 <= kMaxInstanceId);
static_assert([] {
  VkAccelerationStructureInstanceKHR instance{};
  instance.instanceCustomIndex = kMaxInstanceId;
  return instance.instanceCustomIndex == kMaxInstanceId;
}());

static_assert(sizeof(PlacedInstance) == 24); // must match common.glsl

// Must match Cell in common.glsl. Empty cells have minY = maxY = 0.
struct Cell {
  float minY, maxY;
  uint32_t firstInstance, instanceCount;
};
static_assert(sizeof(Cell) == 16);

// Must match PlacementLayer in placement.comp. Points index the uploaded
// dither patterns, prototypes the (cumulative threshold, prototype) pairs.
struct GpuPlacementLayer {
  PlacementRule rule;
  uint32_t id = 0;
  uint32_t firstPoint = 0;
  uint32_t pointCount = 0;
  uint32_t firstPrototype = 0;
  float scaleMin = 0.0f;
  float scaleMax = 0.0f;
  float sinkDepth = 0.0f;
  uint32_t fullRotation = 0;
  PlacementParent parent{};
};
static_assert(sizeof(GpuPlacementLayer) == 272);

// Must match the push constants in placement.comp.
struct PlacementConstants {
  VkDeviceAddress heights = 0; // the samples, two per uint
  VkDeviceAddress layers = 0;
  VkDeviceAddress points = 0; // uvec2 (point, threshold)
  VkDeviceAddress prototypes = 0; // uvec2 (cumulative threshold, prototype)
  VkDeviceAddress bounds = 0; // vec4 per prototype: sphere center, radius
  VkDeviceAddress counts = 0; // per (cell, layer); offsets after the scan
  VkDeviceAddress instances = 0;
  VkDeviceAddress cells = 0;
  VkDeviceAddress geo = 0; // uvec2 per geo texel (8 channel bytes); 0 = none
  PlacementField field;
  int32_t gridFirst[2] = {};
  uint32_t gridColumns = 0;
  uint32_t layerCount = 0;
  uint32_t seed = 0;
  float minHeight = 0.0f;
  float heightScale = 0.0f;
  float spacing = 0.0f;
  uint32_t geoSize[3] = {}; // width, height, ratio
  uint32_t pad = 0;
};
static_assert(sizeof(PlacementConstants) == 144);

// One slot's new cell for placement.comp's PLACEMENT_STREAM variant.
struct StreamUpdate {
  uint32_t ringStart; // the slot's first ring index
  uint32_t record;    // the slot's first streamed record
  int32_t cellX = 0;
  int32_t cellZ = 0;
};
static_assert(sizeof(StreamUpdate) == 16);

// Must match the push constants in placement.comp (PLACEMENT_STREAM).
struct StreamConstants {
  VkDeviceAddress heights = 0;
  VkDeviceAddress layers = 0;
  VkDeviceAddress points = 0;
  VkDeviceAddress prototypes = 0;
  VkDeviceAddress bounds = 0;
  VkDeviceAddress updates = 0;
  VkDeviceAddress thresholds = 0;
  VkDeviceAddress coords = 0;
  VkDeviceAddress instances = 0;
  VkDeviceAddress cells = 0;
  VkDeviceAddress geo = 0; // as PlacementConstants::geo
  PlacementField field;
  uint32_t seed = 0;
  uint32_t staticCount = 0; // the first ring id's index in the placed table
  uint32_t gridCells = 0;   // the first streamed record's index in the cells
  float minHeight = 0.0f;
  float heightScale = 0.0f;
  float spacing = 0.0f;
  uint32_t geoSize[3] = {}; // width, height, ratio
};
static_assert(sizeof(StreamConstants) == 144);

// Must match the push constants in tlas_fill.comp.
struct TlasFillConstants {
  VkDeviceAddress placed = 0;
  VkDeviceAddress prototypes = 0;
  VkDeviceAddress records = 0; // VkAccelerationStructureInstanceKHR
  uint32_t count = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(TlasFillConstants) == 32);
static_assert(sizeof(VkAccelerationStructureInstanceKHR) == 64);

// Plants moving in the wind (renderer_wind.cpp). Must match MovingPart,
// MovingPlant, MovingBuffer and kMovingBase in common.glsl.
struct GpuMovingPart {
  Vec3 pivot;
  uint32_t parent = 0;
  Vec3 toLoad;
  uint32_t axis = 0;
  float compliance = 0.0f;
  float frequency = 0.0f;
  VkDeviceAddress blas = 0;
  uint32_t firstGeometry = 0;
  uint32_t pad[3] = {};
};
static_assert(sizeof(GpuMovingPart) == 64);
static_assert(offsetof(GpuMovingPart, blas) == 40);
struct GpuMovingPlant {
  uint32_t firstPart = 0;
  uint32_t partCount = 0;
  uint32_t stem = 0;
  uint32_t pad = 0;
};
struct GpuMoving {
  VkDeviceAddress parts = 0;
  VkDeviceAddress plants = 0;
  VkDeviceAddress geometries = 0;
  VkDeviceAddress indices = 0;
  VkDeviceAddress records = 0;
  float reach = 0.0f;
  float strength = 1.0f;
};
static_assert(sizeof(GpuMoving) == 48);
constexpr uint32_t kMovingBase = 1u << 23;
// Tiles of the land (renderer_land.cpp): custom indices from kLandBase name one. Must match
// kLandBase in common.glsl.
constexpr uint32_t kLandBase = kMovingBase + (1u << 22);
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
};
static_assert(sizeof(GpuLandLook) == 184);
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
};
static_assert(sizeof(GpuStand) == 184);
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
};
static_assert(sizeof(GpuStandView) == 80);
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
  float piece = 1, relief = 1, rockColour = 0, damp = 1, low = 0, spread = 1, spare[2] = {};
  float steepness[4] = {}, debris[4] = {}, water[4] = {}, stream[4] = {}, altitude[4] = {};
};
static_assert(sizeof(GpuGroundLayer) == 128);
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
  GpuGroundLayer layers[8];
  VkDeviceAddress kinds = 0; // GpuStand, all that stands on it
  uint32_t kindCount = 0, spare = 0;
};
static_assert(offsetof(GpuLandMake, layers) == 232 && sizeof(GpuLandMake) == 232 + 8 * 128 + 16);
struct GpuLandJob {
  VkDeviceAddress scratch = 0, heights = 0, corners = 0, texels = 0;
  float x = 0, y = 0, cell = 0, spare = 0;
};
static_assert(sizeof(GpuLandJob) == 48);
struct GpuLandPush {
  VkDeviceAddress make = 0, jobs = 0;
};
// Part records in the TLAS, at most: plants beyond it stay whole.
constexpr uint32_t kMaxPartRecords = 1u << 17;

// Must match the push constants in moving_pose.comp.
struct MovingPoseConstants {
  VkDeviceAddress moving = 0;
  VkDeviceAddress placed = 0;
  VkDeviceAddress prototypes = 0;
  VkDeviceAddress records = 0;
  VkDeviceAddress counter = 0;
  uint32_t count = 0;
  uint32_t capacity = 0;
  float camera[4] = {};
  GpuWind wind;
};
static_assert(sizeof(MovingPoseConstants) == 112);
static_assert(offsetof(MovingPoseConstants, camera) == 48);

// Must match the push constants in wind_cover.comp.
struct WindCoverConstants {
  VkDeviceAddress placed = 0;
  VkDeviceAddress plants = 0;
  VkDeviceAddress cells = 0;
  uint32_t count = 0;
  uint32_t width = 0, height = 0;
  float cell = 0.0f;
  float origin[2] = {};
};

// Far field (renderer_far_forest.cpp). Must match FarCell in farfield.glsl.
// Per placement cell: the canopy's extent over all levels (bottom > top
// when empty), how many of the cell's instances (the start of its run) are
// in far-field layers, and the tallest of them (m above its origin).
struct FarCell {
  float bottom = 0.0f;
  float top = 0.0f;
  uint32_t treeCount = 0;
  float treeHeight = 0.0f;
};
static_assert(sizeof(FarCell) == 16);

// Must match FarField in farfield.glsl: per level the brick columns and
// voxel pools, then FarCell per cell, the canopy top pyramid (levels
// 1..pyramidLevels, max over 2^k x 2^k cells; level 0 is FarCell::top),
// the albedo palette (vec4, linear) and the grid (FarFieldCpu's).
struct GpuFarField {
  VkDeviceAddress columns[kFarLevels] = {};
  VkDeviceAddress voxels[kFarLevels] = {};
  VkDeviceAddress cells = 0;
  VkDeviceAddress pyramid = 0;
  VkDeviceAddress palette = 0;
  float originX = 0.0f;
  float originZ = 0.0f;
  float heightBase = 0.0f;
  uint32_t cellsX = 0;
  uint32_t cellsZ = 0;
  uint32_t pyramidLevels = 0;
  uint32_t paletteSize = 0;
  uint32_t pad = 0;
  uint32_t pyramidOffsets[16] = {};
  // Per grid cell, its patch clusters: (first cluster, count).
  VkDeviceAddress patches = 0;
};
static_assert(sizeof(GpuFarField) == 176);

// Must match FarTemplateInfo in farfield.glsl; one per (prototype, level).
struct FarTemplateInfo {
  Vec3 centerMin;
  uint32_t firstVoxel = 0;
  Vec3 centerMax;
  uint32_t voxelCount = 0;
};
static_assert(sizeof(FarTemplateInfo) == 32);

// Must match the push constants in farfield_splat.comp.
struct FarSplatConstants {
  VkDeviceAddress placed = 0;
  VkDeviceAddress templates = 0;
  VkDeviceAddress templateVoxels = 0;
  VkDeviceAddress columns = 0;
  VkDeviceAddress accumulators = 0;
  VkDeviceAddress voxels = 0;
  VkDeviceAddress palette = 0;
  VkDeviceAddress cellData = 0;
  VkDeviceAddress headers = 0;
  float originX = 0.0f;
  float originZ = 0.0f;
  float heightBase = 0.0f;
  float fixedScale = 0.0f;
  uint32_t cellsX = 0;
  uint32_t cellsZ = 0;
  uint32_t level = 0;
  uint32_t count = 0;
  uint32_t paletteSize = 0;
  uint32_t firstBrick = 0;
  uint32_t rowBegin = 0;
  uint32_t rowEnd = 0;
};
static_assert(sizeof(FarSplatConstants) == 120);

// Must match the push constants in farfield_shadow.comp: builds texels
// [2 firstWord, 2 (firstWord + wordCount)) of the map, two per word.
struct FarShadowConstants {
  VkDeviceAddress field = 0; // GpuFarField
  VkDeviceAddress texels = 0;
  float origin[3] = {}; // the map's (minU, minV, minD) corner in world space
  float u[3] = {};
  float v[3] = {};
  float d[3] = {};
  float texel = 0.0f;
  float depth = 0.0f;
  uint32_t width = 0;
  uint32_t firstWord = 0;
  uint32_t wordCount = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(FarShadowConstants) == 88);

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

// Must match the push constants in farfield_check.comp (Debug).
struct FarCheckConstants {
  VkDeviceAddress field = 0; // GpuFarField
  VkDeviceAddress rays = 0;
  VkDeviceAddress results = 0;
  uint32_t count = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(FarCheckConstants) == 32);

// The voxel clusters' data (cluster.h), concatenated over the meshes. Must
// match voxel_lod.glsl.
constexpr uint32_t kMaxVoxelInstances = 6650000;
// The most any evidence run needs per frame at 1440p plus 50%, rounded up
// (decisions.md "Leaf voxels draw shrunk quads on their jitter phases"):
// the fly-toward, 37245138 under area-pixel-phase.
constexpr uint32_t kMaxVoxelQuads = 55870000;
// Brick retest records (voxel_bricks.comp: one per 64-brick batch in which
// phase 0 hid bricks, 16 bytes), and the phase value of their dispatch.
// Must match voxel_lod.glsl / voxel_bricks.comp.
constexpr uint32_t kMaxBrickRetests = 1u << 19;
constexpr uint32_t kBrickRetestPhase = 3;
// The visibility id's bit budget (visibility_buffer.h): instance 24 bits, cluster
// 26, triangle 7, a voxel's index in its phase list 26.
static_assert(kMaxInstanceId < (1u << 24));
static_assert(kMaxClusterIndex <= (1u << 26));
static_assert(kMaxVoxelQuads <= (1u << 26));
static_assert(kMaxClusterTriangles <= (1u << 7));
// A voxel cluster's brick (VoxelBrickRef with the first voxel rebased into
// the voxel pool): voxel i is present when bit i of occupied is set, at
// firstVoxel + the present voxels below it.
struct GpuVoxelBrick {
  int32_t origin[3];
  uint32_t firstVoxel;
  uint32_t occupied[2];
};
static_assert(sizeof(GpuVoxelBrick) == 24);
// GpuVoxel is meridian::PackedVoxel (voxelize.h), 16 bytes; the axis depths
// are one word per voxel (ClusterLod::voxelAxis).
struct GpuVoxelPools {
  VkDeviceAddress bricks = 0;
  VkDeviceAddress voxels = 0;
  VkDeviceAddress axis = 0;
};
static_assert(sizeof(GpuVoxelPools) == 24);

// Must match the push constants in scan.comp.
struct ScanConstants {
  VkDeviceAddress values = 0;
  uint32_t count = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(ScanConstants) == 16);

// Must match ContactShadowConstants in contact_shadows.comp.
struct ContactShadowConstants {
  VkDeviceAddress sceneBuffer = 0;
  int32_t size[2] = {};
};
static_assert(sizeof(ContactShadowConstants) == 16);

// Must match GiScreenConstants in gi_screen.comp and gi_screen_filter.comp.
struct GiScreenConstants {
  VkDeviceAddress sceneBuffer = 0;
  int32_t size[2] = {};
  int32_t halfSize[2] = {};
};
static_assert(sizeof(GiScreenConstants) == 24);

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

// Must match depth_pyramid.comp.
struct PyramidConstants {
  int32_t sourceSize[2] = {};
  int32_t destinationSize[2] = {};
  uint32_t level = 0;
  uint32_t pad[3] = {};
};
static_assert(sizeof(PyramidConstants) == 32);

// Must match CullConstants in cull.glsl; shared by cell_cull.comp, cull.comp,
// cluster_traverse.comp and cluster_cull.comp.
struct CullConstants {
  VkDeviceAddress sceneBuffer = 0;
  // This phase's work items.
  VkDeviceAddress workItems = 0;
  VkDeviceAddress counters = 0;
  VkDeviceAddress visibility = 0;
  // 0, 1, or kCullRetest: phase 1 over the clusters phase 0 found occluded
  // (voxel_bricks.comp: kBrickRetestPhase, phase 1 over phase 0's brick
  // retest records).
  uint32_t phase = 0;
  uint32_t occlusion = 0;
  uint32_t pyramidLevels = 0;
  // Whether the pyramid holds last frame's depth (phase 0 tests clusters
  // against it).
  uint32_t previousPyramid = 0;
  float pyramidSize[2] = {};
  VkDeviceAddress retest = 0;
  // This phase's instance chunks.
  VkDeviceAddress chunks = 0;
  // The traversal's three node queues and the BVH depth it processes
  // (voxel_bricks.comp: 1 when bricks are tested against the pyramid, with
  // retest then holding the brick retest records).
  VkDeviceAddress nodeQueues = 0;
  uint32_t depth = 0;
  uint32_t pad = 0;
};
static_assert(sizeof(CullConstants) == 88);
constexpr uint32_t kCullRetest = 2;

// Must match TerrainCounters in terrain_select.comp. Per quadtree level: the
// dispatch arguments over that level's input list (one thread per node) and
// its node count; then the terrain draw's mesh task arguments.
struct TerrainCounters {
  uint32_t dispatch[kTerrainRootLevel + 1][3];
  uint32_t count[kTerrainRootLevel + 1];
  uint32_t drawTasks[3];
  uint32_t pad;
};
static_assert(sizeof(TerrainCounters) == 288);
// terrain_select.comp indexes TerrainCounters as a uint array.
static_assert(offsetof(TerrainCounters, count) == 51 * 4);
static_assert(offsetof(TerrainCounters, drawTasks) == 68 * 4);

// The ground-cover generator (grass.glsl, spec
// 2026-12-03-ground-cover-generator.md). Must match grass.glsl.
constexpr uint32_t kGrassLevels = 5;
constexpr uint32_t kGrassGrid = 64;
constexpr uint32_t kGrassMaxPatches = 32768;
// Must match GrassPatchBuffer: grass.mesh's task arguments, the blades'
// albedo, then the patches (corner x, z, size, blade count).
struct GrassPatchesHeader {
  uint32_t drawTasks[3];
  uint32_t pad;
  float albedo[4];
  float farAlbedo[4];
};
static_assert(sizeof(GrassPatchesHeader) == 48);
constexpr VkDeviceSize kGrassPatchesSize =
    sizeof(GrassPatchesHeader) + VkDeviceSize{kGrassMaxPatches} * 4 * sizeof(float);
// Must match GrassConstants in grass_patches.comp and grass.mesh; the same
// 16 bytes as PushConstants, so the blades draw with the scene layout.
struct GrassConstants {
  VkDeviceAddress sceneBuffer = 0;
  VkDeviceAddress patches = 0;
};

// Must match the push constants in terrain_select.comp.
struct TerrainSelectConstants {
  VkDeviceAddress sceneBuffer = 0;
  VkDeviceAddress counters = 0;
  // Two ping-pong selection lists of kMaxTerrainNodes entries.
  VkDeviceAddress lists = 0;
  VkDeviceAddress drawCounters = 0;
  uint32_t level = 0;
  uint32_t pad[3] = {};
};
static_assert(sizeof(TerrainSelectConstants) == 48);

// TLAS instance masks: shadow rays only test shadow casters. The placed
// trees of far-field layers cast shadows only on receivers nearer than
// kFarShadowDistance (lighting.glsl); the far field stands in beyond.
constexpr uint8_t kShadowCasterMask = 0x01;
constexpr uint8_t kNonCasterMask = 0x02;
constexpr uint8_t kFarFieldCasterMask = 0x04;
// Everything with its plants whole: what bounced light meets (moving_pose.comp).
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
};
static_assert(sizeof(ExposureState) == 12);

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
  float motionSharpness = 0; // tonemap.frag
  float restSharpness = 0;
};
static_assert(offsetof(PostConstants, gradeExposureEv) == 28);
static_assert(offsetof(PostConstants, exposureShade) == 40);
static_assert(offsetof(PostConstants, localFrom) == 92);
static_assert(sizeof(PostConstants) == 120);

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
  float pad[2] = {};
};
static_assert(sizeof(GpuGrade) == 176);

// Must match the push_constant block in grade_lut.comp.
struct GradeConstants {
  VkDeviceAddress grade = 0;
};
static_assert(sizeof(GradeConstants) == 8);

// Must match GiBuffer's header in gi.glsl: per probe level the window's
// first column, spacing and slice base; per ground cache level the window's
// first texel and the texel size; the frame; 1 to retrace every probe and
// relight every ground texel without history; the ground buffer. The probes
// (64 B each) follow.
struct GpuGiLevel {
  int32_t originX = 0, originZ = 0;
  float spacing = 0.0f, sliceBase = 0.0f;
};
struct GpuGiHeader {
  GpuGiLevel levels[5];
  GpuGiLevel ground[4];
  uint32_t frame = 0;
  uint32_t reset = 0;
  VkDeviceAddress groundBuffer = 0;
  // The probes' SH packed as half floats, the layout the shading reads
  // (gi.glsl GiVolumeBuffer).
  VkDeviceAddress volumeBuffer = 0;
  // Non-zero: this frame traces only fresh probes (setGiFreshBudget); 2 also
  // binds the half-ray pipeline (gi_probes_half.comp).
  uint32_t overBudget = 0;
  // The periodic share's phase: the frame index minus the frames over the
  // budget (renderer_global_illumination.cpp).
  uint32_t periodicPhase = 0;
};
static_assert(sizeof(GpuGiHeader) == 176);
// GiVolumeBuffer: per probe, 3 channels of 4 half floats.
constexpr VkDeviceSize kGiVolumeBytes = VkDeviceSize{5} * 48 * 48 * 8 * 3 * 8;
constexpr VkDeviceSize kGiProbeBytes = 64;
// GiGroundBuffer: one 48 B record then one 16 B accumulator per ground
// texel, kGiGroundLevels x 256 x 256 of each.
constexpr VkDeviceSize kGiGroundTexelBytes = 48;
constexpr VkDeviceSize kGiGroundAccumBytes = 16;

// Must match the push_constant block in the shaders.
struct PushConstants {
  VkDeviceAddress sceneBuffer = 0;
  // The cluster draw list mesh.mesh reads: phase * kDrawBuckets + bucket.
  uint32_t drawList = 0;
  // A pass's own value: cloud_shadow.comp's Effects::cloudFlatBase.
  float value = 0.0f;
};
static_assert(sizeof(PushConstants) == 16);
static_assert(sizeof(GrassConstants) == sizeof(PushConstants));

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
    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_MESH_BIT_EXT |
    VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;

struct FrameData {
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
  VkFence renderFence = VK_NULL_HANDLE;
  VkSemaphore imageAvailable = VK_NULL_HANDLE;
  Buffer sceneBuffer;
  // CPU-written when instances change: the instance table's upload source
  // and the hand-placed instances' TLAS records (copied into
  // Renderer::Impl::tlasRecords). Per frame because the CPU may write them
  // while the other frame's commands still read its own.
  Buffer instanceStaging;
  Buffer instanceBuffer;
  // This frame's DrawCounters, copied back for statistics: the main view's,
  // then each sun shadow cascade's (its first strip when it scrolls), then
  // each scrolling cascade's second strip; bit k of cascadesRead marks slot
  // 1 + k as written this frame.
  Buffer drawCountReadback;
  uint32_t cascadesRead = 0;
  // Submitted, its counters not read yet (readCounters).
  bool countersPending = false;
  // GpuWeather::history: kWeatherHistoryCapacity WeatherHistorySamples.
  Buffer weatherHistory;
  Buffer grownClouds; // GpuGrownClouds, then every layer's tiles
  Buffer windField; // two GpuWindField: this frame's, the last one's
  // The streamed slots to update this frame (StreamUpdate), CPU-written;
  // per frame so the CPU never overwrites a list an earlier frame still reads.
  Buffer streamUpdates;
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
