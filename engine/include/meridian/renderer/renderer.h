#pragma once

#include <meridian/core/camera.h>
#include <meridian/debug/debug_view.h>
#include <meridian/renderer/shader_reload.h>
#include <meridian/post/eye.h>
#include <meridian/post/grade.h>
#include <meridian/math/mat4.h>
#include <meridian/math/quat.h>
#include <meridian/geometry/mesh.h>
#include <meridian/sky/cloud_cover.h>
#include <meridian/sky/cloud_volume.h>
#include <meridian/sky/night.h>
#include <meridian/sky/wind_field.h>
#include <meridian/forest/forest.h>
#include <meridian/terrain/land.h>
#include <meridian/geometry/texture.h>
#include <meridian/post/upscaler.h>

#include <array>
#include <functional>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace meridian {

class Window;
class UpscalerProvider;

struct MeshId {
  uint32_t index = 0;
};

struct MaterialId {
  uint32_t index = 0;
};

struct TextureId {
  uint32_t index = 0;
};

struct InstanceId {
  uint32_t index = 0;
};

// What the reference path tracer accumulates (renderer_reference.cpp):
// radiance, the primary hit's diffuse albedo (as the albedo capture), or a
// furnace check of the integrator.
enum class ReferenceMode { Radiance, Albedo, FurnaceWhite, FurnaceLeaf, FurnaceSun };

enum class AlphaMode {
  Opaque,
  // Cut out where alpha < alphaCutoff (foliage, fences). Casts shadows.
  Mask,
  // Alpha-blended over what's behind (glass). Casts no shadows.
  Blend,
};

// glTF metallic-roughness material. Factors multiply the textures.
// Upper bound on (hand-placed) instances, sizing the instance table.
constexpr uint32_t kMaxInstances = 65536;

struct MaterialData {
  float baseColorFactor[4] = {1.0f, 1.0f, 1.0f, 1.0f};
  Vec3 emissiveFactor; // cd/m^2
  float metallicFactor = 1.0f;
  float roughnessFactor = 1.0f;
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  std::optional<TextureId> baseColorTexture;
  std::optional<TextureId> metallicRoughnessTexture;
  std::optional<TextureId> normalTexture;
  std::optional<TextureId> occlusionTexture;
  std::optional<TextureId> emissiveTexture;
  AlphaMode alphaMode = AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  // Render back faces too (thin geometry such as leaves).
  bool doubleSided = false;
  // KHR_materials_diffuse_transmission: the share of diffuse light that
  // passes through a thin surface (leaves) instead of reflecting, and the
  // colour it takes (factor x texture), independent of the base colour.
  float diffuseTransmission = 0.0f;
  Vec3 diffuseTransmissionColor{1.0f, 1.0f, 1.0f};
  std::optional<TextureId> diffuseTransmissionColorTexture;
};

// What requestCapture saves: the displayed frame (PNG, or the linear HDR
// image the tonemap read for a .pfm path), or a scene attachment as the
// frame left it (render-sized .pfm): the diffuse albedo (needs
// enableAlbedoCapture), motion (r, g), specular albedo and normal +
// roughness (only when the upscaler wants guides), the sun light.
// What a part of the renderer holds of the GPU's memory.
struct MemoryShare {
  std::string owner;
  double mib = 0;
};

enum class CaptureSource { Display, DiffuseAlbedo, Motion, SpecularAlbedo, NormalRoughness, Depth };
constexpr size_t kAttachmentCaptures = 5;

// A planet's atmosphere, in kilometers and per-kilometer coefficients.
// Defaults are Earth's (Bruneton 2017 / Hillaire 2020). Change them for other
// worlds: radius, air density (Rayleigh), haze (Mie), ozone, ground color.
// Red, green and blue stand for 680, 550 and 440 nm (sky/spectrum.h); of the
// ozone only green counts, its color is the gas's own.
struct Atmosphere {
  float bottomRadius = 6360.0f;
  float topRadius = 6460.0f;
  Vec3 rayleighScattering = {0.005802f, 0.013558f, 0.033100f};
  float rayleighScaleHeight = 8.0f;
  Vec3 mieScattering = {0.003996f, 0.003996f, 0.003996f};
  Vec3 mieExtinction = {0.004440f, 0.004440f, 0.004440f};
  float mieScaleHeight = 1.2f;
  // Km above sea level where the aerosol layer ends; 0 = no top (a plain
  // exponential).
  float mieLayerTop = 0.0f;
  // Km over which the layer's density falls to zero around mieLayerTop
  // (smoothstep from top - fade/2 to top + fade/2).
  float mieLayerFade = 0.2f;
  // Free-troposphere aerosol density, as a fraction of the layer's sea-level
  // density (mieScattering / mieExtinction are the layer's sea-level values).
  float mieBackground = 0.0f;
  float mieBackgroundScaleHeight = 2.0f;
  // Forward-scattering of haze around the sun, in [0, 1).
  float miePhaseG = 0.8f;
  Vec3 ozoneAbsorption = {0.000650f, 0.001881f, 0.000085f};
  float ozonePeak = 25.0f; // km up, where it is densest
  Vec3 groundAlbedo = {0.3f, 0.3f, 0.3f};

