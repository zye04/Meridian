#pragma once

#include <meridian/core/camera.h>
#include <meridian/debug/debug_view.h>
#include <meridian/renderer/shader_reload.h>
#include <meridian/post/grade.h>
#include <meridian/math/mat4.h>
#include <meridian/math/quat.h>
#include <meridian/geometry/mesh.h>
#include <meridian/sky/cloud_cover.h>
#include <meridian/sky/cloud_volume.h>
#include <meridian/sky/night.h>
#include <meridian/sky/wind_field.h>
#include <meridian/terrain/land.h>
#include <meridian/geometry/texture.h>
#include <meridian/post/upscaler.h>
#include <meridian/voxels/voxel_shape.h>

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
struct MovingParts;
struct Prototype;
struct PlacementLayer;
struct GeoChannels;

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

// How a material's alpha (base color alpha) is used, as in glTF.
enum class ShadowMode { Raster, Rt };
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

// One ground texture set, projected in world space.
struct TerrainLayer {
  TextureId baseColor;
  TextureId normal;
  TextureId arm; // ambient occlusion, roughness, metalness
  TextureId height;
  float tileSize = 2.0f; // meters per texture repeat
  // Meters the height map's 0..1 range spans, for parallax; 0 = none.
  float heightScale = 0.0f;
  // How much of the AO map applies, as glTF's occlusion strength: lower it
  // where the base color already carries the cavities' darkness.
  float occlusionStrength = 1.0f;
  // Multiplies the base color: matches the layer's mean color to its
  // neighbours' without touching its detail or contrast.
  float albedoScale[3] = {1.0f, 1.0f, 1.0f};
};

// A sward of plant clumps over the ground where its placement layer grows
// (TerrainMaterial::swardLayerId), shaded where the plants themselves are no
// longer drawn: the ground takes the sward's colour in proportion to the
// layer's density and its thinning with distance, lit as a canopy whose
// clump tops take more of the sun and sky than the gaps between them,
// `depth` deeper under the blades (surface.glsl applySward). The clumps
// move light around and keep the mean. Off while depth is 0.
struct Sward {
  // Linear albedo the sward shows from afar. The canopy light is for dark
  // canopies (real swards, ~0.01-0.05): its reflectance reaches up to
  // ~3.4x the colour, more than it receives above ~0.3.
  Vec3 color{0.0f, 0.0f, 0.0f};
  float clumpSize = 0.0f; // m, the clumps' width
  float depth = 0.0f;     // m, the clumps' height above the gaps
  // Light lost per meter down through the blades (Beer-Lambert): leaf
  // area index x 0.5 (randomly oriented leaves) / depth.
  float extinction = 0.0f;
  // The fraction of the light a blade scatters that it lets through
  // (KHR_materials_diffuse_transmission's factor), for the sward's phase
  // function.
  float transmission = 0.0f;
  // Meters out to which the plants are drawn at full density, thinning as
  // (fullDistance / d)^2 beyond (PlacementLayer::streamFullDensity): the
  // sward takes over the ground's look in the same proportion, so the ground
  // between near blades isn't shaded as a sward a second time.
  float fullDistance = 0.0f;
  // Clumps per m^2 at the layer's full density (1 / footprint^2): with the
  // clump width this gives the ground the sward covers, 1 - exp(-density x
  // clumps x clump area) (clumps placed at random overlap, Poisson).
  float clumpsPerArea = 0.0f;
};

// The ground turns to rock as the terrain normal's y falls from
// kRockNormalY[1] (48 degrees) to kRockNormalY[0] (58 degrees): rock only
// on cliffs (5% of the Napf is steeper than 48 degrees at 2 m, 1% than 58).
// Placement rules that follow rock (boulders) use the same values.
constexpr float kRockNormalY[2] = {0.530f, 0.669f};

