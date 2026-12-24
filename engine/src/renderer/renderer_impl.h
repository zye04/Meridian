// Private state of meridian::Renderer, shared by renderer_setup.cpp,
// renderer_resources.cpp, renderer_terrain.cpp, renderer_placement.cpp and
// renderer_frame.cpp.
#pragma once

#include "gpu_types.h"
#include "vulkan_util.h"

#include <unordered_map>
#include <meridian/terrain/land_tiles.h>
#include <meridian/geometry/moving_parts.h>
#include <meridian/lighting/global_illumination.h>
#include <meridian/placement/placement.h>
#include <meridian/renderer/renderer.h>
#include <meridian/sky/cloud_cover.h>
#include <meridian/sky/weather.h>
#include <meridian/post/upscaler.h>
#include <meridian/post/upscaler_vk.h>
#include <meridian/core/window.h>

#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <VkBootstrap.h>

#include <array>
#include <filesystem>
#include <functional>
#include <future>
#include <map>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace meridian {

struct LandStream; // renderer_land.cpp

struct Renderer::Impl {
  GLFWwindow *window = nullptr;
  const Window *windowSize = nullptr;
  vkb::Instance instance;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  vkb::Device device;
  // Supplies the optional backends (DLSS); null when none was linked in.
  UpscalerProvider *upscalerProvider = nullptr;
  // Device functions from extensions (ray tracing), which the loader doesn't
  // export directly.
  vkb::DispatchTable dispatch;
  VmaAllocator allocator = nullptr;
  VkDeviceSize scratchAlignment = 0;
  VkDeviceSize maxBufferSize = 0;

  VkQueue graphicsQueue = VK_NULL_HANDLE;
  uint32_t graphicsQueueFamily = 0;

  vkb::Swapchain swapchain;
  std::vector<VkImage> swapchainImages;
  std::vector<VkImageView> swapchainImageViews;
  // One per swapchain image: the presentation engine may still be reading a
  // semaphore after our fence signals, so it can't be shared across images.
  std::vector<VkSemaphore> renderFinished;
  bool swapchainOutOfDate = false;

  // The scene renders at renderExtent (the display, swapchain.extent, scaled
  // by aaSettings.renderScale); the upscaler and everything after it run at
  // the display size. All of these images, and the upscaler, are recreated
  // with the swapchain.
  AaSettings aaSettings;
  // Stores the settings, falling back to TAA when the provider lacks them.
  void setAaSettings(const AaSettings &settings);
  VkExtent2D renderExtent{};
  // Render-sized.
  Image depth;
  Image hdr;
  Image motion;
  Image transparencyMask;
  // Scene attachment 6: the sun radiance already in hdr (contact shadows).
  Image sunLight;
  // Only created when the upscaler wants guides (Ray Reconstruction).
  Image diffuseAlbedo;
  Image specularAlbedo;
  Image normalRoughness;
  Image specularHitDistance;
  // Display-sized: the upscaler's output, read by the exposure histogram,
  // the tonemap and .pfm captures. Always in VK_IMAGE_LAYOUT_GENERAL.
  Image output;
  std::unique_ptr<Upscaler> upscaler;
  // Min-reduced depth for occlusion culling: the render size rounded down to
  // powers of two, one view per level. Always in VK_IMAGE_LAYOUT_GENERAL.
  Image depthPyramid;
  std::vector<VkImageView> depthPyramidLevels;
  // Glare mip chain (bloom.comp) at half the display size, display-sized
  // like `output`. Each set reads binding 0 and writes binding 1:
  // bloomDownSets[i] writes level i (from `output` for i = 0),
  // bloomUpSets[i] adds level i + 1 into level i, bloomCompositeSet blends
  // level 0 into `output`.
  Image bloomImage;
  VkExtent2D bloomExtent{};
  std::vector<VkImageView> bloomLevels;
  VkDescriptorPool bloomPool = VK_NULL_HANDLE;
  std::vector<VkDescriptorSet> bloomDownSets;
  std::vector<VkDescriptorSet> bloomUpSets;
  VkDescriptorSet bloomCompositeSet = VK_NULL_HANDLE;
  VkExtent2D depthPyramidExtent{};
  bool historyValid = false;
  Mat4 previousViewProjection;
  Mat4 previousView;
  Vec3 previousCameraPosition;
  // From setWeather; the history is copied to the frame's buffer in draw.
  GpuWind wind;
  GpuWind previousWind;
  // What shapes it (setTerrain, setPlacement, setWindSources), its GPU copy
  // and last frame's.
  WindField windField;
  Air air;
  GpuWindField gpuWindField, previousWindField;
  Buffer windLand, windCover;
  void uploadWindLand(const Heightfield &field);
  void buildWindCover(std::span<const Prototype> prototypes);
  // The frame's wind under this sun, into the frame's buffer.
  void updateWind(FrameData &frame, Vec3 sunDirection);
  GpuWeather weather;
  std::array<GpuWeatherHistorySample, kWeatherHistoryCapacity> weatherHistory{};
  // Wind offset and time from setWeather, the map window from draw.
  GpuClouds clouds;
  // The depth pyramid holds last frame's depth at the current size, so the
  // early cluster cull can test against it.
  bool pyramidValid = false;

  std::array<FrameData, kFramesInFlight> frames;
  uint64_t frameNumber = 0;
  // frameNumber at the last cut: the jitter phase and the noise frame index
  // count from it, so a cut's frames repeat a fresh start's.
  uint64_t cutFrame = 0;