  // The same air for a world whose zero lies so many km above the sea: what was at a height h + km
  // is at h. High places have thin air, and clear: haze thins out much faster than the air does.
  Atmosphere raised(float km) const;

  bool operator==(const Atmosphere &) const = default;
};

// Physical units, linear Rec.709 RGB. The sun direction points toward the
// sun. The atmosphere colors the sunlight and produces the sky.
struct Lighting {
  Vec3 sunDirection = normalize({0.5f, 0.55f, -0.4f});
  // Half the sun's apparent size; it softens shadows with distance.
  float sunAngularRadius = 0.00465f; // radians
  // Sunlight above the atmosphere (the solar illuminance constant).
  Vec3 sunIlluminance = {128000.0f, 128000.0f, 128000.0f}; // lux
  Atmosphere atmosphere;
  Moon moon;
  NightSky night;
};

// Glare of the eye/lens: `intensity` of the HDR image's energy is
// redistributed by a wide, heavy-tailed kernel (bloom.comp), so the sun
// reads as an edgeless glare. `scatter` in [0, 1] weights the wider levels.
// An intensity of 0 skips the pass.
struct Bloom {
  float intensity = 0.015f;
  float scatter = 0.7f;
};

// How the camera meters. The defaults are a careful photographer's; a game with
// a look of its own sets others.
struct Exposure {
  float adaptation = 1.5f; // how fast it follows the light (1/s)
  float lowestEv = -7.0f;  // EV100 it never leaves
  float highestEv = 18.0f;
  float bias = 0.8f; // EV brighter than putting the picture's mean at grey would be
  // The brightest twentieth of the picture stays under this (white is about 3).
  float highlights = 2.0f;
  // EV the exposure may rise over the open landscape's, in shade.
  float shadeLift = 3.0f;
  // By day it never falls under what a light meter reads in the open, so that
  // white clouds stay white however many there are; this many EV brighter.
  bool daylightMeter = true;
  float daylightBias = 0.0f;
  // Whatever that says, the brightest twentieth stays under this: a low sun
  // lights the sky far more than the ground.
  float glare = 1.0f;
  // And under less the dimmer it is, this many EV for each halving below a daylit
  // cloud: a sunset looks bright beside its land, not as bright as noon.
  float glareFade = 0.2f;
  // How far eyes in the dark lose colours and see blue brighter: 0 a camera's, 1 all.
  float nightSight = 0.6f;
  // Dusk stays darker than day: from `duskFrom` lux down, `duskFade` EV for each
  // halving of the light, at most `duskMost` EV.
  float duskFrom = 20000.0f;
  float duskFade = 0.3f;
  float duskMost = 4.0f;
  // Beside the one exposure of the whole picture, each region has its own: where it
  // is more than `localFrom` stops brighter or darker than grey, it keeps this
  // share of what is over. 1: none.
  float localFrom = 1.6f;
  float localHighlights = 0.3f;
  float localShadows = 0.8f;

  bool operator==(const Exposure &) const = default;
};