// Where each terrain layer goes (mesh.frag, terrainSurface): meadow grass
// on open ground; clover in damp flat hollows; mud in valley bottoms; worn
// soil on ridges and the slopes below rock; forest path at forest edges and
// forest floor inside (the forest layer's density); gravel in channels; scree at the
// foot of rock; rock on cliffs. Flat ground above the snow line is snow.
enum class GiMode { Off, Probes, Hybrid };

// Off keeps the triangles in every view, cascades included.
enum class VoxelLod { Off, On };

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

enum class CaptureSource { Display, DiffuseAlbedo, Motion, SpecularAlbedo, NormalRoughness, SunLight, Depth };
constexpr size_t kAttachmentCaptures = 6;

enum class TerrainRole { Grass, Clover, Mud, Soil, ForestPath, ForestFloor, Gravel, Scree, Rock, Count };
constexpr int kMaxTerrainLayers = 16;

struct TerrainMaterial {
  // Variants per role, at least one each, kMaxTerrainLayers in all; a
  // large-scale noise picks one per region. Rock is triplanar, the rest
  // hex-tiled top-down projections.
  std::array<std::vector<TerrainLayer>, static_cast<size_t>(TerrainRole::Count)> layers;
  // The placement layer (PlacementLayer::id) whose density the forest path
  // and floor follow, so floor and trees agree; 0 = no forest floor.
  uint32_t forestLayerId = 0;
  // The path and floor only under closed canopy (forest density from 0.4),
  // so lone and edge trees stand in the meadow's grass; false = the path
  // starts at the first trees.
  bool forestFloorClosedOnly = false;
  // The placement layer (PlacementLayer::id) that forms the sward; 0 = none.
  uint32_t swardLayerId = 0;
  // Meters above sea level; snow fades in over the 40 m above it.
  float snowLine = 4000.0f;
  Sward sward;
  // 0..1: how strongly the sward's colour varies in 8-25 m patches, lusher
  // in hollows and drier on convex ground (a meadow's uneven growth); 0 = one
  // colour.
  float swardMottle = 0.0f;
  // 0..1 (in quarters on the GPU): the grain of grass tufts in the sward,
  // light and shade at 0.5-4 m, each scale fading out as it nears pixel
  // size, so the meadow keeps a grass texture far past any drawn blades.
  float swardGrain = 0.0f;
  // The sward's colour (Sward::color) holds from swardFarDistance out; nearer
  // than a quarter of it the colour is Sward::color x swardNearScale (each
  // 0..2), ramping between by view distance: a far meadow tinted for the air
  // keeps its near colour for the walker. swardFarDistance 0 = one colour.
  Vec3 swardNearScale{1.0f, 1.0f, 1.0f};
  float swardFarDistance = 0.0f;
};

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
  Vec3 groundAlbedo = {0.3f, 0.3f, 0.3f};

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
  int kinds = 3;
  float change = 300.0f;

  bool operator==(const CloudSettings &) const = default;
};