  // Per frame in flight: a start timestamp, then one after each named pass.
  VkQueryPool timestampPool = VK_NULL_HANDLE;
  float timestampPeriodNs = 0.0f;
  float gpuFrameMs = 0.0f;
  std::array<PassTime, kMaxPassTimes> passTimes;
  // The pass count varies with the overlay, so each slot keeps the count of
  // the frame last recorded in it; passTimeCount is that of the frame whose
  // times passTimes holds.
  // Names go with the count: a toggle frame must not pair another frame's
  // names with its times.
  std::array<uint32_t, kFramesInFlight> slotPassCount{};
  std::array<std::array<const char *, kMaxPassTimes>, kFramesInFlight> slotPassNames{};
  uint32_t passTimeCount = 0;
  // beginOverlay() was called since the last draw().
  bool overlayPending = false;
  float cpuWaitMs = 0.0f;
  uint32_t drawnInstances = 0;
  uint32_t drawnClusters = 0;
  uint32_t drawnTriangles = 0;
  // Over the run, main view and cascades (draw reads them back).
  uint32_t droppedEntries = 0;
  std::array<uint32_t, 5> droppedByList{};
  CullNeed mainNeed;
  CullNeed cascadeNeed;
  std::array<CullNeed, kShadowCascades> cascadeNeeds{};
  uint32_t drawnTerrainNodes = 0;
  uint32_t drawnCells = 0;
  uint32_t drawnFarCells = 0;
  uint32_t visitedBvhNodes = 0;
  float lodErrorPixels = 1.0f;
  bool occlusionCulling = true;
  ShadowMode shadowMode = ShadowMode::Raster;
  bool rayTracing = false;
  bool loadPrinted = false;
  // The real-time path tracer (renderer_path_tracing.cpp).
  bool pathTracing = false;
  bool pathTracingRefused = false; // asked for without setRayTracing
  uint32_t pathBounces = 4;
  uint32_t pathSamples = 1;
  float pathCap = 16.0f, pathMotionSharpness = 0.5f, pathSharpness = 0.0f;
  bool pathMemory = true;
  // The radiance cache's keys, sums and means; made when first wanted.
  std::array<Buffer, 3> radianceCache;
  VkPipeline radianceUpdatePipeline = VK_NULL_HANDLE;
  VkPipeline radianceResolvePipeline = VK_NULL_HANDLE;
  // Paths cut in two where light is remembered and clouds are drawn: the camera's
  // rays, then the bounced ones beside the cloud march (drawClouds).
  VkPipeline pathFirstPipeline = VK_NULL_HANDLE;
  VkPipeline pathBouncePipeline = VK_NULL_HANDLE;
  Buffer pathRays; // PathRay, one a pixel
  bool pathsCut() const {
    return pathTracing && pathMemory && pathSamples == 1 && pathBounces > 1 && cloudsEnabled &&
           clouds.grownLayers > 0;
  }
  bool radianceStale = true; // of another place or time: emptied before use
  uint64_t radianceSettled = 0; // the frame from which it is kept again
  AaSettings rasterAa; // to return to: path tracing turns Ray Reconstruction on
  VkPipeline pathPipeline = VK_NULL_HANDLE; // made when first switched on
  VkPipeline pathManyPipeline = VK_NULL_HANDLE, pathFirstManyPipeline = VK_NULL_HANDLE; // made when first asked for
  VkPipeline createPathPipeline(const char *shader);
  // The first surfaces as a program of rays, half the time of the pixel shader's (path_trace.rgen).
  bool rayPrograms = false, sortsRays = false; // what the GPU can do
  VkShaderStageFlags rayStage() const { return rayPrograms ? VK_SHADER_STAGE_RAYGEN_BIT_KHR : 0; }
  struct RayProgram {
    VkPipeline pipeline = VK_NULL_HANDLE, depth = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::array<VkImageView, 5> views{}; // what the set holds
    Buffer table;
  } rayProgram;
  void createRayProgram();
  void destroyRayProgram();
  void traceFirstSurfaces(VkCommandBuffer cmd, const VkRenderingInfo &sceneRendering, const PushConstants &push);
  GpuRadianceCache radianceCacheNow();
  void destroyRadianceCache();
  void resolveRadianceCache(VkCommandBuffer cmd, const PushConstants &scenePush);
  void updateRadianceCache(VkCommandBuffer cmd, const PushConstants &scenePush);
  uint32_t radianceRow = 0; // where the next frame's paths begin
  void drawPathTraced(VkCommandBuffer cmd, const VkRenderingInfo &sceneRendering,
                      const PushConstants &scenePush);
  // Reference path tracer (renderer_reference.cpp): accumulation per pixel
  // (rgb sum + count, luminance sum of squares), display-sized.
  bool referencing = false;
  ReferenceMode referenceMode = ReferenceMode::Radiance;
  uint32_t referenceCount = 0;
  Buffer referenceSum;
  Buffer referenceSquares;
  VkDescriptorSetLayout referenceSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool referencePool = VK_NULL_HANDLE;
  VkDescriptorSet referenceSet = VK_NULL_HANDLE;
  VkPipelineLayout referenceLayout = VK_NULL_HANDLE;
  VkPipeline referencePipeline = VK_NULL_HANDLE;
  // Each cascade's rendered window, the sun it was rendered for and what
  // plan chose for this frame. shadowStale: instances or placement changed.
  // --cascade-ladder: which cascades of the kShadowCascades slots are used.
  CascadeLayout cascadeLayout = kQuadCascades;
  std::array<Image, kShadowCascades> shadowMaps;
  std::array<uint32_t, kShadowCascades> shadowTextures = {};
  std::array<CascadeWindow, kShadowCascades> shadowWindows;
  std::array<bool, kShadowCascades> shadowRendered = {};
  std::array<bool, kShadowCascades> shadowPlanned = {};
  // Shadow scroll: a planned cascade with strips keeps its texels moved by
  // shadowShift and renders only its strips (at most two: a column and a
  // row); with none it renders whole. Each render has its own scene copy.
  bool shadowScroll = false;
  Image shadowScratch;
  std::array<uint32_t, kShadowCascades> shadowStrips = {};
  std::array<std::array<VkRect2D, 2>, kShadowCascades> shadowStripAreas = {};
  std::array<VkOffset2D, kShadowCascades> shadowShift = {};
  std::array<std::array<Buffer, 2 * kShadowCascades>, kFramesInFlight> shadowScenes;
  LightBasis shadowBasis;
  Vec3 shadowSun;
  bool shadowStale = true;
  bool shadowRefresh = false;
  Buffer shadowCounters;
  Buffer shadowDrawLists;
  VkPipeline shadowPipeline = VK_NULL_HANDLE;
  VkPipeline shadowMaskedPipeline = VK_NULL_HANDLE;
  uint32_t shadowRenderCount = 0;
  uint32_t shadowStripCount = 0;
  float shadowMaxMs = 0.0f;
  // The highest world y that casts into a cascade (setTerrain).
  double shadowCasterTop = 2500.0;
  bool voxelFarShadows = true;
  GiMode giMode = GiMode::Off;
  // The GI probe table (gi.glsl), created on the first frame with GI on.
  Buffer giBuffer;
  // The ground cache records and the albedo accumulator (GiGroundBuffer).
  Buffer giGroundBuffer;
  // The probes' SH packed for the shading's reads (GpuGiHeader::volumeBuffer).
  Buffer giVolumeBuffer;
  VkPipeline giProbesPipeline = VK_NULL_HANDLE;
  // Fresh probes with half the rays, past twice the fresh budget.
  VkPipeline giProbesHalfPipeline = VK_NULL_HANDLE;
  VkPipeline giGroundPipeline = VK_NULL_HANDLE;
  VkPipeline giAlbedoScatterPipeline = VK_NULL_HANDLE;
  VkPipeline giAlbedoResolvePipeline = VK_NULL_HANDLE;
  // Set 2 of giAlbedoLayout: scene depth and diffuse albedo, sampled.
  VkDescriptorSetLayout giAlbedoSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool giAlbedoPool = VK_NULL_HANDLE;
  VkDescriptorSet giAlbedoSet = VK_NULL_HANDLE;
  VkPipelineLayout giAlbedoLayout = VK_NULL_HANDLE;
  bool giReset = true;
  bool moonIsMain = false; // MainLight::moon, last frame
  // setGiFreshBudget; 0: off. giOrigins: last frame's level origins.
  uint32_t giFreshBudget = 0;
  // Frames over the fresh budget so far: the periodic phase is the frame
  // index minus these, so a skipped share is deferred, not dropped.
  uint32_t giSkippedFrames = 0;
  uint32_t giHalfRayFrames = 0;
  // Consecutive frames over the fresh budget (giOverBudget).
  uint32_t giOverBudgetRun = 0;
  std::array<std::array<int32_t, 2>, kGiLevels> giOrigins{};
  // GiMode::Hybrid's near field (gi_screen.comp, gi_screen_filter.comp), at
  // half the render size: raw and filtered, each a pair (bent normal + view
  // depth; bounce + open share). The next frame's shading reads the filtered
  // pair from the texture table at giScreenTexture and giScreenTexture + 1.
  std::array<Image, 2> giScreenRaw;
  std::array<Image, 2> giScreenNear;
  uint32_t giScreenTexture = 0;
  VkDescriptorSetLayout giScreenSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool giScreenPool = VK_NULL_HANDLE;
  VkDescriptorSet giScreenSet = VK_NULL_HANDLE;
  VkPipelineLayout giScreenLayout = VK_NULL_HANDLE;
  VkPipeline giScreenTracePipeline = VK_NULL_HANDLE;
  VkPipeline giScreenFilterPipeline = VK_NULL_HANDLE;

  VkCommandPool uploadPool = VK_NULL_HANDLE;
  VkCommandBuffer uploadCommandBuffer = VK_NULL_HANDLE;
  VkFence uploadFence = VK_NULL_HANDLE;

  // Shared by everything that reads the scene buffer: meshes, the sky and
  // the atmosphere compute passes.
  VkPipelineLayout sceneLayout = VK_NULL_HANDLE;
  VkPipeline meshPipeline = VK_NULL_HANDLE;
  VkPipeline maskedMeshPipeline = VK_NULL_HANDLE;
  VkPipeline maskedDepthPipeline = VK_NULL_HANDLE;
  // The visibility buffer's cluster pipelines (id + depth): opaque, masked.
  VkPipeline visibilityPipeline = VK_NULL_HANDLE;
  VkPipeline visibilityMaskedPipeline = VK_NULL_HANDLE;
  VkPipeline blendedMeshPipeline = VK_NULL_HANDLE;
  VkPipelineLayout cullLayout = VK_NULL_HANDLE;
  VkPipeline cellCullPipeline = VK_NULL_HANDLE;
  VkPipeline cullPipeline = VK_NULL_HANDLE;
  VkPipeline clusterTraversePipeline = VK_NULL_HANDLE;
  VkPipeline clusterCullPipeline = VK_NULL_HANDLE;
  VkDescriptorSetLayout cullSetLayout = VK_NULL_HANDLE;
  // The depth pyramid, sampled through minSampler.
  VkDescriptorSet cullSet = VK_NULL_HANDLE;
  // Contact shadows: set 0 = depth, sun light, HDR (storage); rewritten
  // with the swapchain's images.
  VkDescriptorSetLayout contactSetLayout = VK_NULL_HANDLE;
  VkDescriptorSet contactSet = VK_NULL_HANDLE;
  VkPipelineLayout contactLayout = VK_NULL_HANDLE;
  VkPipeline contactPipeline = VK_NULL_HANDLE;
  // Blended instances sorted back to front each frame (reused storage).
  std::vector<std::pair<float, uint32_t>> blendedDraws;