// Clouds grown ahead of time: their light, and what their picture costs. The
// defaults are true to nature, then put the picture first.
struct CloudSettings {
  // Times the sky's own light in them. 1 is what the atmosphere gives; more
  // turns shade and thin cloud toward the sky's color.
  float skylight = 1.0f;
  // Seconds the last moment of a series takes to dissolve into its first. Read
  // when the series loads.
  float loopFade = 20.0f;
  // Turbulence finer than the grid they grew on, seen up close: times what
  // eddies there would do (0: none).
  float eddies = 1.0f;
  // One pixel of every block x block is marched a frame, each in its turn (1, 2
  // or 4); the others keep what they had, moved with the clouds.
  int block = 2;
  // Times a second each pixel is marched, about, once the frame rate allows more:
  // then only a half or a quarter of the blocks take their turn in a frame.
  float looks = 8.0f;
  // Times that is halved, at most, where clouds are even and change little (0-3).
  int rest = 2;
  // High clouds seen from far below have a picture of their own, each pixel of it looked
  // at so many times a second: they hardly move across the sky, and in fair weather most
  // of the time went to them.
  bool far = true;
  float farLooks = 2.0f;
  int steps = 768; // most along one view ray
  float stride = 1.0f; // times how far apart they are in cloud
  int raySteps = 5; // along one, for their shadows through the haze; 0: none
  // While the clouds change: how often a second their light is gone over, and how
  // many times it remembers. More follows faster and costs more, whatever the
  // frame rate; fewer remembered, more noise.
  float lightRate = 0.5f;
  // Their light is kept in a grid with cells at least this wide (m). Read when
  // the series loads.
  float lightCell = 20.0f;
  int lightMemory = 16;
  // How the skies the weather asks for lie over the land (CloudSpread).
  float spread = 1.0f;
  float spreadSize = 60000.0f;
  // How much high land draws heaped clouds over it by day.
  float peaks = 1.0f;
  int kinds = 3;
  float change = 300.0f;

  bool operator==(const CloudSettings &) const = default;
};

// Live toggles for the effects whose look is subtle, for A/B in the grading
// panel. The defaults are the normal rendering.
struct Effects {
  bool bloom = true;                // off skips the pass
  float cloudOutline = 0.0f;        // cloud silhouette and lobe sharpening, 0 = off, 0..3
  bool cloudFootprint = true;       // cloud march jitter over the whole texel, detail noise mip by its footprint
  float cloudBaseLight = 0.0f;      // light deep inside clouds and at their bases, 0 = off, 0..2
  float cloudCirrusBreakup = 1.0f;  // cirrus streaks bent, turned and cut into fibres, 0 = off, 0..1
  float cloudFlatBase = 0.0f;       // level, smooth cumulus bases, billows on tops and sides, 0..1
  float cloudCirrusVeil = 1.0f;     // cirrus as a faint soft veil: wider, softer, bent streaks, half as opaque, 0..1
  bool cloudSunMarch = true;        // clouds' sun march leaves the layer at its real top: no contour lines toward the sun
  float cloudForwardDiffuse = 0.0f; // forward-biased diffuse light in clouds: edges toward the sun grade into the body, 0..1
  int cloudCells = 2;               // weather cells 4096 m / 2^N (N 0..3): more, smaller clouds
  // How much of the clouds' sun shadow surfaces and the sky irradiance take, 0..1; the clouds' own
  // self-shadow keeps all of it.
  float cloudShadowStrength = 0.6f;
  // Scales the distance surfaces read the aerial perspective at, 0..4: below 1 less haze
  // between the camera and the ground, the sky unchanged; 0 = none.
  float aerialDistanceScale = 1.0f;
  // > 0: the exposure lets highlights (sky gaps, sunflecks) over white cover
  // up to 15 % of the frame before they hold it down, not 5 %, and lifts
  // shade up to 3 + exposureShade EV over open light (exposure.comp).
  float exposureShade = 1.0f;
  bool stableTaa = true; // TAA: Catmull-Rom history, 3x3 reconstruction, no motion sharpen; off = sharper, less stable

  bool operator==(const Effects &) const = default;
};

// GPU time of one named frame pass.
struct PassTime {
  const char *name;
  float ms;
};

// A mesh placed in the world (what loadGltf returns per node primitive).
struct DrawItem {
  MeshId mesh;
  Mat4 transform = Mat4::identity();
};

class Weather;
struct RendererSettings;
struct LandStats;
struct LandStream;

class Renderer {
public:
  // `provider` supplies optional upscaler backends (DLSS) and outlives the
  // Renderer. `aa` is applied before the first swapchain, so the targets
  // are built once: DLSS falls back to TAA where the provider doesn't support
  // the settings; it picks its own render size, TAA renders at renderScale.
  explicit Renderer(Window &window, UpscalerProvider *provider = nullptr,
                    const AaSettings &aa = {});
  ~Renderer();

  Renderer(const Renderer &) = delete;
  Renderer &operator=(const Renderer &) = delete;