// Live toggles for the effects whose look is subtle, for A/B in the grading
// panel. The defaults are the normal rendering.
struct Effects {
  bool parallax = true;           // terrain parallax occlusion mapping
  float parallaxDepth = 1.0f;     // multiplier on each layer's physical depth, 0..4
  bool parallaxSelfShadow = true; // the sun's shadow inside the parallax relief
  bool terrainDetail = false;     // procedural relief on the two finest terrain levels (A/B)
  bool sward = true;              // the terrain's sward (TerrainMaterial::sward)
  bool swardCanopy = true;        // the sward's view-dependent canopy light (off = Lambert)
  bool microShadows = true;
  float microShadowStrength = 1.0f; // 0..1
  bool contactShadows = true;       // off skips the pass
  float contactLength = 1.0f;       // multiplier on the ray length, 0..3
  bool bloom = true;                // off skips the pass
  float cloudOutline = 0.0f;        // cloud silhouette and lobe sharpening, 0 = off, 0..3
  bool cloudFootprint = false;      // cloud march jitter over the whole texel, detail noise mip by its footprint
  float cloudBaseLight = 0.0f;      // light deep inside clouds and at their bases, 0 = off, 0..2
  float cloudCirrusBreakup = 0.0f;  // cirrus streaks bent, turned and cut into fibres, 0 = off, 0..1
  float cloudFlatBase = 0.0f;
  float cloudCirrusVeil = 0.0f;     // cirrus as a faint soft veil: wider, softer, bent streaks, half as opaque, 0..1       // level, smooth cumulus bases, billows on tops and sides, 0..1
  bool cloudSunMarch = false;       // clouds' sun march leaves the layer at its real top before the shadow map: no lobe outlines on undersides
  float cloudForwardDiffuse = 0.0f; // forward-biased diffuse light in clouds: edges toward the sun grade into the body, 0..1
  int cloudCells = 0;               // weather cells 4096 m / 2^N (N 0..3): more, smaller clouds
  // How much of the clouds' sun shadow surfaces, GI and the sky irradiance
  // take, 0..1 (Unreal's cloud shadow on surface strength; the clouds' own
  // self-shadow keeps all of it).
  float cloudShadowStrength = 1.0f;
  // Scales the distance surfaces read the aerial perspective at, 0..4
  // (Unreal's aerial perspective view distance scale): below 1 less haze
  // between the camera and the ground, the sky unchanged; 0 = none.
  float aerialDistanceScale = 1.0f;
  float cutoutMipBias = 1.0f;       // extra mip bias of the alpha cut-out test, -2..2
  // Clumping index on the GI's paths through the far-field canopy: 0 = measured
  // from the loaded trees' far-field bakes (farClumpingIndex), else 0.3..1
  // (1 = the uniform medium).
  float giCanopyClumping = 0.0f;
  bool forestPatches = true; // where baked (setForestPatches): draw patches; off = the trees (A/B)
  bool stableTaa = true; // TAA: Catmull-Rom history, 3x3 reconstruction, no motion sharpen; off = sharper, less stable
  bool shadeLight = false; // Renderer::setShadeLight, per view for A/B
  // Voxel leaves turn matte with distance (roughness 0.85, a fifth of the
  // specular), fully by the forest patch switch: the far forest's sheen.
  bool farMatte = false;
  // GI probes' ground hits that the ground cache does not hold take the sky
  // through the canopy above them, not the open sky (gi_probes.comp).
  bool groundCanopy = false;
  // > 0: the exposure lets highlights (sky gaps, sunflecks) over white cover
  // up to 15 % of the frame before they hold it down, not 5 %, and lifts
  // shade up to 3 + exposureShade EV over open light (exposure.comp).
  float exposureShade = 0.0f;
  bool grass = true;       // the ground-cover generator's blades when on (setGrass), for A/B
  // Voxel bricks tested against the depth pyramid (voxel_bricks.comp): phase
  // 0 against last frame's, its rejects retested in phase 1 against this
  // frame's, so no brick this frame shows is lost.
  bool voxelBrickHiz = false;

  bool operator==(const Effects &) const = default;
};

// GPU time of one named frame pass.
struct PassTime {
  const char *name;
  float ms;
};

// Entries the culling passes dropped because a list was full, per list.
struct CullDrops {
  uint32_t chunks = 0;
  uint32_t workItems = 0;
  uint32_t clusters = 0;
  uint32_t terrainNodes = 0;
  uint32_t traversalNodes = 0;
};