  // GPU scene: shared geometry pools, mesh and instance tables, and the
  // cluster draw lists the cull passes write.
  Buffer vertexPool;
  Buffer indexPool;
  uint32_t vertexCount = 0;
  uint32_t indexCount = 0;
  Buffer meshTable;
  Buffer instanceTable;
  std::vector<InstanceData> instances;
  // The instance table and the TLAS are built on the first frame and again
  // after instances change.
  bool instancesDirty = true;
  // Top-level acceleration structure over all instances, shared by both
  // frames in flight, and its instance records: the placed instances'
  // (tlas_fill.comp, at setPlacement), then the hand-placed ones' (copied
  // from FrameData::instanceBuffer at each build). Sized for placedCount +
  // kMaxInstances records. Only with rayTracing.
  AccelerationStructure tlas;
  Buffer tlasScratch;
  Buffer tlasRecords;
  // Cluster hierarchies of every mesh, bump-allocated like the pools above.
  Buffer clusterPool;
  Buffer clusterVertexPool;
  Buffer clusterTrianglePool;
  uint32_t clusterCount = 0;
  uint32_t clusterVertexCount = 0;
  uint32_t clusterTriangleCount = 0;
  // Their group BVHs and DAG levels; traversalDepths: dispatches per phase
  // that reach the deepest leaf.
  Buffer clusterNodePool;
  Buffer clusterLevelPool;
  uint32_t clusterNodeCount = 0;
  uint32_t clusterLevelCount = 0;
  uint32_t traversalDepths = 0;
  // The voxel clusters' bricks (GpuVoxelBrick), voxels (PackedVoxel) and
  // axis depth words, bump-allocated too; voxelPoolInfo holds their
  // addresses (GpuVoxelPools, SceneData.voxelPools), rewritten when one
  // grows. voxelInstanceList: the voxel lists (createRasterLists).
  Buffer voxelBrickPool;
  Buffer voxelPool;
  Buffer voxelAxisPool;
  Buffer voxelPoolInfo;
  Buffer voxelInstanceList;
  bool hasVoxels = false; // some mesh was uploaded with them
  uint32_t voxelBrickCount = 0;
  uint32_t voxelCount = 0;
  // Culling output, both phases: instance chunks for the instance cull, BVH
  // nodes for the traversal, work items for the cluster cull, cluster draw
  // lists, and the DrawCounters (indirect arguments and statistics).
  Buffer chunks;
  // The BVH traversal's three node queues (see cull.glsl).
  Buffer nodeQueues;
  Buffer workItems;
  Buffer drawLists;
  // Clusters the early cull found occluded, retested by the late cull.
  Buffer retestClusters;
  // Voxel brick batches phase 0 hid in part, retested in phase 1
  // (voxel_bricks.comp, Effects::voxelBrickHiz).
  Buffer retestBricks;
  Buffer drawCounters;
  // Visible at the end of last frame's culling (1) or not: per instance id
  // (kPlacedBase + placedCount + the ring's of them), then per placement
  // cell and streamed record.
  Buffer visibility;

  // Terrain (renderer_terrain.cpp): the heightfield, its normal map (both
  // in the bindless table) and min/max pyramid (empty until setTerrain),
  // the CDLOD selection's counters (TerrainCounters) and node lists: two
  // ping-pong selection lists, then the draw list.
  Image terrainHeightImage;
  Image terrainNormalImage;
  Buffer terrainPyramid;
  // Trilinear, anisotropic, mirrored repeat like the heightfield itself.
  VkSampler terrainSampler = VK_NULL_HANDLE;
  Buffer terrainCounters;
  Buffer terrainLists;
  VkPipelineLayout terrainSelectLayout = VK_NULL_HANDLE;
  VkPipeline terrainSelectPipeline = VK_NULL_HANDLE;
  VkPipeline terrainPipeline = VK_NULL_HANDLE;
  // The ground-cover generator (setGrass): grass_patches.comp fills
  // grassPatches, grass.mesh draws them.
  bool grass = false;
  Vec3 grassAlbedo;
  Vec3 grassFarAlbedo;
  Buffer grassPatches;
  VkPipelineLayout grassPatchesLayout = VK_NULL_HANDLE;
  VkPipeline grassPatchesPipeline = VK_NULL_HANDLE;
  VkPipeline grassPipeline = VK_NULL_HANDLE;