  // Uploads a texture into the bindless table; materials refer to it by id.
  TextureId uploadTexture(const TextureData &texture);
  // The texture uploaded earlier under `contentKey` (a hash of its source
  // bytes and colour space, chosen by the caller), or `load()`'s, uploaded
  // and kept under that key: models whose files hold the same texture share
  // one copy. The key is complete only while what `load()` and the upload
  // produce depends on nothing but those bytes and the colour space.
  TextureId uploadTexture(uint64_t contentKey, const std::function<TextureData()> &load);
  bool hasTexture(uint64_t contentKey) const;

  MaterialId createMaterial(const MaterialData &material);

  // The land, all of it in one call: its heights, and if it has a description (terrain/land.h) what
  // lies on it and stands on it. Replaces any land before. The renderer keeps hold of it and reads
  // it; nobody may change it.
  // `forest`: its trees, if it has any.
  void setLand(std::shared_ptr<const Land> land, std::shared_ptr<const Forest> forest = {});

  // What has left the land's rule and moves by itself. `things`: all that are elsewhere than a frame
  // ago; the rest stay where they are. `left`: squares of the land where nothing stands any more.
  static constexpr uint32_t kMostLoose = 4096;
  struct LooseThing {
    uint32_t slot = 0; // under kMostLoose; its place in the traced scene
    int32_t layer = 0; // GroundStand::layer: which kind it is
    uint32_t shape = 0;
    uint32_t key = 0;  // Standing::key: what it looks like hangs on it
    float scale = 1;
    Vec3 at; // of its shape's own zero (StandPose::foot)
    Quat turn;
  };
  struct StandSquare {
    int32_t layer = 0, i = 0, j = 0;
  };
  void setLoose(std::span<const LooseThing> things, std::span<const StandSquare> left);
  // What presses the plants around the eye this frame: they lean away from it and rise again. The
  // nearest kMostPressers count. `seconds`: of the world's time since the last frame.
  static constexpr uint32_t kMostPressers = 64;
  struct Presser {
    Vec3 at;          // its middle
    float radius = 0; // m
    Vec3 velocity;
  };
  void setPressers(std::span<const Presser> pressers, float seconds);
  LandStats landStats() const;

  // Copies the mesh into GPU-only memory. The data can be freed afterwards.
  MeshId uploadMesh(const MeshData &mesh, MaterialId material);
  // The same for many, in a few loads: each load is waited for.
  std::vector<MeshId> uploadMeshes(std::span<const MeshData> meshes, std::span<const MaterialId> materials);

  // Places a mesh in the world, for good.
  InstanceId addInstance(MeshId mesh, const Mat4 &transform);

  // Copies the weather the GPU reads (wind, current state, history) into the
  // next frame. Call every frame before draw; the renderer keeps last
  // frame's wind for motion vectors.
  void setWeather(const Weather &weather);

  // On by default; off skips the cloud march and composite (for A/B).
  void setCloudsEnabled(bool enabled);
  // Clouds grown ahead of time (cloud_volume.h) in place of the noise ones, over
  // the terrain's mean height (setLand first): families of skies, each place
  // showing the one its weather's cover asks for (cloud_cover.h). A series' folder
  // plays in the order of its files' names and over again. None: the noise clouds.
  void setGrownClouds(std::span<const CloudFamily> families);

  // deltaSeconds: time since the previous frame, which paces exposure
  // adaptation. Pass a fixed step for repeatable output.
  void draw(const Camera &camera, const Lighting &lighting, float deltaSeconds);

  // Starts an ImGui frame (Dear ImGui is the overlay): call it, issue the
  // ImGui widgets, then draw(), which renders them over the tonemapped image
  // (captures include them). Frames without a call pay nothing.
  void beginOverlay();

  // Milliseconds the last draw() spent blocked in vkWaitForFences and
  // vkAcquireNextImageKHR, i.e. waiting on the GPU or the display.
  float cpuWaitMs() const;

  // GPU time of a recent frame, measured with timestamp queries: from the
  // first to the last pass timestamp.
  float gpuFrameMs() const;
  // Per-pass GPU time of a recent frame, in frame order. Passes sum to
  // gpuFrameMs().
  std::span<const PassTime> gpuPassTimes() const;

  // The camera jumps (a new view of a multi-view capture): waits for the
  // GPU and drops everything carried from earlier frames, so the next frame
  // starts as the first one after loading does: temporal histories (the
  // upscaler, clouds, motion), the GI caches, every shadow map, the depth
  // pyramid, the exposure, and the jitter and noise sequence.
  void cut();