// The most entries a view's cull lists held in one frame (main view or any
// sun shadow cascade), each list's largest phase, queue or bucket: equal to
// the need while nothing drops, a lower bound once something does.
struct CullNeed {
  uint32_t chunks = 0;
  uint32_t workItems = 0;
  uint32_t traversalNodes = 0;
  uint32_t drawnClusters = 0;
  uint32_t voxelClusters = 0;
  uint32_t voxelQuads = 0;
  // Main view only (terrain_select.comp; the late pass's retest list).
  uint32_t terrainNodes = 0;
  uint32_t retestClusters = 0;
  uint32_t dropped = 0;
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
  // are built once (same fallbacks as setAntiAliasing).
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
  // lies on it and stands on it, which only path tracing shows. Replaces any land before. The
  // renderer keeps hold of it and reads it; nobody may change it.
  // The older raster path draws the heights with continuous LOD (CDLOD), chosen on the GPU each
  // frame, shaded with the TerrainMaterial, or procedural colours until one is set.
  void setLand(std::shared_ptr<const Land> land);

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
  void setTerrainMaterial(const TerrainMaterial &material);

  // Places the layers' prototypes over the terrain (call after setLand)
  // on the GPU, deterministically: placement.h's evaluatePoint is the CPU
  // reference. The result replaces any earlier placement. Prototype indices
  // in the layers index `prototypes`. patternCache: a directory for the
  // layers' dither patterns (placement.h, cachedDitherPattern); empty = none.
  // The heightfield's geo channels (terrain_channels.h; geoMatches), for placement rules
  // that read them: call after setLand and before setPlacement.
  void setGeoChannels(const GeoChannels &geo);
  void setPlacement(std::span<const Prototype> prototypes,
                    std::span<const PlacementLayer> layers, uint32_t seed,
                    const std::filesystem::path &patternCache = {});
  uint32_t placedInstanceCount() const;
  // Streamed placement (PlacementLayer::streamFullDensity): its layers,
  // window (cells per side), ring size (instances) and the instances live
  // in all slots. Reads the slot records back; for captures, not per frame.
  struct StreamStats {
    uint32_t layers = 0, window = 0, ringInstances = 0, live = 0;
  };
  StreamStats streamStats() const;

  // Copies the mesh into GPU-only memory. The data can be freed afterwards.
  MeshId uploadMesh(const MeshData &mesh, MaterialId material);

  // Places a mesh in the world. Instances persist and live on the GPU, which
  // culls them and builds the draw lists itself each frame.
  InstanceId addInstance(MeshId mesh, const Mat4 &transform);
  uint32_t instanceCount() const;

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

  // Opaque and alpha-masked instances drawn in a recent frame (blended
  // instances are drawn from the CPU and not counted).
  uint32_t drawnInstanceCount() const;
  // Clusters and triangles of those instances drawn in a recent frame.
  uint32_t drawnClusterCount() const;
  uint32_t drawnTriangleCount() const;
  // Terrain quadtree nodes drawn in a recent frame (2048 triangles each).
  uint32_t drawnTerrainNodeCount() const;
  // Chunks, work items, clusters, terrain nodes, BVH traversal nodes and
  // voxel list entries the culling passes dropped because a list was full,
  // the most in any frame of the run, main view and sun shadow cascades
  // (nonzero means geometry or shadow is missing).
  uint32_t droppedCullEntryCount() const;
  CullDrops droppedCullEntries() const;
  // The cull lists' need over the run: the main view's, and the largest of
  // the sun shadow cascades'.
  CullNeed cullNeed(bool cascades) const;
  // The same for one sun shadow cascade (0 nearest).
  CullNeed cascadeCullNeed(uint32_t cascade) const;
  // Waits for the frames still in flight and reads their counters, so the
  // statistics above cover every frame drawn (call before reporting).
  void drainStatistics();
  // Starts the run's most-in-a-frame statistics (drops, need, cascade
  // renders) over; call after drainStatistics.
  void resetStatistics();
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
  // Placement cells found visible in a recent frame.
  uint32_t drawnCellCount() const;
  // Far cells drawn as voxels in a recent frame.
  uint32_t drawnFarCellCount() const;
  // Trees drawn as prototype voxels in a recent frame (both phases).
  uint32_t drawnVoxelTreeCount() const;
  // Their bricks and voxels drawn (both phases).
  uint32_t drawnVoxelBrickCount() const;
  // Effects::voxelBrickHiz: the brick batches phase 0 recorded for the
  // retest (last frame read back), and the most bricks in a frame since
  // resetStatistics that found the record list full (drawn in phase 0).
  uint32_t retestedBrickBatchCount() const;
  uint32_t droppedBrickRetestCount() const;
  uint32_t drawnVoxelQuadCount() const;
  // Their screen area in pixels, that over the render's pixels (depth
  // complexity), and how many cover under one pixel.
  double drawnVoxelQuadArea() const;
  double drawnVoxelQuadComplexity() const;
  uint32_t drawnSubpixelVoxelQuads() const;
  // Cluster group BVH nodes the traversal visited in a recent frame.
  uint32_t visitedBvhNodeCount() const;

