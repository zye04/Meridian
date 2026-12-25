// Private state of meridian::Renderer, shared by renderer_setup.cpp,
// renderer_resources.cpp, renderer_terrain.cpp, renderer_placement.cpp and
// renderer_frame.cpp.
#pragma once

#include "gpu_types.h"
#include "vulkan_util.h"

#include <unordered_map>
#include "memory_book.h"
#include <meridian/terrain/land.h>
#include <meridian/terrain/land_tiles.h>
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
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace meridian {

struct LandStream; // renderer_land.cpp

// A tile of the land for renderer_records.h.
struct LandTileName {
  float cell = 0;   // m
  uint64_t net = 0; // of its triangles; only with land.check
};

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
  // Only created when the upscaler wants guides (Ray Reconstruction).
  Image diffuseAlbedo;
  Image specularAlbedo;
  Image normalRoughness;
  Image specularHitDistance;
  // Display-sized: the upscaler's output, read by the exposure histogram,
  // the tonemap and .pfm captures. Always in VK_IMAGE_LAYOUT_GENERAL.
  Image output;
  std::unique_ptr<Upscaler> upscaler;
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
  bool historyValid = false;
  Mat4 previousViewProjection;
  Mat4 previousView;
  Vec3 previousCameraPosition;
  float cameraMoves = 0.0f; // how much the camera's movement softens the picture (draw()), 0 to 1: at once, and going again in a quarter of a second
  // From setWeather; the history is copied to the frame's buffer in draw.
  GpuWind wind;
  GpuWind previousWind;
  float windBefore = 0.0f; // the wind's clock a frame ago: previousWind is this frame's by the time the traced scene is built
  // What shapes it (setLand, setWindSources), its GPU copy
  // and last frame's.
  WindField windField;
  Air air;
  GpuWindField gpuWindField, previousWindField;
  Buffer windLand, windCover;
  void uploadWindLand(const Heightfield &field);
  // The frame's wind under this sun, into the frame's buffer.
  void updateWind(FrameData &frame, Vec3 sunDirection);
  GpuWeather weather;
  std::array<GpuWeatherHistorySample, kWeatherHistoryCapacity> weatherHistory{};
  // Wind offset and time from setWeather, the map window from draw.
  GpuClouds clouds;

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
  bool loadPrinted = false;
  // The path tracer (renderer_path_tracing.cpp).
  uint32_t pathBounces = 4;
  uint32_t pathSamples = 1;
  float pathCap = 16.0f, pathMotionSharpness = -0.6f, pathSharpness = 0.0f;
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
    return pathMemory && pathSamples == 1 && pathBounces > 1 && cloudsEnabled &&
           clouds.grownLayers > 0;
  }
  bool radianceStale = true; // of another place or time: emptied before use
  uint64_t radianceSettled = 0; // the frame from which it is kept again
  VkPipeline pathPipeline = VK_NULL_HANDLE;
  VkPipeline pathManyPipeline = VK_NULL_HANDLE, pathFirstManyPipeline = VK_NULL_HANDLE; // made when first asked for
  void createPathTracer();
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
  bool moonIsMain = false; // MainLight::moon, last frame

  VkCommandPool uploadPool = VK_NULL_HANDLE;
  VkCommandBuffer uploadCommandBuffer = VK_NULL_HANDLE;
  VkFence uploadFence = VK_NULL_HANDLE;

  // Shared by everything that reads the scene buffer: meshes, the sky and
  // the atmosphere compute passes.
  VkPipelineLayout sceneLayout = VK_NULL_HANDLE;
  // GPU scene: shared geometry pools and the mesh table.
  Buffer vertexPool;
  Buffer indexPool;
  uint32_t vertexCount = 0;
  uint32_t indexCount = 0;
  Buffer meshTable;
  Buffer instanceTable; // of the hand-placed instances
  std::vector<InstanceData> instances;
  // The instance table and the TLAS are built on the first frame and again
  // after instances change.
  bool instancesDirty = true;
  // The traced scene (TLAS), shared by both frames in flight, and its records (buildTlas).
  AccelerationStructure tlas;
  Buffer tlasScratch;
  Buffer tlasRecords;
  // Terrain (renderer_terrain.cpp): the heightfield, its normal map (both
  // in the bindless table) and min/max pyramid (empty until setLand).
  Image terrainHeightImage;
  Image terrainNormalImage;
  Buffer terrainPyramid;
  // Trilinear, anisotropic, mirrored repeat like the heightfield itself.
  VkSampler terrainSampler = VK_NULL_HANDLE;

  // setLand's. The renderer only reads it, as everybody does.
  std::shared_ptr<const Land> theLand;
  std::shared_ptr<const Forest> theForest; // that grows on it; none: it has no trees
  void startLand(); // its tiles, for the traced scene (renderer_land.cpp)
  const Heightfield &heights() const; // none before there is a land
  // The terrain shadow-height map (renderer_terrain_shadow.cpp), near and
  // far window, and the sun and windows it was last built for.
  Buffer terrainShadowMap[2];
  VkPipelineLayout terrainShadowLayout = VK_NULL_HANDLE;
  VkPipeline terrainShadowPipeline = VK_NULL_HANDLE;
  TerrainShadowConstants terrainShadowBuild[2];
  Vec3 terrainShadowSun{};
  bool terrainShadowValid = false;
  bool terrainShadowPending[2] = {};
  VkSampler nearestSampler = VK_NULL_HANDLE;
  VkSampler linearSampler = VK_NULL_HANDLE;
  VkDescriptorSetLayout postSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkDescriptorSet postSet = VK_NULL_HANDLE;
  VkPipelineLayout postLayout = VK_NULL_HANDLE;
  VkPipeline histogramPipeline = VK_NULL_HANDLE;
  VkPipeline exposurePipeline = VK_NULL_HANDLE;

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
  Eye eye;
  Screen screen;
  GpuEye eyeGiven; // what eyeBuffer holds
  Buffer eyeBuffer;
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
  // How far (pixels) each of the last frames moved the view of the clouds.
  std::array<float, 256> cloudViewMoved{};
  void noteViewMoved(const Mat4 &view, Vec3 from, float pixelsPerRadian);
  uint32_t cloudStillFor() const; // CloudConstants::stillFor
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

  std::shared_ptr<struct Film> film; // renderer_film.cpp
  void collectFilm(uint32_t slot);
  void recordFilm(VkCommandBuffer cmd, uint32_t slot, VkImage shown);
  void destroyFilm();
  std::optional<std::filesystem::path> capturePath;
  // Per CaptureSource after Display.
  std::array<std::optional<std::filesystem::path>, kAttachmentCaptures> attachmentCapturePaths;
  bool albedoCapture = false;
  std::shared_ptr<struct SceneRecords> records; // renderer_records.h
  std::map<uint32_t, LandTileName> landTileNames() const; // by their place in the table

  void createSwapchain();
  void destroySwapchain();
  void createBloomChain();
  void createFrames();
  void createDescriptors();
  void createPipelines();
  void createExposureBuffers();
  void createScene();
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
  void placeGrownClouds(const Weather &weather, Vec3 camera, Vec3 sunDirection);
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
  // A structure of its own (GpuMesh::blas) for each of these meshes that has none yet.
  void buildBlases(std::span<const uint32_t> meshIndices);
  // One for each group, all in the same two submits.
  std::vector<AccelerationStructure> buildTogether(std::span<const std::span<const uint32_t>> groups, VkDeviceSize *builtBytes = nullptr);
  void uploadTogether(std::span<const MeshData> list, std::span<const MaterialId> of, std::vector<MeshId> &made);
  // (Re)creates the TLAS and its scratch and record buffers for `capacity`
  // instances.
  void createTlas(uint32_t capacity);
  void buildTlas(VkCommandBuffer cmd, FrameData &frame);
  // The BLAS geometry of one mesh's triangles.
  VkAccelerationStructureGeometryKHR blasGeometry(const GpuMesh &mesh, VkDeviceAddress indices,
                                                  VkTransformMatrixKHR &transform,
                                                  VkDeviceAddress transformAddress);
  void updateTerrainShadow(Vec3 sun, Vec3 cameraPosition, VkDeviceAddress sceneAddress,
                           SceneData &scene);
  void recordTerrainShadow(VkCommandBuffer cmd);
  void destroyTerrainShadow();
  void uploadInstances(VkCommandBuffer cmd, FrameData &frame);
  // VMA's allocated blocks on the device-local heaps (VRAM), and on all
  // heaps (system memory too).
  struct MemoryUse {
    VkDeviceSize deviceLocal = 0;
    VkDeviceSize all = 0;
  };
  MemoryUse memoryUse() const;
  void beforeFrame();
  MemoryBook memory; // whose it is
  // The largest memoryUse while models load (a growing pool's old and new
  // buffers coexist), printed with the TLAS line.
  MemoryUse loadPeak;
  // Debug views and the pixel pick (renderer_debug.cpp). Everything here but
  // the CPU tables exists only while debugTargetsWanted().
  DebugView debugView = DebugView::None;
  bool debugTargetsKept = false;
  // Loaded from and saved to pipelineCachePath() (vulkan_util.h
  // setPipelineCache).
  VkPipelineCache pipelineCache = VK_NULL_HANDLE;
  Image debugId;
  // Scene attachment 3 when no diffuse albedo target exists (GI off, no RR).
  Image debugAlbedo;
  // The same for attachment 5, when neither the GI nor the upscaler made it.
  Image debugNormal;
  VkDescriptorSetLayout debugSetLayout = VK_NULL_HANDLE;
  VkDescriptorPool debugPool = VK_NULL_HANDLE;
  VkDescriptorSet debugSet = VK_NULL_HANDLE;
  VkPipelineLayout debugLayout = VK_NULL_HANDLE;
  VkPipeline debugPipeline = VK_NULL_HANDLE;
  bool plantsMove = true;
  bool jitter = true;
  float plantWind = 1.0f; // RendererSettings
  // The land near the eye, made as it is needed (renderer_land.cpp).
  std::shared_ptr<LandStream> land;
  LandSettings landSettings;
  bool landOn = false;   // this frame
  Vec3 landEye;
  // What the camera sees of what stands on the land (renderer_stands.cpp).
  struct LandView {
    float pixel = 0.001f, sidePixel = 0.001f; // a pixel of the finished picture over its distance, in the middle and at the side
    float shadow = 1.0f; // times as long as the thing
    Vec3 light{0.0f, 1.0f, 0.0f}; // the way to what throws it
    std::array<std::array<float, 4>, 4> sides{};
    std::array<std::array<float, 2>, 17> around{}; // directions on the land from one side of the view to the other
    void look(const Camera &camera, float aspect, float height, Vec3 towardsLight);
  } landView;
  bool landLeft = false; // it was still in the last one's TLAS
  bool beginLand(GpuRadianceCache &scene, uint32_t rockMaterial);
  // `towardsLight`: the way to the sun, or the moon at night.
  void recordLand(VkCommandBuffer cmd, uint32_t frameSlot, const Camera &camera, Vec3 towardsLight);
  uint32_t copyLandRecords(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind);
  VkDeviceAddress landMake() const;
  // What stands on it, and what has left it (land_stands.h).
  std::shared_ptr<struct LandStands> stands;
  // Opacity micromaps (renderer_micromap.cpp), where the GPU has them.
  bool micromaps = false;
  VkPipelineLayout micromapLayout = VK_NULL_HANDLE;
  VkPipeline micromapPipeline = VK_NULL_HANDLE;
  void makeMicromaps(std::span<const uint32_t> meshIndices); // where they need one and have none
  bool attachMicromap(uint32_t meshIndex, VkAccelerationStructureTrianglesOpacityMicromapEXT &link) const;
  void destroyMicromaps();
  float plantsSway() const { return plantsMove ? plantWind : 0.0f; }
  VkDeviceAddress structureAddress(VkAccelerationStructureKHR handle) const;
  uint32_t rockMaterial = 0; // plain; the land's tiles colour it; 0: not made yet
  std::vector<std::string> materialNames;
  bool debugTargetsWanted() const {
    return debugView != DebugView::None || debugTargetsKept;
  }
  void updateDebugTargets();
  void destroyDebugTargets();
  // Inside a rendering pass onto a swapchain-format target of `extent`.
  void drawDebugView(VkCommandBuffer cmd, DebugView view, VkExtent2D extent);

  void resetExposure();

  template <typename Record> void submitNow(Record &&record);
};

// IEEE half (GPU readbacks) to float.
float halfToFloat(uint16_t h);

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