  // A copy of setTerrain's heightfield: placement reads its samples.
  Heightfield heightfield;
  std::unique_ptr<HeightLevels> heightLevels; // of it
  // setGeoChannels: the channels on the CPU (the Debug checks' reference)
  // and on the GPU (a uvec2 per texel).
  std::optional<GeoChannels> geo;
  Buffer geoBuffer;
  // The forest floor (TerrainMaterial::forestLayerId): setPlacement bakes
  // that layer's density per geo texel into forestFloorImage
  // (terrain.forestTexture).
  uint32_t forestLayerId = 0;
  bool forestFloorClosedOnly = false;
  Image forestFloorImage;
  // The sward (TerrainMaterial::swardLayerId): the same bake, 8-bit, into
  // swardImage (terrain.swardTexture).
  uint32_t swardLayerId = 0;
  Image swardImage;
  // Placement (renderer_placement.cpp): the placed table (24-bit ids from
  // kPlacedBase) and one Cell per grid cell; empty until setPlacement.
  Buffer placedInstances;
  Buffer cells;
  PlacementGrid placementGrid{};
  // The static placed instances (ids kPlacedBase + [0, placedCount), the
  // ones in the TLAS); the streamed ring's ids follow.
  uint32_t placedCount = 0;
  // Streamed placement (renderer_placement.cpp), while a layer is streamed:
  // the placement inputs setPlacement uploaded (kept for the per-frame
  // updates), the ring's thresholds, the records' coordinates and the cells
  // the slots hold.
  struct Stream {
    Buffer heights, layers, points, picks, bounds;
    Buffer layerTable, thresholds, coords;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint32_t layerCount = 0;
    uint32_t window = 0;
    // Ring instances per slot (the layers' pattern sizes, summed) and in all.
    uint32_t runStride = 0;
    uint32_t ringCount = 0;
    // Streamed records after the grid's cells in `cells`, and the grid's.
    uint32_t recordCount = 0;
    uint32_t gridCells = 0;
    uint32_t seed = 0;
    // The cell each slot holds; INT32_MIN: none yet.
    std::vector<std::array<int32_t, 2>> held;
    // Debug check inputs: the streamed layers, their patterns, the
    // prototype spheres.
    std::vector<PlacementLayer> layerList;
    std::vector<DitherPattern> patterns;
    std::vector<std::array<float, 4>> spheres;
    bool active() const { return layerCount > 0; }
  } stream;
  // PrototypeInfo per prototype, the mesh lists they index, and their BLAS
  // (one per prototype, a geometry per mesh, compacted).
  Buffer prototypeTable;
  Buffer prototypeMeshTable;
  std::vector<AccelerationStructure> prototypeBlas;
  float cellDrawDistance = 0.0f;
  float cellMargin = 0.0f;
  // Far field (renderer_far_forest.cpp): per level the brick columns and
  // voxel pools, FarCell per cell, the canopy top pyramid, the albedo
  // palette and the GpuFarField pointing at them; empty unless placement
  // has far-field layers.
  std::array<Buffer, kFarLevels> farColumns;
  std::array<Buffer, kFarLevels> farVoxels;
  Buffer farCells;
  Buffer farPyramid;
  Buffer farPalette;
  Buffer farFieldInfo;
  // The far cells the cell cull appends each frame (one uint per cell).
  Buffer farCellList;
  // Forest patches (Renderer::setForestPatches): built at setPlacement when
  // on; per grid cell its (first cluster, count) of the patch mesh.
  bool forestPatches = false;
  Buffer patchCells;
  // The far field's clumping index at kFarClumpingZeniths (farClumpingIndex),
  // from the loaded prototypes' bakes; 1 without a far field.
  std::array<float, 3> farClumping = {1.0f, 1.0f, 1.0f};
  // The far shadow map (renderer_far_shadow.cpp): two maps of 16-bit depths,
  // the built one (index farShadowBuilt) and the one under rebuild, each
  // with the grid it was built for; farShadowState is farShadowStep's.
  FarShadowBox farShadowBox;
  uint32_t farShadowCapacity = 0;
  std::array<Buffer, 2> farShadowMaps;
  std::array<FarShadowGrid, 2> farShadowGrids;
  uint32_t farShadowBuilt = 0;
  FarShadowState farShadowState;
  FarShadowStep farShadowPending;
  bool farShadowReady = false;
  VkPipelineLayout farShadowLayout = VK_NULL_HANDLE;
  VkPipeline farShadowPipeline = VK_NULL_HANDLE;
  // The terrain shadow-height map (renderer_terrain_shadow.cpp), near and
  // far window, and the sun and windows it was last built for.
  Buffer terrainShadowMap[2];
  VkPipelineLayout terrainShadowLayout = VK_NULL_HANDLE;
  VkPipeline terrainShadowPipeline = VK_NULL_HANDLE;
  TerrainShadowConstants terrainShadowBuild[2];
  Vec3 terrainShadowSun{};
  bool terrainShadowValid = false;
  bool terrainShadowPending[2] = {};
  VkPipeline voxelPipeline = VK_NULL_HANDLE;
  VkPipeline voxelInstancePipeline = VK_NULL_HANDLE;
  VkPipeline voxelBricksPipeline = VK_NULL_HANDLE;
  VkPipeline farShadowCasterPipeline = VK_NULL_HANDLE;
  // Voxel clusters' quads into a cascade (voxel_instance.mesh, depth only).
  VkPipeline voxelShadowCasterPipeline = VK_NULL_HANDLE;
  VoxelLod voxelLod = VoxelLod::On;
  float voxelNear = 0.0f;
  VoxelCoverage voxelCoverage = VoxelCoverage::AreaPixelPhase;
  uint32_t foliageSpecularAa = 1;
  uint32_t crownFill = 1;
  uint32_t skyReflection = 0;
  float foliageRoughnessFloor = 0.0f;
  float voxelSelfShadow = 0.0f;
  float cascadeBlend = 0.15f;
  float voxelFine = 0.0f;
  uint32_t voxelLeafAmbient = 0;
  bool shadeLight = false;
  uint32_t leafLight = 1;
  uint32_t drawnVoxelTrees = 0;
  uint32_t drawnVoxelBricks = 0;
  uint32_t drawnVoxelQuads = 0;
  double drawnVoxelArea = 0.0;
  uint32_t drawnSubpixelVoxels = 0;
  uint32_t retestedBrickBatches = 0;
  uint32_t droppedBrickRetests = 0;

  VkSampler nearestSampler = VK_NULL_HANDLE;
  VkSampler linearSampler = VK_NULL_HANDLE;
  // Linear filtering that returns the minimum of the footprint.
  VkSampler minSampler = VK_NULL_HANDLE;
  VkSampler shadowSampler = VK_NULL_HANDLE; // linear depth compare, for the cascades
  VkDescriptorSetLayout pyramidSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool pyramidPool = VK_NULL_HANDLE;
  // pyramidSets[i] reads level i - 1 (the depth image for i = 0), writes i.
  std::array<VkDescriptorSet, kMaxPyramidLevels> pyramidSets{};
  VkPipelineLayout pyramidLayout = VK_NULL_HANDLE;
  VkPipeline pyramidPipeline = VK_NULL_HANDLE;
  VkDescriptorSetLayout postSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkDescriptorSet postSet = VK_NULL_HANDLE;
  VkPipelineLayout postLayout = VK_NULL_HANDLE;
  VkPipeline histogramPipeline = VK_NULL_HANDLE;
  VkPipeline exposurePipeline = VK_NULL_HANDLE;
  VkPipeline skyPipeline = VK_NULL_HANDLE;

  // Atmosphere LUTs (Hillaire 2020), always in GENERAL layout: written by
  // compute passes, sampled by the sky, terrain and later passes.
  Image transmittanceLut;
  Image multiScatteringLut;
  Image skyViewLut;
  Image aerialPerspectiveLut;
  VkDescriptorSetLayout atmosphereSetLayout = VK_NULL_HANDLE;
  VkDescriptorSet atmosphereSet = VK_NULL_HANDLE;
  VkPipeline transmittanceLutPipeline = VK_NULL_HANDLE;
  VkPipeline multiScatteringLutPipeline = VK_NULL_HANDLE;
  VkPipeline skyViewLutPipeline = VK_NULL_HANDLE;
  VkPipeline aerialPerspectiveLutPipeline = VK_NULL_HANDLE;
  VkPipeline skyIrradiancePipeline = VK_NULL_HANDLE;
  Buffer skyIrradianceBuffer;
  // The transmittance and multiple-scattering LUTs depend only on the
  // atmosphere; they're rebuilt when it changes.
  std::optional<Atmosphere> builtAtmosphere;

  // Materials and textures, bound once per frame as set 1 ("bindless").
  Buffer materialBuffer;
  uint32_t materialCount = 0;
  std::vector<Image> textures;
  std::vector<uint32_t> textureWidths;
  // Renderer::uploadTexture(contentKey, load).
  std::unordered_map<uint64_t, TextureId> texturesByContent;
  // CPU copy of what draw ordering and acceleration structures need.
  std::vector<MaterialData> materials;
  GpuTerrain terrain;
  Image dfgLut;
  VkSampler textureSampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout materialSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool materialPool = VK_NULL_HANDLE;
  VkDescriptorSet materialSet = VK_NULL_HANDLE;

  // Auto-exposure: a luminance histogram and the adapted exposure, both
  // GPU-only. Each frame shades with the exposure the previous frame computed.
  Buffer histogramBuffer;
  Buffer exposureBuffer;
  VkPipeline tonemapPipeline = VK_NULL_HANDLE;
  VkPipeline localLightPipeline = VK_NULL_HANDLE;
  VkPipeline localLightBlurPipeline = VK_NULL_HANDLE;
  std::array<Image, 2> localLight; // as gathered, spread (local_light.comp)

  // Grade + AgX as a kGradeLutSize^3 LUT in GENERAL layout, sampled by the
  // tonemap (post binding 1), rebaked (binding 2) when the grade changes.
  // gradeLayout is the post set plus GradeConstants.
  Grade grade;
  bool gradeDirty = true;
  Bloom bloom;
  Exposure exposure;
  CloudSettings cloudSettings;
  Effects effects;
  VkDescriptorSetLayout bloomSetLayout = VK_NULL_HANDLE;
  VkPipelineLayout bloomLayout = VK_NULL_HANDLE;
  VkPipeline bloomDownPipeline = VK_NULL_HANDLE;
  VkPipeline bloomUpPipeline = VK_NULL_HANDLE;
  VkPipeline bloomCompositePipeline = VK_NULL_HANDLE;
  Image gradeLut;
  Buffer gradeBuffer;
  VkPipelineLayout gradeLayout = VK_NULL_HANDLE;
  VkPipeline gradeLutPipeline = VK_NULL_HANDLE;