  // Level of detail: the largest simplification error allowed on screen, in
  // pixels (default 1; 0 draws full detail).
  void setLodErrorPixels(float pixels);

  // Raster (default): the sun's shadows come from cached cascaded shadow
  // maps of the placed and hand-placed geometry; Rt traces them in the TLAS
  // (for A/B comparisons).
  void setShadowMode(ShadowMode mode);
  // Builds the TLAS and every BLAS, which ShadowMode::Rt and the reference
  // path tracer trace (default off: the raster path traces nothing, and at a
  // full forest they hold ~1.9 GB). Call before addInstance and setPlacement.
  void setRayTracing(bool enabled);
  // Reference path tracer: from the next draw on, every frame adds one path
  // traced sample per pixel to an accumulation that replaces the upscaler's
  // output (so captures save it); exposure stops adapting and bloom is
  // skipped. Clears any earlier accumulation.
  void beginReference(ReferenceMode mode);
  uint32_t referenceSamples() const;
  // Median over 16x16-pixel tiles of the relative standard error of the
  // tile's mean luminance (waits for the GPU).
  double referenceNoise();
  // Whole cascade renders so far (a frame can render several).
  uint32_t sunShadowRenderCount() const;
  // Strips rendered by scrolling cascades so far (--shadow-scroll).
  uint32_t sunShadowStripCount() const;
  // Re-render every cascade every frame (measures the cascades' cost and
  // list need; normally they re-render only when the camera or sun moves).
  void setShadowRefresh(bool refresh);
  // Moving cascades keep their texels shifted by whole texels and render only
  // the strip that enters, instead of the whole map (off by default).
  void setShadowScroll(bool scroll);
  // Sun cascades every 2x in radius (9, 20 .. 5120 m) instead of every 4x
  // (5): half the texel in every second octave and 2x steps between
  // cascades instead of 4x (spec 2026-12-02-cascade-ladder-design.md).
  // Off by default; on adds four 2048^2 maps (64 MiB). Meant with
  // setShadowScroll(true): without it a re-render covers 9 maps.
  void setCascadeLadder(bool ladder);
  // The slowest sun shadows pass over the run, in ms.
  float sunShadowMaxMs() const;

  // On by default; off draws everything in the view frustum (for A/B
  // comparisons).
  void setOcclusionCulling(bool enabled);

  // On by default: sun shadow rays from receivers beyond 4 km see distant
  // forests as the far field's voxels; off traces every tree in the TLAS
  // (for A/B comparisons). Needs a far field (setPlacement).
  void setVoxelFarShadows(bool enabled);

  // Off by default. On, setPlacement also bakes forest patches
  // (forest_patch.h): each cell's trees as 4 m voxel clusters on the world
  // lattice, drawn instead of the trees where a 4 m voxel projects under the
  // voxel LOD threshold. Call before setPlacement.
  void setForestPatches(bool enabled);