  // Live shader reload (app/shader_watcher.h). buildChangedShaders builds new
  // pipelines from the compiled shaders that changed on disk; any thread may
  // call it while frames are drawn. applyShaders, between frames, waits for
  // the GPU and switches to them; what is cached from earlier frames (sky
  // tables, shadow maps, grade table) is drawn again. New bindings or push
  // constants need C++ changes, so a rebuild.
  ShaderReload buildChangedShaders();
  void applyShaders();

  // Reference path tracer: from the next draw on, every frame adds one path
  // traced sample per pixel to an accumulation that replaces the upscaler's
  // output (so captures save it); exposure stops adapting and bloom is
  // skipped. Clears any earlier accumulation.
  void beginReference(ReferenceMode mode);
  uint32_t referenceSamples() const;
  // Median over 16x16-pixel tiles of the relative standard error of the
  // tile's mean luminance (waits for the GPU).
  double referenceNoise();

  // The colour grade, baked with the display transform into a 3D LUT on the
  // next frame. Identity by default.
  void setGrade(const Grade &grade);

  void setBloom(const Bloom &bloom);
  void setEffects(const Effects &effects);

  // The settings registry's view of the renderer (control/settings.h,
  // control/renderer_settings.h): applies the fields that differ from the
  // ones in effect, through the setters below and above. Call it
  // between frames.
  void setSettings(const RendererSettings &settings);
  // The values in effect (setEffects clamps some fields, so they can differ
  // from the ones asked for).
  RendererSettings settings() const;

  // Saves the next drawn frame (after tonemapping) as a PNG. For automated
  // visual checks; stalls that frame until the GPU is done. Each source
  // holds its own request, so one frame can save both.
  void requestCapture(const std::filesystem::path &path,
                      CaptureSource source = CaptureSource::Display);
  // Whose the GPU's memory is, the largest first. The driver's and DLSS's own isn't in it.
  std::vector<MemoryShare> memoryShares() const;
  // The next drawn frame's traced scene as text: every record, sorted, and a fingerprint for each
  // kind of thing (renderer_records.cpp). Repeats exactly, unlike a path traced picture, with
  // land.things 0 (else the reach of plants follows the time measured) and land.wait on.
  void requestRecords(const std::filesystem::path &path);
  // A film taken while the game runs at its own speed: room for so many pictures of half the
  // size, kept while filming is on. The file: width, height, count (uint32), the times in
  // seconds (float), then the pictures in BGRA.
  void prepareFilm(size_t most);
  void setFilming(bool on);
  bool saveFilm(const std::filesystem::path &path);
  // Keeps the diffuse albedo target even when neither the upscaler nor GI
  // needs it, so the albedo can be captured. Call before the first frame:
  // later it recreates the targets, which resets temporal history.
  void enableAlbedoCapture();

  // Debug: waits for the GPU, then saves the weather map the last frame drew
  // as a PNG (R coverage, G type, B precipitation; row 0 = north) and prints
  // its window.
  void dumpWeatherMap(const std::filesystem::path &path);

  // Debug: waits for the GPU, then prints the last frame's exposure (EV100)
  // and sky irradiance on an upward-facing surface (relative to the sun's
  // illuminance), with the clouds and of the clear sky alone.
  void printAmbient();

  // Debug views and the pixel pick. The id target (scene attachment 7) and
  // the views' resources exist only while a view is on or keepDebugTargets
  // is set; they are made before the next frame and freed when neither is.
  void setDebugView(DebugView view);
  DebugView debugView() const;
  void keepDebugTargets(bool keep);
  // Wait for the GPU, then: what render pixel (x, y) of the last frame shows
  // (needs the debug targets during that frame), or a view of that frame
  // saved as a display-sized PNG.
  std::optional<PixelPick> pick(uint32_t x, uint32_t y);
  bool saveDebugView(DebugView view, const std::filesystem::path &path);
  // The wind now at a world position, m/s: what the plants there feel.
  Vec3 windAt(Vec3 position) const;
  // Air set moving by anything but the weather, until the next call; at most
  // kMaxWindSources, the rest are left out.
  void setWindSources(std::span<const WindSource> sources);
  // Names reported by pick (loadGltf sets the glTF names).
  void setMaterialName(MaterialId material, std::string name);
  // Render size of the frames (the debug targets', pick's pixels).
  uint32_t renderWidth() const;
  uint32_t renderHeight() const;