  // Clouds (renderer_clouds.cpp), in the bindless table: noise volumes
  // generated at load, and the weather map rewritten every frame. All four
  // stay in GENERAL layout, matching both the storage set the generators
  // write through and the bindless descriptors.
  Image cloudBaseNoise;
  Image cloudDetailNoise;
  Image cloudEddyNoise;
  Image cloudCurlNoise;
  Image weatherMap;
  // The cloud shadow map (RGBA16F, GENERAL): the march's output and its
  // blurred copy, which the bindless table holds.
  Image cloudShadowRaw;
  Image cloudShadowMap;
  // The sky capture (RGBA16F, GENERAL): clouds around the camera,
  // octahedral, written through the march sets (binding 9).
  Image skyCapture;
  // Level 0 of each noise volume, for storage writes.
  std::array<VkImageView, 2> cloudNoiseLevel0{};
  VkDescriptorSetLayout cloudSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool cloudPool = VK_NULL_HANDLE;
  VkDescriptorSet cloudSet = VK_NULL_HANDLE;
  VkPipelineLayout cloudLayout = VK_NULL_HANDLE;
  VkPipeline weatherMapPipeline = VK_NULL_HANDLE;
  VkPipeline cloudShadowPipeline = VK_NULL_HANDLE;
  VkPipeline cloudShadePipeline = VK_NULL_HANDLE;
  // What the shade maps were last filled for; another sun or other layers leave
  // nothing to keep.
  Vec3 cloudShadeSun{};
  std::array<uint32_t, kMaxCloudLayers> cloudShadeFamilies{};
  uint32_t cloudShadeLayers = 0;
  uint32_t cloudShadeTurn = 0;
  bool cloudShadeStale = true;
  std::array<float, kMaxCloudLayers> cloudShadeBottoms{};
  double cloudShadeSeconds = 0.0;
  int64_t cloudShadeCorner[2] = {}; // of the lowest layer's near window (texels)
  // The main light moved by more than a degree since the last frame, or changed.
  bool sunJumped = false;
  Vec3 mainLightBefore{};
  VkPipeline cloudShadowBlurPipeline = VK_NULL_HANDLE;
  // Cloud march output, [0] quarter and [1] half resolution (inside the
  // layer): luminance + transmittance and mean cloud depth, sized like the
  // swapchain and recreated with it, always in GENERAL layout; and the
  // temporal history of both, ping-ponged ([resolution][frame parity]).
  // One set per resolution and parity (scene depth, the march targets, the
  // history to read and the one to write, HDR and motion); the march,
  // resolve and composite share the layout.
  // By resolution (cloudTargetExtent); the last is the far clouds'.
  std::array<Image, 3> cloudColor;
  std::array<Image, 3> cloudDepth;
  std::array<Image, 3> cloudBlocks; // what is known of each block (clouds_temporal.glsl)
  Buffer cloudMarchList; // CloudMarchList
  Buffer cloudFarList;
  double cloudFarShares = 0.0; // CloudConstants::shares, of the far clouds'
  uint64_t cloudFarSince = 0; // the frame their picture began at, and the last it had
  uint64_t cloudFarFrame = 0;
  int farCloudLayer(Vec3 cameraPosition) const;
  void planClouds(VkCommandBuffer cmd, const CloudConstants &push, uint32_t r, VkBuffer list);
  VkPipeline cloudPlanPipeline = VK_NULL_HANDLE;
  std::array<std::array<Image, 2>, 3> cloudHistory;
  std::array<std::array<Image, 2>, 3> cloudHistoryDepth;
  VkDescriptorSetLayout cloudMarchSetLayout = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, 6> cloudMarchSets{};
  std::array<VkDescriptorSet, 4> starSets{}; // the same, over the upscaled picture
  VkPipelineLayout cloudMarchLayout = VK_NULL_HANDLE;
  VkPipeline cloudMarchPipeline = VK_NULL_HANDLE;
  VkPipeline cloudMarchGrownPipeline = VK_NULL_HANDLE; // for grown clouds alone
  VkPipeline cloudResolvePipeline = VK_NULL_HANDLE;
  VkPipeline cloudCompositePipeline = VK_NULL_HANDLE;
  VkPipeline starsPipeline = VK_NULL_HANDLE;
  VkPipeline cloudRaysPipeline = VK_NULL_HANDLE;
  VkPipeline skyCapturePipeline = VK_NULL_HANDLE;
  VkPipeline skyCaptureGrownPipeline = VK_NULL_HANDLE;
  bool cloudsEnabled = true;
  // Clouds grown ahead of time (renderer_cloud_volume.cpp): a series of moments,
  // two of them drawn and the one after loading, and the light grid.
  struct CloudMoment {
    int index = -1; // in the series; -1: none
    Image bricks;
    Image wind;
    Buffer buffer; // GpuCloudVolume, then the index
    // Mapped: the buffer's bytes, the bricks as the image's rows, the wind.
    Buffer staging;
    // Fills the staging buffer; the moment is drawable once all of it is uploaded.
    std::future<void> loading;
    uint32_t uploaded = 0; // of kCloudUploads
    uint64_t copiedIn = 0; // the last frame that copied from the staging buffer
  };
  // One series; in memory only while its family needs it (GpuCloudSky).
  struct GrownSeries {
    std::array<CloudMoment, 3> moments;
    std::vector<std::filesystem::path> files;
    std::vector<float> times; // when each comes (s), from 0
    float length = 0.0f;
    GpuCloudVolume head;
    VkExtent3D atlas{};
    // In a moment's staging buffer the bricks start at bufferBytes, the wind here.
    VkDeviceSize bufferBytes = 0;
    VkDeviceSize windAt = 0;
    uint32_t levels = 0;
    float size = 0.0f;
    float shade = 0.0f;
    float middle[2] = {}; // of its clouds, in shares of the block
    std::future<void> making; // its images and buffers
    bool resident = false;
    bool placed = false; // its moments have been asked for since
    bool drawable = false; // the moments around now are in place
    // Frames since anything asked for it.
    uint32_t idle = 0;
    // Sun depth, then light from the sun and the sky: as gathered, then
    // filtered; the clouds as they are now, the blocks that hold any, how far
    // clear air reaches (cloud_room.comp) and what that takes to work out.
    std::array<Image, 12> light{};
    VkExtent3D lightExtent{};
    VkDescriptorSet lightSet = VK_NULL_HANDLE;
    uint32_t firstTexture = 0;
    // Times the grid was gone over, and how far into this time, of how many parts.
    uint32_t lightPass = 0;
    uint32_t lightPart = 0;
    uint32_t lightParts = 1;
    double lightDone = 0.0; // times over, to compare with the others'
    uint32_t fineBricks = 0; // of the finest level, at most
    double airSeconds = -1.0; // the game time its air was last brought up to
    uint32_t airStage = 0; // of doing so; 0: done
    // Passes behind the grid's mean, and the sun it was lit by.
    uint32_t lightCount = 0;
    bool lightCleared = false;
    bool lightStarted = false;
    // Came while others are drawn: lit little by little before it shows.
    bool joining = false;
    Vec3 lightSun{};
  };
  std::array<GrownSeries, kMaxCloudSkies> grownSkies;
  // One height's skies, and which lies where.
  struct GrownFamily {
    CloudHeight height = CloudHeight::Low;
    bool everywhere = false;
    uint32_t first = 0; // of grownSkies
    uint32_t count = 0;
    CloudCover cover;
    CloudCover::Place place{};
  };
  std::vector<GrownFamily> grownFamilies;
  std::vector<std::future<void>> cloudsLeaving; // what dropped series held
  std::optional<Weather> weatherNow; // setWeather's
  GpuGrownClouds grownGpu; // the layers drawn now
  std::array<uint32_t, kMaxCloudLayers> grownLayerFamily{};
  uint32_t lightTurn = 0;
  float cloudFrameSeconds = 1.0f / 60.0f; // smoothed
  float skyCaptureDue = 0.0f;             // passes of the sky's picture
  uint32_t skyCaptureHalf = 0;            // of it, whose turn it was
  double cloudSeconds = 0.0; // game time
  double cloudSecondsBefore = 0.0; // the last frame's
  Vec3 cloudLightSun{};
  VkDescriptorSetLayout cloudLightSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool cloudLightPool = VK_NULL_HANDLE;
  VkPipelineLayout cloudLightLayout = VK_NULL_HANDLE;
  VkPipeline cloudLightPipeline = VK_NULL_HANDLE;
  VkPipeline cloudLightFilterPipeline = VK_NULL_HANDLE;
  VkPipeline cloudLightAirPipeline = VK_NULL_HANDLE;
  VkPipeline cloudRoomPipeline = VK_NULL_HANDLE;
  // The resolution last frame's history was resolved at (none yet: 2).
  uint32_t cloudHistoryResolution = 2;
  double cloudShares = 0.0; // CloudConstants::shares
  uint32_t cloudBlock = 0; // CloudConstants::block, the last frame's
  uint64_t cloudBlockSince = 0; // and the frame it changed
  // Bottom and top (m) of the cloud layer at the camera, from setWeather.
  float cameraCloudLayer[2] = {};
  // Last frame's cloud wind offset modulo a short period, for the
  // displacement since then.
  float cloudWindLocal[2] = {};
  bool cloudWindLocalValid = false;
  // The cloud wind's displacement summed since startup (x, z), in double:
  // the cloud shadow map's texel grid moves with it.
  double cloudWindTravel[2] = {};
  // The cloud shadow map's texel indices of the camera in the cloud frame,
  // last frame (placeCloudShadow); a change re-marches the whole map.
  int64_t cloudShadowSnap[2] = {};
  bool cloudShadowFullRefresh = true;
  // The weather cell the shadow map and the sky capture were last marched
  // with (placeCloudShadow); a change (cloud-cells from the G panel)
  // re-marches both whole, not half the rows or a quarter of the texels.
  float cloudFieldCell = 0.0f;
  bool cloudFieldChanged = false;