  // Global illumination (docs/history/designs/2026-11-20-gi-design.md):
  // Off by default; Probes lights ambient from the terrain-following probe
  // clipmap traced against the heightfield and the far field.
  void setGiMode(GiMode mode);
  // Fresh GI probes (columns the camera's move scrolled in) a frame may
  // trace on top of its periodic share; past it the share waits for the
  // next frame within the budget, and past twice it the fresh probes are
  // traced with half the rays. 0, the default: no budget.
  void setGiFreshBudget(uint32_t probes);
  // Frames over the fresh budget since the launch or the last cut(), and of
  // those the ones past twice it (traced on the half-ray pipeline).
  uint32_t giOverBudgetFrames() const;
  uint32_t giHalfRayFrames() const;
  // On by default: the voxel levels of the meshes' cluster DAGs replace their
  // triangles where the LOD cut picks them; off keeps the triangles at every
  // distance (an A/B: what the voxels stand in for).
  void setVoxelLod(VoxelLod mode);
  // Off by default (until it is the only path): cluster lists draw depth and
  // a visibility id (scene attachment 7), shaded once per pixel by a
  // fullscreen resolve. Recreates the targets and scene pipelines when it
  // changes, which resets temporal history: call before the first frame.
  void setVisibilityBuffer(bool on);
  // See RendererSettings::pathTracing. Recreates the targets.
  void setPathTracing(bool on);
  // The resolve's pixels on every 16th frame since the targets were made or
  // the last reset, and how many needed their barycentrics clamped by more
  // than 1e-3 (the rasterizer and the resolve disagreeing on a triangle).
  // Zero when off. 32-bit: a 2560x1440 view wraps after ~18k frames.
  struct VisibilityResolveStats {
    uint32_t resolvedPixels = 0;
    uint32_t clampedPixels = 0;
  };
  VisibilityResolveStats visibilityResolveStats() const;
  // Zeroes the counters (waits for the device): a capture view's own figures.
  void resetVisibilityResolveStats();
  // With voxel LOD on, the main view keeps the triangles of instances whose
  // origin is within this many meters of the camera (0, the default: voxels
  // wherever the LOD cut picks them); the cascades keep their voxel casters.
  void setVoxelNear(float meters);
  // The main view's voxel coverage rule (voxel_shape.h; AreaPixelPhase by
  // default, Hash for A/B); the cascades keep the hash.
  void setVoxelCoverage(VoxelCoverage rule);
  // Specular antialiasing for foliage (on by default, off for A/B):
  // leaves widen their specular lobe by the normal variation inside a pixel
  // (triangles: the shading normal's screen derivatives; voxels: the
  // neighbouring voxels' lobe axes a pixel spans), so sub-pixel glints don't
  // sparkle. Neighbours (visibility buffer only; elsewhere as On) also
  // widens it on each axis whose pixel-quad partner is another triangle or
  // a voxel: the normal change between leaves, which one triangle's
  // derivatives never see.
  enum class FoliageSpecularAa : uint32_t { Off, On, Neighbours };
  void setFoliageSpecularAa(FoliageSpecularAa mode);
  // Crown fill (on by default, off for A/B): sun light scattered between a
  // crown's leaves, strongest next to the sunlit surface (lighting.glsl
  // addCrownFill); leaf voxels only, weighted by the cascades' footprint.
  enum class CrownFill : uint32_t { Off, On };
  void setCrownFill(CrownFill mode);
  // The sharp sky in the ambient reflection: Mix (the default) blends it
  // with the probes' rough irradiance by alpha, so a surface of perceptual
  // roughness 0.6 still mirrors 64 % sharp sky; Filtered keeps the sharp
  // sky only below roughness 0.4 (fading over 0.3-0.4, Unreal's reflection
  // roughness cut-off), rougher surfaces reflect the filtered irradiance.
  // Horizon (alone or with Filtered) also occludes the ambient reflection
  // where a normal map tilts R below the mesh's own normal (bark crack
  // walls mirroring the sky): Filament's horizon specular occlusion.
  enum class SkyReflection : uint32_t { Mix, Filtered, Horizon, FilteredHorizon };
  void setSkyReflection(SkyReflection mode);
  // Foliage (materials with diffuse transmission, and the leaf voxels)
  // shades with at least this perceptual roughness (0, the default: the
  // texture's). Scanned leaf atlases can carry roughness far below measured
  // leaves (adaxial beech: Beckmann slope ~0.35, perceptual ~0.6), which
  // turns sunlit leaves into white glints.
  void setFoliageRoughnessFloor(float perceptualRoughness);
  // Leaf voxels' sun self-shadow (0 = off): the sun scaled by
  // exp(-strength x the model's optical depth toward it), weighted in where
  // the cascades stop resolving a crown (as the crown fill).
  void setVoxelSelfShadow(float strength);
  // The share of each sun cascade's radius (0.15 default, at most 0.75)
  // over which it cross-fades into the next, coarser one. Each cascade's
  // filter is 4x wider in meters than the one inside it, so a narrow band
  // is a visible step from soft to sharp shadows on approach; a wide band
  // spreads it over the outer part of the cascade.
  void setCascadeBlend(float fraction);
  // Main view only (0 = off): voxel levels give way at 1 pixel per voxel
  // edge within this many meters of the camera, rising to kVoxelPixels at
  // twice it (common.glsl voxelPixelsAt), so near trees switch from
  // triangles to their finest voxels instead of voxels twice as coarse.
  void setVoxelFine(float meters);
  // Leaf voxels' canopy term (cooked by default): Crown takes the crown
  // ellipsoid's sky visibility, as the triangle leaves do, near the
  // triangle/voxel switch, fading to the cooked depths by ~270 m.
  enum class VoxelLeafAmbient : uint32_t { Cooked, Crown };
  void setVoxelLeafAmbient(VoxelLeafAmbient mode);
  // Shade light (off by default; docs/reference/cli.md --shade-light): the
  // light the shaded side is missing, OR'd with Effects::shadeLight.
  void setShadeLight(bool on);
  // The ground-cover generator (off by default; docs/reference/cli.md
  // --grass): curved grass blades generated on the GPU around the camera
  // wherever the sward grows, no placement or instance ids.
  struct Grass {
    bool enabled = false;
    // The blades' linear base colour near the camera and from 60 m out (the
    // sward's colour is the mat's, darker).
    Vec3 albedo{0.2f, 0.35f, 0.06f};
    Vec3 farAlbedo{0.2f, 0.35f, 0.06f};
  };
  void setGrass(const Grass &grass);
  // Leaf light (on by default, off for A/B): leaves keep the sun highlight
  // and the ambient specular on the face seen as adaxial only (measured
  // leaves: the abaxial face is diffuse), and where the crown hides the sky
  // a leaf sees its neighbouring leaves (single scattering of the ambient)
  // instead of the crown occluding it; triangle leaves and leaf voxels alike.
  // With GI on, GiWeighted (the game's default) puts that canopy term only on
  // the share the probes leave to the fallback, so the crown counts once; On
  // (A/B) applies it at full weight on top of the probes, which already trace
  // the canopy.
  enum class LeafLight : uint32_t { Off, On, GiWeighted };
  void setLeafLight(LeafLight mode);