  // Vulkan validation errors reported so far (Debug builds only).
  uint32_t validationErrorCount() const;

private:
  void takeHeights(const Heightfield &field); // the land's, for the GPU (renderer_terrain.cpp)
  // What stands on the land, for the traced scene (renderer_stands.cpp).
  void makeStands(const Land &land, std::shared_ptr<const Forest> forest);
  // The core's TAA backend creates its images through Impl.
  friend class TaaUpscaler;
  friend struct LandStream;
  friend struct SceneRecords;
  friend struct StandTable;
  friend struct LandTrees;
  friend struct TreePieces;
  friend struct LandHorizon;
  friend struct LandStands; // renderer_land.cpp
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// The land near the eye, made as it is needed (renderer_land.cpp); path tracing only.
struct LandSettings {
  bool on = true;
  bool grey = false; // the terrain in plain grey, to judge its shape
  bool wait = false; // each frame waits until all of it is there: for pictures
  bool check = false; // compares what the GPU makes with the CPU's, and says so at the end
  float budgetMs = 1.0f; // of the GPU, a frame
  float leafPixels = 1.0f; // blades and leaves thinner than so many have the light of their whole tuft; 0: each its own
  bool relief = true; // what is seen and what lies in shadow is as fine as the texels, not as the triangles
  bool stands = true; // the stones and plants on it
  bool trees = true;  // the forest
  float treesPixels = 1.0f; // so many of the picture's a tree has to be large, or it isn't there
  int treesBounce = 1;       // the finest level of a tree that bounced light meets. Clumps cover as much from outside, but light leaks through them from within: the darkest places under trees were 1.5 to 2 times too light
  bool horizon = true;      // what the land hides of the forest is left out
  float treesNear = 14.0f;    // nearer than this a bough is drawn with all its needles or leaves, m; further off its branches are small pictures of themselves
  float treesWind = 1.0f;    // times what the wind does to trees; 0: they stand still
  float treesPieces = 28.0f; // nearer than this a tree is drawn bough by bough, m
  float standsMs = 2.5f;   // of the GPU, a frame, for putting them into the traced scene; 0: whatever it takes
  float standsSeen = 1.0f; // how far they are there and not painted, times as far as they are a few pixels large
  uint32_t memoryMb = 0; // of the GPU; 0: three eighths of what it has, if so much is free
  float coarser = 1.0f;  // all of it so many times coarser: to hold one level against the next
  bool operator==(const LandSettings &) const = default;
};
struct LandStats {
  uint32_t tiles = 0, waiting = 0; // drawn; still missing
  uint64_t triangles = 0, made = 0;
  uint32_t stands = 0;  // stones and plants around the eye
  float seen = 1.0f;    // how far they are there, times as far as they are a few pixels large
  float worst = 0.0f;   // how many times too coarse the worst of what is in view is
  uint32_t bare = 0;    // squares in view that nothing covers yet
  std::array<float, 3> filled{}; // the memory for texels, triangles and structures
  float coarser = 1.0f; // what the memory's limit makes of everything's fineness
  float usedMb = 0.0f;
  float cpuMs = 0.0f; // of the frame's thread
  bool settled = false;
  float settledMs = 0.0f; // how long it last took
};

// What the settings registry edits on the renderer: every value here is a
// registered setting (control/renderer_settings.cpp), and the drift test
// (tests/settings_test.cpp) fails when a field has no registry entry. The
// migration moves the remaining setters' values in here one by one
// (docs/designs/settings-and-commands.md).
struct RendererSettings {
  // Registered field by field; the fields not registered yet still come
  // from --effects, the grade file and the G panel.
  Effects effects;
  uint32_t pathBounces = 4;  // surfaces a path visits
  uint32_t pathSamples = 1;  // paths per render pixel and frame
  float pathCap = 16.0f;     // exposed luminance; 0: none
  float pathMotionSharpness = -0.45f, pathSharpness = 0.0f; // moving and at rest, less than 0: softer: tonemap.frag
  bool pathMemory = true;    // paths end at the second surface where its light is known
  bool plantsMove = true; // in the wind
  bool jitter = true;     // each frame looks through other points of a pixel
  float plantWind = 1.0f; // times the weather's wind speed
  LandSettings land;
  Exposure exposure;
  Eye eye;
  Screen screen;
  CloudSettings cloudSettings;

  bool operator==(const RendererSettings &) const = default;
};

} // namespace meridian