  std::vector<GpuMesh> meshes;
  // Per mesh, its far-field template voxels (ClusterLod::farBricks and
  // farVoxels; empty unless it voxelizes), for buildFarField.
  struct MeshFarVoxels {
    std::vector<VoxelBrickRef> bricks;
    std::vector<PackedVoxel> voxels;
  };
  std::vector<MeshFarVoxels> meshFarVoxels;

  std::shared_ptr<struct Film> film; // renderer_film.cpp
  void collectFilm(uint32_t slot);
  void recordFilm(VkCommandBuffer cmd, uint32_t slot, VkImage shown);
  void destroyFilm();
  std::optional<std::filesystem::path> capturePath;
  // Per CaptureSource after Display.
  std::array<std::optional<std::filesystem::path>, kAttachmentCaptures> attachmentCapturePaths;
  bool albedoCapture = false;
  // The traced scene written out as text (renderer_records.cpp).
  struct LandTileName {
    float cell = 0;   // m
    uint64_t net = 0; // of its triangles; only with land.check
  };
  std::optional<std::filesystem::path> recordsPath;
  Buffer recordsReadback;
  uint32_t tracedRecords = 0; // that the last build read, empty ones too
  void copyRecords(VkCommandBuffer cmd);
  void writeRecords();
  std::map<uint32_t, LandTileName> landTileNames() const; // by their place in the table

  void createSwapchain();
  void ensureDiffuseAlbedo();
  void destroySwapchain();
  void createBloomChain();
  void createFrames();
  void createDescriptors();
  void createPipelines();
  void createExposureBuffers();
  void createScene();
  void createRasterLists();
  void createAtmosphere();
  void createGrade();
  void createMaterialSystem();
  void computeDfgLut();
  void createClouds();
  void createReference();
  void destroyReference();
  void resetReference();
  void dispatchReference(VkCommandBuffer cmd, const Camera &camera, VkDeviceAddress scene);
  void destroyClouds();
  void destroyCloudVolume();
  // What a series holds, from its files' heads.
  void openCloudSeries(GrownSeries &series, const std::filesystem::path &path);
  void clearCloudLight(VkCommandBuffer cmd, GrownSeries &series);
  void bindCloudLight(VkCommandBuffer cmd, const GrownSeries &series);
  void dispatchCloudLight(VkCommandBuffer cmd, VkPipeline pipeline, const CloudLightConstants &push,
                          VkExtent3D cells, bool wait);
  void updateCloudAir(VkCommandBuffer cmd, const FrameData &frame, uint32_t sky, bool wait);
  // Its textures, buffers and light grid, and back.
  void makeCloudSeries(GrownSeries &series);
  bool loadCloudSeries(uint32_t sky, bool wait);
  bool roomForClouds(const GrownSeries &series) const;
  void dropCloudSeries(GrownSeries &series);
  void createCloudLightPipelines();
  static void readCloudMoment(const GrownSeries &series, CloudMoment &moment, int index);
  CloudMoment &cloudMoment(GrownSeries &series, int index, int now);
  // Which skies lie where, and between which of their moments; loads and drops them.
  void placeGrownClouds(const Weather &weather, Vec3 camera);
  void placeClouds(uint32_t sky, double seconds, bool wait);
  void placeCloudShade(Vec3 sun, Vec3 camera);
  void drawCloudShade(VkCommandBuffer cmd, const FrameData &frame, Vec3 sun);
  void writeGrownClouds(const FrameData &frame);
  void uploadCloudMoment(VkCommandBuffer cmd, const GrownSeries &series, CloudMoment &moment, uint32_t parts);
  void uploadClouds(VkCommandBuffer cmd);
  void drawCloudLight(VkCommandBuffer cmd, const FrameData &frame, uint32_t sky, bool wait);
  // The light inside the grown clouds, a pass or more per frame.
  void startCloudLight(VkCommandBuffer cmd, const FrameData &frame, Vec3 sunDirection);
  static float lightWork(const GrownSeries &series);
  void workOnCloudLight(VkCommandBuffer cmd, const FrameData &frame);
  void createGi();
  void destroyGi();
  void writeGiAlbedoSet();
  void drawGiProbes(VkCommandBuffer cmd, Vec3 cameraPosition, uint32_t frameIndex);
  void drawGiGround(VkCommandBuffer cmd);
  void drawGiAlbedo(VkCommandBuffer cmd, VkDeviceAddress sceneBuffer);
  void createGiScreenTargets();
  void destroyGiScreenTargets();
  void drawGiScreen(VkCommandBuffer cmd, VkDeviceAddress sceneBuffer);
  void placeWeatherMap(Vec3 cameraPosition);
  void drawWeatherMap(VkCommandBuffer cmd, const FrameData &frame);
  void placeCloudShadow(Vec3 cameraPosition, Vec3 sunDirection);
  void drawCloudShadow(VkCommandBuffer cmd, const FrameData &frame);
  void drawSkyCapture(VkCommandBuffer cmd, const FrameData &frame);
  void createCloudTargets();
  void drawStars(VkCommandBuffer cmd, const FrameData &frame);
  void destroyCloudTargets();
  bool cameraInCloudLayer(Vec3 cameraPosition) const;
  void drawClouds(VkCommandBuffer cmd, const FrameData &frame, Vec3 cameraPosition,
                  const PushConstants &scenePush,
                  const std::function<void(const char *)> &endPass);