  // The colour grade, baked with the display transform into a 3D LUT on the
  // next frame. Identity by default.
  void setGrade(const Grade &grade);

  void setBloom(const Bloom &bloom);
  void setEffects(const Effects &effects);

  // The settings registry's view of the renderer (control/settings.h,
  // control/renderer_settings.h): applies the fields that differ from the
  // ones in effect, through the setters below and above. Rebuild-phase
  // fields (the visibility buffer) wait for the GPU, so call it between
  // frames. Load-phase fields (forest patches) only matter before
  // setPlacement.
  void setSettings(const RendererSettings &settings);
  // The values in effect (setEffects clamps some fields, so they can differ
  // from the ones asked for).
  RendererSettings settings() const;

  // Recreates the render-sized images and the upscaler and resets the
  // temporal history. DLSS falls back to TAA when the provider doesn't
  // support the settings; it picks its own render size, TAA renders at
  // renderScale (0 < scale <= 1) of the display. antiAliasing() returns the
  // settings in effect.
  void setAntiAliasing(const AaSettings &settings);
  AaSettings antiAliasing() const;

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
  // Solo/hide (debug_view.h); on, it needs the debug targets like a view.
  void setDebugFilter(const DebugFilter &filter);
  DebugFilter debugFilter() const;
  // Wait for the GPU, then: what render pixel (x, y) of the last frame shows
  // (needs the debug targets during that frame), or a view of that frame
  // saved as a display-sized PNG.
  std::optional<PixelPick> pick(uint32_t x, uint32_t y);
  bool saveDebugView(DebugView view, const std::filesystem::path &path);
  // The meshes of one plant and how it moves in the wind (loadGltf calls
  // it). Prototypes made of these meshes sway in the ray tracing structures.
  // `data`: what the meshes were uploaded from; `foliage`: which are leaves.
  void setMovingParts(std::span<const MeshId> meshes, std::span<const MeshData> data,
                      std::span<const uint8_t> foliage,
                      const MovingParts &parts);
  // The wind now at a world position, m/s: what the plants there feel.
  Vec3 windAt(Vec3 position) const;
  // Air set moving by anything but the weather, until the next call; at most
  // kMaxWindSources, the rest are left out.
  void setWindSources(std::span<const WindSource> sources);
  // Names reported by pick (loadGltf sets the glTF names).
  void setMeshName(MeshId mesh, std::string name);
  void setMaterialName(MaterialId material, std::string name);
  // Render size of the frames (the debug targets', pick's pixels).
  uint32_t renderWidth() const;
  uint32_t renderHeight() const;