  Image createImage(VkFormat format, VkExtent3D extent,
                    VkImageUsageFlags usage, VkImageAspectFlags aspect,
                    uint32_t mipLevels = 1);
  Image createRenderImage(VkFormat format, VkImageUsageFlags usage,
                          VkImageAspectFlags aspect);
  Image createDisplayImage(VkFormat format, VkImageUsageFlags usage,
                           VkImageAspectFlags aspect);
  void destroyImage(Image &image);

  Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                      VmaAllocationCreateFlags flags,
                      VkDeviceSize alignment = 0);
  void destroyBuffer(Buffer &buffer);
  // A buffer at least 1.5x larger than `pool` that holds `bytes`, or none
  // if `pool` already does.
  Buffer grownPool(const Buffer &pool, VkDeviceSize bytes, VkBufferUsageFlags usage);
  // Shrinks every mesh pool to the bytes in use (growth leaves up to a
  // third unused), before placement and the far field allocate.
  void trimPools();
  Buffer uploadStorage(const void *data, VkDeviceSize bytes);
  void writeTexture(uint32_t index, VkImageView view, VkSampler sampler,
                    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  void uploadTerrainHeights(const Heightfield &field);
  void buildTerrainNormals(const Heightfield &field);

  AccelerationStructure
  createAccelerationStructure(VkAccelerationStructureTypeKHR type,
                              VkDeviceSize size);
  void destroyAccelerationStructure(AccelerationStructure &as);
  // One geometry per mesh (a hit's geometry index is the position in
  // `meshIndices`), compacted. builtBytes: the size before compaction.
  AccelerationStructure buildBlas(std::span<const uint32_t> meshIndices,
                                  VkDeviceSize *builtBytes = nullptr);
  // (Re)creates the TLAS and its scratch and record buffers for `capacity`
  // instances.
  void createTlas(uint32_t capacity);
  // (Re)creates the visibility buffer for the current placement, all
  // invisible.
  void createVisibility();
  void buildTlas(VkCommandBuffer cmd, FrameData &frame);
  // The BLAS geometry of one mesh's triangles.
  VkAccelerationStructureGeometryKHR blasGeometry(const GpuMesh &mesh, VkDeviceAddress indices,
                                                  VkTransformMatrixKHR &transform,
                                                  VkDeviceAddress transformAddress);
  void buildPlacedTlas(std::span<const Prototype> prototypes,
                       std::span<const PlacementLayer> layers,
                       const std::vector<std::array<float, 4>> &bounds);
  // The far field of the current placement: prototype templates, then the
  // splat over the placed table (offsets: setPlacement's per (cell, layer)).
  void buildFarField(std::span<const Prototype> prototypes,
                     std::span<const PlacementLayer> layers,
                     const std::vector<uint32_t> &offsets);
  void destroyFarField();
  // Returns the maps' bytes (0: no forest).
  VkDeviceSize createFarShadow(const FarFieldGrid &grid, const std::vector<FarCell> &farCells);
  void destroyFarShadow();
  void dispatchFarShadow(VkCommandBuffer cmd, uint32_t index, uint32_t first, uint32_t count);
  void updateFarShadow(Vec3 sun, SceneData &scene);
  void recordFarShadow(VkCommandBuffer cmd);
  void checkFarShadow(const FarFieldCpu &cpu);
  void updateTerrainShadow(Vec3 sun, Vec3 cameraPosition, VkDeviceAddress sceneAddress,
                           SceneData &scene);
  void recordTerrainShadow(VkCommandBuffer cmd);
  void destroyTerrainShadow();
  // Far cells as their voxels (voxel.mesh/frag), in the early scene pass.
  void drawFarField(VkCommandBuffer cmd);
  void uploadInstances(VkCommandBuffer cmd, FrameData &frame);
  // Streamed placement: writes the slots whose cell changed for `camera`
  // into frame.streamUpdates (all of them after setPlacement) and returns
  // how many; recordStreamUpdate then places them. Debug runs the update on
  // its own before the frame and checks it against evaluatePoint.
  uint32_t planStreamUpdates(const Vec3 &camera, FrameData &frame);
  void recordStreamUpdate(VkCommandBuffer cmd, const FrameData &frame, uint32_t updates);
  void checkStreamUpdate(const FrameData &frame, uint32_t updates);
  void destroyStreamBuffers(Stream &stream);
  void destroyStream();
  void resetDrawCounters(VkCommandBuffer cmd, const Buffer &counters);
  // Writes the voxel pools' addresses into voxelPoolInfo.
  void writeVoxelPoolInfo();
  // Copies counters into the frame's readback slot (0: main view, 1 + i:
  // cascade i).
  void readBackCounters(VkCommandBuffer cmd, const FrameData &frame, const Buffer &counters,
                        uint32_t slot);
  void readCounters(FrameData &frame);
  // VMA's allocated blocks on the device-local heaps (VRAM), and on all
  // heaps (system memory too).
  struct MemoryUse {
    VkDeviceSize deviceLocal = 0;
    VkDeviceSize all = 0;
  };
  MemoryUse memoryUse() const;
  // Whose the memory is that is taken on this thread while one of these lives; the innermost counts.
  class MemoryOwner {
  public:
    explicit MemoryOwner(const char *name) : before(current) { current = name; }
    ~MemoryOwner() { current = before; }
    MemoryOwner(const MemoryOwner &) = delete;
    MemoryOwner &operator=(const MemoryOwner &) = delete;
    static thread_local const char *current;

  private:
    const char *before;
  };
  void countMemory(VmaAllocation allocation);   // just taken
  void uncountMemory(VmaAllocation allocation); // about to be given back
  std::mutex memoryLock;
  std::map<std::string, VkDeviceSize> memoryOf; // bytes on the GPU's own heaps, by owner
  // The largest memoryUse while models load (a growing pool's old and new
  // buffers coexist), printed with the TLAS line.
  MemoryUse loadPeak;
  // A cascade's cull: its own scene copy and counters (null: the main view).
  struct ShadowCull {
    VkDeviceAddress scene;
    const Buffer *counters;
  };
  CullConstants cullConstants(const FrameData &frame, uint32_t phase,
                              const ShadowCull *shadow = nullptr) const;
  void cullCells(VkCommandBuffer cmd, const FrameData &frame, uint32_t phase,
                 const ShadowCull *shadow = nullptr);
  void cullInstances(VkCommandBuffer cmd, const FrameData &frame, uint32_t phase,
                     const ShadowCull *shadow = nullptr);
  void traverseClusters(VkCommandBuffer cmd, const FrameData &frame, uint32_t phase,
                        const ShadowCull *shadow = nullptr);
  void cullClusters(VkCommandBuffer cmd, const FrameData &frame, uint32_t phase,
                    const ShadowCull *shadow = nullptr);
  void expandVoxelBricks(VkCommandBuffer cmd, const FrameData &frame, uint32_t phase,
                         const ShadowCull *shadow = nullptr);
  // Raster sun shadows (renderer_shadows.cpp). plan runs on the CPU before
  // the scene upload and fills scene.sunShadows; record renders what plan chose.
  void createSunShadows();
  void createShadowMaps();
  void destroySunShadows();
  void planSunShadows(SceneData &scene, uint32_t frameSlot, Vec3 camera, Vec3 sunDirection);
  void recordSunShadows(VkCommandBuffer cmd, const FrameData &frame);
  void shiftShadowMap(VkCommandBuffer cmd, uint32_t i);
  // Debug views and the pixel pick (renderer_debug.cpp). Everything here but
  // the CPU tables exists only while debugTargetsWanted().
  DebugView debugView = DebugView::None;
  bool debugTargetsKept = false;
  // The scene pipelines in use are the debug set (createScenePipelines).
  bool debugPipelines = false;
  // The other scene pipeline set (debug or normal), kept after a switch so
  // switching back is a swap, not a ~3-5 s recompile
  // (switchScenePipelines); destroyScenePipelines drops it too.
  std::array<VkPipeline, 11> otherScenePipelines{};
  bool otherScenePipelinesDebug = false;
  bool otherScenePipelinesValid = false;
  // Loaded from and saved to pipelineCachePath() (vulkan_util.h
  // setPipelineCache).
  VkPipelineCache pipelineCache = VK_NULL_HANDLE;
  Image debugId;
  // setVisibilityBuffer; the id target exists while it is on. The debug set
  // stays forward, so the visibility path is active only outside it.
  bool visibilityBuffer = false;
  Image visibilityId;
  bool visibilityActive() const { return visibilityBuffer && !debugPipelines; }
  // The resolve (renderer_visibility.cpp), with the targets while on:
  // set 2 = the id target and the stats counters (resolved, clamped pixels
  // on every 16th frame, over the run).
  VkDescriptorSetLayout visibilitySetLayout = VK_NULL_HANDLE;
  VkDescriptorPool visibilityPool = VK_NULL_HANDLE;
  VkDescriptorSet visibilitySet = VK_NULL_HANDLE;
  VkPipelineLayout resolveLayout = VK_NULL_HANDLE;
  VkPipeline resolvePipeline = VK_NULL_HANDLE;
  Buffer resolveStats;
  void createVisibilityResolve();
  void destroyVisibilityResolve();
  // Scene attachment 3 when no diffuse albedo target exists (GI off, no RR).
  Image debugAlbedo;
  // The same for attachment 5, when neither the GI nor the upscaler made it.
  Image debugNormal;
  // The last frame's sun cascades (0: not used), for the cascades view.
  std::array<float, kShadowCascades> debugCascadeRadii{};
  // Per global cluster index: its DAG level, 4 per uint (debug_view.frag).
  Buffer debugClusterLevels;
  // Two uvec4 per render pixel: the light split (debug_id.glsl
  // writeDebugLight), cleared to 0 before the scene pass.
  Buffer debugLight;
  DebugFilter debugFilter;
  VkDescriptorSetLayout debugSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool debugPool = VK_NULL_HANDLE;
  VkDescriptorSet debugSet = VK_NULL_HANDLE;
  VkPipelineLayout debugLayout = VK_NULL_HANDLE;
  VkPipeline debugPipeline = VK_NULL_HANDLE;
  // Per plant: its meshes and moving parts (Renderer::setMovingParts).
  struct Plant {
    std::vector<uint32_t> meshes;
    std::vector<MovingPart> parts;
    float height = 0.0f;   // m above its foot
    float leafArea = 0.0f; // m^2, one side
    // Its triangles again, sorted by part, then mesh: per pair, a run of
    // `indices` (without the mesh's vertexOffset).
    struct Range {
      uint32_t part, mesh, firstIndex, triangles;
    };
    std::vector<Range> ranges;
    std::vector<uint32_t> indices;
  };
  std::vector<Plant> plants;
  // Whether plants move in the ray tracing structures while path tracing,
  // how far away part by part, and the wind's strength (RendererSettings).
  bool plantsMove = true;
  float plantReach = 60.0f;
  float plantWind = 1.0f;
  bool plantsMoving = false; // the TLAS holds moving records
  // The plants' tables (GpuMoving), their parts' BLASes, one buffer per
  // plant, and the part records asked for by the last frames.
  Buffer moving, movingParts, movingPlants, movingGeometries, movingIndices, movingRecords,
      movingCounter;
  std::vector<Buffer> partBlasBuffers;
  // The land near the eye, made as it is needed (renderer_land.cpp).
  std::shared_ptr<LandStream> land;
  LandSettings landSettings;
  bool landOn = false;   // this frame
  Vec3 landEye;
  // What the camera sees of what stands on the land (renderer_stands.cpp).
  struct LandView {
    float pixel = 0.001f, sidePixel = 0.001f; // a pixel of the finished picture over its distance, in the middle and at the side
    float shadow = 1.0f; // times as long as the thing
    std::array<std::array<float, 4>, 4> sides{};
    std::array<std::array<float, 2>, 17> around{}; // directions on the land from one side of the view to the other
    void look(const Camera &camera, float aspect, float height, float sunHigh);
  } landView;
  bool landLeft = false; // it was still in the last one's TLAS
  bool beginLand(GpuRadianceCache &scene, uint32_t rockMaterial);
  void recordLand(VkCommandBuffer cmd, uint32_t frameSlot, const Camera &camera, float sunHigh);
  uint32_t copyLandRecords(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind);
  VkDeviceAddress landMake() const;
  // What stands on it (renderer_stands.cpp).
  std::shared_ptr<struct LandStands> stands;
  uint32_t standCount = 0; // two frames ago
  uint32_t mostStands = 0; // as many as the GPU's memory has room for
  float standsFit = 1.0f;  // how far they are seen, times what is asked for, as room and time allow
  float standsSeen() const; // so many times its extent away a thing is there
  void fitStands();
  float standsMs = 0.0f;   // what the traced scene takes to put together, lately
  // Opacity micromaps (renderer_micromap.cpp), where the GPU has them.
  bool micromaps = false;
  VkPipelineLayout micromapLayout = VK_NULL_HANDLE;
  VkPipeline micromapPipeline = VK_NULL_HANDLE;
  bool attachMicromap(uint32_t meshIndex, VkAccelerationStructureTrianglesOpacityMicromapEXT &link);
  void destroyMicromaps();
  float plantsSway() const { return plantsMove ? plantWind : 0.0f; }
  VkDeviceAddress standTints() const;
  VkDeviceAddress standShapes() const;
  VkDeviceAddress standFars() const;
  VkDeviceAddress standGusts() const;
  std::pair<VkDeviceAddress, uint32_t> standKinds() const;
  uint32_t recordStands(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye);
  VkDeviceAddress structureAddress(VkAccelerationStructureKHR handle) const;
  uint32_t rockMaterial = 0; // plain; the land's tiles colour it; 0: not made yet
  std::vector<VkAccelerationStructureKHR> partBlas;
  VkPipelineLayout movingLayout = VK_NULL_HANDLE;
  VkPipeline movingSelect = VK_NULL_HANDLE, movingPose = VK_NULL_HANDLE;
  // Per prototype: its plant + 1, or 0. Builds the parts' BLASes and tables.
  std::vector<uint32_t> buildMovingPlants(std::span<const Prototype> prototypes);
  void destroyMovingPlants();
  // Poses the plants and rebuilds the TLAS over them, or once at rest when
  // `move` is off.
  void recordMovingPlants(VkCommandBuffer cmd, FrameData &frame, bool move, Vec3 camera);
  // CPU only, filled by uploadMesh / setMeshName / setMaterialName.
  std::vector<uint8_t> clusterLevels;
  std::vector<uint32_t> clusterMeshes;
  std::vector<std::string> meshNames;
  std::vector<std::string> materialNames;
  bool debugTargetsWanted() const {
    return debugView != DebugView::None || debugTargetsKept ||
           debugFilter.mode != DebugFilterMode::None;
  }
  void updateDebugTargets();
  void createScenePipelines(bool debugId);
  void destroyScenePipelines();
  std::array<VkPipeline *, 11> scenePipelineSlots();
  // Makes the debug (or normal) scene set current, swapping with the kept
  // other set when it is that one, else keeping the current set and
  // creating the other.
  void switchScenePipelines(bool debug);
  void destroyDebugTargets();
  // Inside a rendering pass onto a swapchain-format target of `extent`.
  void drawDebugView(VkCommandBuffer cmd, DebugView view, VkExtent2D extent);
  void selectTerrain(VkCommandBuffer cmd, const FrameData &frame);
  void drawTerrain(VkCommandBuffer cmd);
  void generateGrass(VkCommandBuffer cmd, const FrameData &frame);
  void drawGrass(VkCommandBuffer cmd, const FrameData &frame);
  void buildDepthPyramid(VkCommandBuffer cmd);
  void createDepthPyramid();

  void resetExposure();

  template <typename Record> void submitNow(Record &&record);
};

// IEEE half (GPU readbacks) to float.
float halfToFloat(uint16_t h);

// SceneData.debugFilter (debug_id.glsl): mode << 30 | material bit | target.
uint32_t encodeDebugFilter(const DebugFilter &filter);

// FNV-1a over bytes, for the Debug hashes of load-time GPU tables.
inline uint64_t fnv1a(uint64_t hash, const void *data, size_t bytes) {
  const auto *p = static_cast<const uint8_t *>(data);
  for (size_t i = 0; i < bytes; ++i) {
    hash = (hash ^ p[i]) * 0x100000001b3ull;
  }
  return hash;
}

// Records commands with `record`, submits them and waits until the GPU is
// done. Only for loading, never per frame.
template <typename Record> void Renderer::Impl::submitNow(Record &&record) {
  VkDevice dev = device.device;
  check(vkResetFences(dev, 1, &uploadFence), "vkResetFences");
  check(vkResetCommandBuffer(uploadCommandBuffer, 0), "vkResetCommandBuffer");

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  check(vkBeginCommandBuffer(uploadCommandBuffer, &beginInfo),
        "vkBeginCommandBuffer");
  record(uploadCommandBuffer);
  check(vkEndCommandBuffer(uploadCommandBuffer), "vkEndCommandBuffer");

  VkCommandBufferSubmitInfo cmdInfo{};
  cmdInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  cmdInfo.commandBuffer = uploadCommandBuffer;

  VkSubmitInfo2 submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit.commandBufferInfoCount = 1;
  submit.pCommandBufferInfos = &cmdInfo;
  check(vkQueueSubmit2(graphicsQueue, 1, &submit, uploadFence),
        "vkQueueSubmit2");
  check(vkWaitForFences(dev, 1, &uploadFence, VK_TRUE, UINT64_MAX),
        "vkWaitForFences");
}

} // namespace meridian