  // Vulkan validation errors reported so far (Debug builds only).
  uint32_t validationErrorCount() const;

private:
  void takeHeights(const Heightfield &field); // the land's, for the GPU (renderer_terrain.cpp)
  // What stands on the land, for the traced scene (renderer_stands.cpp).
  void makeStands(const Land &land);
  // setPlacement's forest patch bake and upload (renderer_far_forest.cpp).
  void buildForestPatches(std::span<const Prototype> prototypes,
                          std::span<const PlacementLayer> layers,
                          const std::vector<uint32_t> &offsets,
                          const std::filesystem::path &cacheDir);
  // The core's TAA backend creates its images through Impl.
  friend class TaaUpscaler;
  friend struct LandStream;
  friend struct SceneRecords;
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
// (docs/history/designs/2026-12-21-settings-and-commands-design.md).
struct RendererSettings {
  // Registered field by field; the fields not registered yet still come
  // from --effects, the grade file and the G panel.
  Effects effects;
  float cascadeBlend = 0.15f;
  Renderer::SkyReflection skyReflection = Renderer::SkyReflection::Mix;
  bool visibilityBuffer = false;
  bool forestPatches = false;
  // The path tracer in place of the raster scene passes, denoised by Ray
  // Reconstruction, which it turns on. Needs setRayTracing(true).
  bool pathTracing = false;
  uint32_t pathBounces = 4;  // surfaces a path visits
  uint32_t pathSamples = 1;  // paths per render pixel and frame
  float pathCap = 16.0f;     // exposed luminance; 0: none
  float pathMotionSharpness = 0.5f, pathSharpness = 0.0f; // moving and at rest: tonemap.frag
  bool pathMemory = true;    // paths end at the second surface where its light is known
  // Plants move in the wind (path tracing only): part by part within
  // plantReach meters, beyond it as a whole.
  bool plantsMove = true;
  float plantReach = 60.0f;
  float plantWind = 1.0f; // times the weather's wind speed
  LandSettings land;
  Exposure exposure;
  CloudSettings cloudSettings;

  bool operator==(const RendererSettings &) const = default;
};

} // namespace meridian
