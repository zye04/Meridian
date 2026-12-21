#include "nr_panel.h"
#include "overlay.h"
#include "perf_overlay.h"
#include "report.h"

#include <fstream>
#include <numbers>

#include <imgui.h>

#include <meridian/core/camera_route.h>
#include <meridian/geometry/model.h>
#include <meridian/placement/placement.h>
#include "geo_channels.h"
#include <meridian/renderer/renderer.h>
#include <meridian/lighting/shadow_cascades.h>
#include <meridian/terrain/terrain.h>
#include <meridian/geometry/texture.h>
#include <meridian/sky/weather.h>
#include <meridian/core/window.h>
#include <meridian/control/inspector.h>
#include <meridian/control/json_io.h>
#include <meridian/control/renderer_settings.h>
#include <meridian/control/commands.h>
#include <meridian/editor/editor.h>
#include <meridian/editor/panels.h>
#ifdef MERIDIAN_HAS_DLSS
#include <meridian/dlss.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <ctime>
#include <map>
#include <span>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

constexpr float kMoveSpeed = 30.0f;
constexpr float kSprintMultiplier = 5.0f;
constexpr float kMouseSensitivity = 0.002f;
constexpr float kMaxPitch = 1.55f;
constexpr float kWalkSpeed = 1.4f;
// --voxel-crown-light on: the leaf voxels' sun self-shadow strength, judged on whole
// frames under --look clearings (decisions.md "Voxel crown light").
constexpr float kVoxelCrownLightSelfShadow = 0.5f;
constexpr float kWalkSprintSpeed = 5.0f;
constexpr float kEyeHeight = 1.7f;

// A starting look matched to the Chlorophyll Engine frames
// (assets/reference/chlorophyll, decisions.md "Starting grade from the tone
// match"): warmer white and a lower exposure deepen the shaded forest, the
// offset lifts the blacks as theirs are, the greens keep their hue (the light1
// leaves already sit near the reference) and the blues band takes the sky's
// blue out of the shade.
const meridian::Grade kStartingGrade{
    .temperatureKelvin = 7000.0f,
    .exposureEv = -0.8f,
    .offset = {0.010f, 0.010f, 0.010f},
    .contrast = 1.4f,
    .greens = {.hueShiftDegrees = 0.0f, .saturation = 1.2f},
    .blues = {.hueShiftDegrees = 0.0f, .saturation = 0.6f}};

// walkOn: the eye follows the ground at eye height, WASD stays horizontal.
void updateFlyCamera(meridian::Camera &camera, const meridian::Window &window,
                     float deltaSeconds, const meridian::Heightfield *walkOn,
                     float speedScale = 1.0f) {
  using meridian::Key;

  meridian::MouseDelta mouse = window.mouseDelta();
  camera.yaw += mouse.x * kMouseSensitivity;
  camera.pitch = std::clamp(camera.pitch - mouse.y * kMouseSensitivity,
                            -kMaxPitch, kMaxPitch);

  // Walking uses the yaw-only heading so pitch never shrinks the vector.
  const meridian::Vec3 forward =
      walkOn ? meridian::Vec3{std::sin(camera.yaw), 0.0f, -std::cos(camera.yaw)}
             : camera.forward();
  meridian::Vec3 move;
  if (window.isKeyDown(Key::W)) {
    move = move + forward;
  }
  if (window.isKeyDown(Key::S)) {
    move = move - forward;
  }
  if (window.isKeyDown(Key::D)) {
    move = move + camera.right();
  }
  if (window.isKeyDown(Key::A)) {
    move = move - camera.right();
  }
  if (!walkOn) {
    if (window.isKeyDown(Key::Space)) {
      move.y += 1.0f;
    }
    if (window.isKeyDown(Key::LeftControl)) {
      move.y -= 1.0f;
    }
  }
  if (meridian::length(move) > 0.0f) {
    const bool sprint = window.isKeyDown(Key::LeftShift);
    float speed = walkOn ? (sprint ? kWalkSprintSpeed : kWalkSpeed)
                         : (sprint ? kMoveSpeed * kSprintMultiplier : kMoveSpeed);
    camera.position =
        camera.position + meridian::normalize(move) * (speed * speedScale * deltaSeconds);
  }
  if (walkOn) {
    camera.position.y =
        walkOn->heightAt(camera.position.x, camera.position.z) + kEyeHeight;
  }
}

// The grass mat's base colour: the alpha-weighted mean linear RGB of its two
// scans as the renderer transcodes them (`meridian-cook --stats` on
// T_vlkhcbxia_4K_B-O.ktx2: 0.2127 0.2426 0.0762, T_qmBr2_4K_B-O.ktx2:
// 0.1571 0.1552 0.0571; averaged), and the tint it is placed with.
constexpr meridian::Vec3 kGrassMatAlbedo = {0.1849f, 0.1989f, 0.0667f};
constexpr meridian::Vec3 kGrassTint = {1.15f, 1.9f, 0.95f};
// --grass-tint: kGrassTint unless the command line replaces it (look A/B).
meridian::Vec3 gGrassTint = kGrassTint;
bool gGrassTintGiven = false;
// Without the ground cover the meadow is the sward alone, tinted toward the
// reference's mid olive (decisions.md, "Ground cover and rocks off by
// default"); warm1 of the meadow tint A/B.
constexpr meridian::Vec3 kSwardOnlyGrassTint = {1.6f, 2.0f, 0.75f};
// --sward-tint: multiplies the far meadow's colour (the sward and the grass
// ground under it) but not the blades (look A/B).
meridian::Vec3 gSwardTint = {1.0f, 1.0f, 1.0f};
// --forest-footprint: the forest layer's spacing at full density, m; 0 = the
// picks' own (PickedForest).
float gForestFootprint = 0.0f;
// --grass-trunk on: the meadow's grass and sward reach the trunks of lone and
// edge trees; the forest path and floor start under closed canopy.
bool gGrassTrunk = false;
// --grass-banks on: the sward's grass mat holds on slopes up to where the
// ground turns to rock (kRockNormalY), so cut banks and gully walls stay green.
bool gGrassBanks = false;
// The sward's colour over the tinted blades' albedo, per channel: the
// blades shade each other, so the mat is darker than its albedo, and the
// light that reaches the eye has scattered between green blades, so it is
// greener. Measured in-frame, blades at 15 m against the sward at 150 m with
// three sun directions and no haze (decisions.md, "Far ground matched to
// the blades").
constexpr meridian::Vec3 kGrassMatShade = {0.066f, 0.086f, 0.069f};

meridian::Vec3 grassMatColor() {
  return {gSwardTint.x * kGrassMatShade.x * gGrassTint.x * kGrassMatAlbedo.x,
          gSwardTint.y * kGrassMatShade.y * gGrassTint.y * kGrassMatAlbedo.y,
          gSwardTint.z * kGrassMatShade.z * gGrassTint.z * kGrassMatAlbedo.z};
}

// Loads one cooked ground texture set from assets/terrain/<id>/, its base
// color scaled from its mean (albedo.txt, linear RGB) 85% of the way to
// `target`, so neighbouring layers match and a hint of each one's own tint
// stays. Returns nothing (after saying which file) if any file is missing.
std::optional<meridian::TerrainLayer> loadTerrainLayer(meridian::Renderer &renderer,
                                                       const char *id, float tileSize,
                                                       float heightScale,
                                                       meridian::Vec3 target) {
  const auto directory = std::filesystem::path(MERIDIAN_ASSET_DIR) / "terrain" / id;
  const char *names[] = {"base_color.ktx2", "normal.ktx2", "arm.ktx2", "height.ktx2",
                         "albedo.txt"};
  for (const char *name : names) {
    const auto path = directory / name;
    if (!std::filesystem::exists(path)) {
      std::printf("Missing %s; terrain stays procedural (see "
                  "tools/fetch-sample-assets.sh)\n",
                  path.c_str());
      return std::nullopt;
    }
  }
  auto load = [&](const char *name, meridian::ColorSpace colorSpace) {
    return renderer.uploadTexture(
        meridian::loadKtx2(directory / (std::string(name) + ".ktx2"), colorSpace));
  };
  meridian::TerrainLayer layer;
  layer.baseColor = load("base_color", meridian::ColorSpace::Srgb);
  layer.normal = load("normal", meridian::ColorSpace::Linear);
  layer.arm = load("arm", meridian::ColorSpace::Linear);
  layer.height = load("height", meridian::ColorSpace::Linear);
  layer.tileSize = tileSize;
  layer.heightScale = heightScale;
  float mean[3] = {};
  if (FILE *file = std::fopen((directory / "albedo.txt").c_str(), "r")) {
    const int read = std::fscanf(file, "%f %f %f", &mean[0], &mean[1], &mean[2]);
    std::fclose(file);
    const float wanted[3] = {target.x, target.y, target.z};
    for (int c = 0; c < 3 && read == 3; ++c) {
      layer.albedoScale[c] = std::pow(wanted[c] / std::max(mean[c], 1e-3f), 0.85f);
    }
  }
  return layer;
}

// Loads a model from assets/, or says what's missing and returns nothing.
std::optional<meridian::Model> loadModel(meridian::Renderer &renderer,
                                         const char *relativePath) {
  const auto path = std::filesystem::path(MERIDIAN_ASSET_DIR) / relativePath;
  if (!std::filesystem::exists(path)) {
    std::printf("Missing %s; see tools/fetch-sample-assets.sh\n", relativePath);
    return std::nullopt;
  }
  return meridian::loadGltf(renderer, path);
}

void addModel(meridian::Renderer &renderer, const meridian::Model &model,
              const meridian::Mat4 &placement) {
  for (const meridian::DrawItem &item : model.drawItems) {
    renderer.addInstance(item.mesh, placement * item.transform);
  }
}

// Places models at random on the ground within `radius` of `center`, with a
// fixed seed so runs repeat. Returns how many were placed.
int scatterModels(meridian::Renderer &renderer, const meridian::Heightfield &terrain,
                  meridian::Vec3 center, float radius, int count, bool trees) {
  const char *ids[] = {"rock_moss_set_01", "rock_moss_set_02", "boulder_01",
                       "namaqualand_boulder_04", "tree_stump_01", "tree_stump_02",
                       "dead_tree_trunk_02", "dry_branches_medium_01", "pine_roots",
                       "fern_02", "nettle_plant", "shrub_02", "dandelion_01",
                       "fir_sapling", "pine_sapling_small", "island_tree_01"};
  std::vector<std::string> paths;
  for (const char *id : ids) {
    const std::string name = id;
    if (trees || (name != "fir_sapling" && name != "pine_sapling_small" &&
                  name != "island_tree_01")) {
      paths.push_back(name + "/" + name + "_2k.gltf");
    }
  }
  // Megascans Megaplants, imported by tools/fetch-sample-assets.sh.
  if (trees) {
    for (const char *tree : {"tree_european_beech_01_a", "tree_english_oak_forest_01_a",
                             "tree_norway_maple_01_a", "tree_european_beech_saplings_01_a",
                             "tree_rowan_sapling_a"}) {
      paths.push_back(std::string("source/megascans/") + tree + "/" + tree + ".gltf");
    }
  }
  std::vector<meridian::Model> models;
  for (const std::string &path : paths) {
    if (auto model = loadModel(renderer, path.c_str())) {
      models.push_back(std::move(*model));
    }
  }
  if (models.empty()) {
    return 0;
  }
  std::mt19937 rng(1);
  std::uniform_real_distribution<float> unit(0.0f, 1.0f);
  std::uniform_int_distribution<size_t> pick(0, models.size() - 1);
  uint32_t instances = renderer.instanceCount();
  for (int placed = 0; placed < count; ++placed) {
    const meridian::Model &model = models[pick(rng)];
    if (instances + model.drawItems.size() > meridian::kMaxInstances) {
      std::printf("Instance table full after %d scattered models\n", placed);
      return placed;
    }
    const float angle = 2.0f * 3.14159265f * unit(rng);
    const float distance = radius * std::sqrt(unit(rng));
    const float x = center.x + distance * std::cos(angle);
    const float z = center.z + distance * std::sin(angle);
    const float yaw = 2.0f * 3.14159265f * unit(rng);
    const float scale = 0.8f + 0.4f * unit(rng);
    // Sunk slightly so bases don't float where the ground curves.
    const float y = terrain.heightAt(x, z) - 0.05f;
    meridian::Mat4 placement = meridian::Mat4::identity();
    placement.m[0][0] = scale * std::cos(yaw);
    placement.m[0][2] = -scale * std::sin(yaw);
    placement.m[1][1] = scale;
    placement.m[2][0] = scale * std::sin(yaw);
    placement.m[2][2] = scale * std::cos(yaw);
    placement.m[3][0] = x;
    placement.m[3][1] = y;
    placement.m[3][2] = z;
    addModel(renderer, model, placement);
    instances += static_cast<uint32_t>(model.drawItems.size());
  }
  return count;
}

// Prototypes from a model in assets/: one with all its meshes, or one per
// draw item (rock sets: each rock on its own; their offsets are dropped).
std::vector<uint32_t> addPrototypes(meridian::Renderer &renderer,
                                    std::vector<meridian::Prototype> &prototypes,
                                    const std::string &path, bool perItem) {
  std::vector<uint32_t> added;
  const auto model = loadModel(renderer, path.c_str());
  if (!model) {
    return added;
  }
  for (const meridian::DrawItem &item : model->drawItems) {
    if (perItem || added.empty()) {
      added.push_back(static_cast<uint32_t>(prototypes.size()));
      prototypes.emplace_back();
    }
    prototypes.back().meshes.push_back(item.mesh);
  }
  return added;
}

// The grass mat's clumps: the mean glTF bounds of the 11 prototypes of
// wild_grass_vlkhcbxia and grass_clumps_qmbr2 (equal weight), placed at
// kGrassMatScale. The terrain's sward continues them past their draw range.
constexpr float kGrassMatClumpWidth = 0.47f;
constexpr float kGrassMatClumpHeight = 0.20f;
constexpr float kGrassMatScale[2] = {1.0f, 1.5f};
// Their KHR_materials_diffuse_transmission factors (0.050, 0.071), averaged.
constexpr float kGrassMatTransmission = 0.06f;
// Drawn at full density to this distance (m), thinning beyond.
constexpr float kGrassMatFullDensity = 30.0f;
constexpr uint32_t kGrassMatLayerId = 8;
constexpr float kGrassMatFootprint = 0.1414f; // m between clumps at full density
// Leaf area index of a closed temperate meadow (one-sided leaf area per
// ground area; measured 2-5, e.g. Asner et al. 2003, "Global synthesis of
// leaf area index observations", grasslands mean 2.5 +- 1.4).
constexpr float kMeadowLeafAreaIndex = 2.5f;

meridian::Sward grassMatSward() {
  const float scale = 0.5f * (kGrassMatScale[0] + kGrassMatScale[1]);
  const float depth = kGrassMatClumpHeight * scale;
  // Randomly oriented leaves cast half their area (G = 0.5).
  return {grassMatColor(), kGrassMatClumpWidth * scale, depth,
          0.5f * kMeadowLeafAreaIndex / depth, kGrassMatTransmission, kGrassMatFullDensity,
          1.0f / (kGrassMatFootprint * kGrassMatFootprint)};
}

constexpr uint32_t kPlacementSeed = 1;
constexpr uint32_t kForestLayerId = 1;

// The forest layer's rule, shared by placeScenery and --score-forest. On
// the Napf the forest is what farming left: slopes too steep to mow or
// graze (from ~14 degrees, closed by ~34) stay wooded, and the sunniest
// slopes are cleared for pasture. Tuned against the relief patch's canopy
// (--score-forest: kappa 0.461, F1 0.829); cluster noise lowered the score.
// With clearings (--forest-rule clearings) the forest is the Chlorophyll
// frames' pasture landscape instead: meadow wherever 700 m mask noise opens
// it on ground gentler than 35 degrees over 24 m (shoulders, broad ridges) and on wet
// valley floors, wood on everything steeper (gullies, scarps), so the steep
// ground's rock and soil stay covered. The density is a product, so either
// factor at zero opens the ground.
constexpr float kClearingsMaskFrequency = 1.0f / 700.0f; // 1/m
constexpr float kClearingsMaskThreshold = 0.70f;
constexpr float kClearingsSlopeSpan = 24.0f; // m
meridian::DensityRule forestRule(bool clearings = false) {
  namespace geo = meridian::geo;
  if (clearings) {
    meridian::DensityRule rule{0.0f,  90.0f, -1e9f, 1e9f, 0.0f, kClearingsMaskFrequency,
                               kClearingsMaskThreshold, 0.06f, 0.0f, 0.0f};
    rule.channels[0] = geo::ramp(geo::kWetness, geo::encodeWetness(10.0f), geo::encodeWetness(8.0f));
    rule.maskSlopeMaxDeg = 35.0f;
    rule.slopeSpanM = kClearingsSlopeSpan;
    return rule;
  }
  meridian::DensityRule rule{14.0f, 90.0f, -1e9f, 1e9f, 20.0f / 76.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                             0.0f};
  rule.channels[0] = geo::ramp(geo::kSunExposure, geo::encodeSunExposure(1.5f),
                               geo::encodeSunExposure(1.06f));
  return rule;
}

// Which variants make the forest (--forest-picks). All: every forest-grown
// variant at 6 m (poles among broad crowns). Open: the broad, dense,
// round-crowned variants only (the closed canopy seen from above), spaced so
// neighbouring crowns touch. Domes: the closed, dome-crowned ones of those
// (leaf area index 4.3-4.8, no tiered or lobed crowns).
enum class ForestPicks { All, Open, Domes };
struct PickedForest {
  // Crown-weighted mean width of the open picks is ~17 m at scale 1, but the
  // forest rule's density stays under 1 over most of the forest, so the
  // dither spacing has to be about half that for the crowns to meet.
  static constexpr float kFootprint = 9.0f; // m
  static constexpr float kAllFootprint = 6.0f; // m
  struct Pick {
    const char *species, *pack;
    std::initializer_list<const char *> variants;
  };
  static constexpr std::array<Pick, 3> kOpen{{
      {"europeanbeech", "EuropeanBeech", {"Field_01", "Forest_03"}},
      {"europeanhornbeam", "EuropeanHornbeam", {"Field_01", "Forest_02"}},
      {"blackalder", "BlackAlder", {"Field_02", "Field_01"}},
  }};
  static constexpr std::array<Pick, 3> kDomes{{
      {"europeanbeech", "EuropeanBeech", {"Field_01"}},
      {"europeanhornbeam", "EuropeanHornbeam", {"Field_01"}},
      {"blackalder", "BlackAlder", {"Field_02", "Field_01"}},
  }};
};

// Forests, lone trees on meadow slopes and rocks over the whole terrain,
// placed on the GPU at load (placement.h). With farField, distant forest
// cells are drawn as voxels (far field) instead of their trees.
void placeScenery(meridian::Renderer &renderer, bool trees, bool farField, bool streamed,
                  bool geoChannels, const std::string &treePalette, ForestPicks forestPicks,
                  bool forestClearings, bool rocksOn, bool groundCover) {
  using meridian::PlacementLayer;
  using meridian::Rotation;
  constexpr float kDegrees = 180.0f / 3.14159265f;
  std::vector<meridian::Prototype> prototypes;
  // (prototype, forest weight, lone weight). Only the beech is a mature,
  // broad-crowned tree (26.6 m, 13 m crown); the forest-grown oak is a
  // 4 m wide pole and the maple 8 m wide, so they stay a minority, and the
  // oak never stands alone. Saplings would take canopy slots (3 m tall).
  std::vector<std::pair<uint32_t, float>> forest, lone, saplings;
  // Megascans Trees cooked from Unreal (docs/assets.md) replace the
  // Megaplants when present: beech forests with hornbeam and some alder;
  // alder, hornbeam and the open-grown beech alone; all three species'
  // saplings under the canopy. Every cooked variant of a kind
  // (<species>/SM_<pack>_<kind>_NN) takes an equal share of its species'
  // weight.
  bool paletteWarned = false;
  // `variants`: <kind>_NN suffixes; empty, every cooked one of `kind`.
  const auto addUnrealTrees = [&](const char *species, const char *pack, const char *kind,
                                  float weight, std::vector<std::pair<uint32_t, float>> &into,
                                  std::initializer_list<const char *> variants = {}) {
    std::vector<uint32_t> ids;
    std::vector<std::string> names;
    for (const char *variant : variants) {
      names.push_back(std::string("SM_") + pack + "_" + variant);
    }
    for (int variant = 1; variants.size() == 0 && variant <= 20; ++variant) {
      char name[96];
      std::snprintf(name, sizeof(name), "SM_%s_%s_%02d", pack, kind, variant);
      names.push_back(name);
    }
    for (const std::string &name : names) {
      const auto pathIn = [&](const std::string &directory) {
        return "source/megascans/" + directory + "/" + name + "/" + name + ".gltf";
      };
      const auto present = [](const std::string &relative) {
        return std::filesystem::exists(std::filesystem::path(MERIDIAN_ASSET_DIR) / relative);
      };
      std::string path = pathIn(species);
      // A variant the palette was not cooked for keeps its original leaves,
      // so a checkout without the palette cook still has its forest.
      if (!treePalette.empty() && present(path)) {
        const std::string palettePath = pathIn(species + ("-" + treePalette));
        if (present(palettePath)) {
          path = palettePath;
        } else if (!paletteWarned) {
          std::printf("Tree palette %s: %s and others not cooked (tools/unreal/cook_palette.sh), "
                      "original leaves\n",
                      treePalette.c_str(), (std::string(species) + "/" + name).c_str());
          paletteWarned = true;
        }
      }
      if (present(path)) {
        const std::vector<uint32_t> added = addPrototypes(renderer, prototypes, path, false);
        ids.insert(ids.end(), added.begin(), added.end());
      }
    }
    for (uint32_t id : ids) {
      into.emplace_back(id, weight / static_cast<float>(ids.size()));
    }
  };
  if (trees) {
    constexpr std::array<float, 3> kShares{0.6f, 0.25f, 0.15f}; // beech, hornbeam, alder
    if (forestPicks == ForestPicks::All) {
      addUnrealTrees("europeanbeech", "EuropeanBeech", "Forest", kShares[0], forest);
      addUnrealTrees("europeanhornbeam", "EuropeanHornbeam", "Forest", kShares[1], forest);
      addUnrealTrees("blackalder", "BlackAlder", "Forest", kShares[2], forest);
    } else {
      const auto &picks =
          forestPicks == ForestPicks::Domes ? PickedForest::kDomes : PickedForest::kOpen;
      for (size_t s = 0; s < picks.size(); ++s) {
        const size_t before = forest.size();
        addUnrealTrees(picks[s].species, picks[s].pack, "", kShares[s], forest, picks[s].variants);
        if (forest.size() == before) {
          std::printf("Forest picks: no %s pick cooked, the forest goes without it\n",
                      picks[s].species);
        }
      }
    }
    addUnrealTrees("blackalder", "BlackAlder", "Field", 0.5f, lone);
    addUnrealTrees("europeanhornbeam", "EuropeanHornbeam", "Field", 0.3f, lone);
    addUnrealTrees("europeanbeech", "EuropeanBeech", "Field", 0.2f, lone);
    addUnrealTrees("europeanbeech", "EuropeanBeech", "Sapling", 1.0f, saplings);
    addUnrealTrees("europeanhornbeam", "EuropeanHornbeam", "Sapling", 1.0f, saplings);
    addUnrealTrees("blackalder", "BlackAlder", "Sapling", 1.0f, saplings);
    if (lone.empty()) {
      lone = forest;
    }
    std::printf("Megascans Trees: %zu forest, %zu lone, %zu sapling prototypes\n", forest.size(),
                lone.size(), saplings.size());
  }
  const bool unrealTrees = !forest.empty();
  const std::vector<std::tuple<const char *, float, float>> megaplants =
      trees && !unrealTrees ? std::vector<std::tuple<const char *, float, float>>{
                  {"tree_european_beech_01_a", 0.7f, 0.75f},
                  {"tree_norway_maple_01_a", 0.2f, 0.25f},
                  {"tree_english_oak_forest_01_a", 0.1f, 0.0f}}
            : std::vector<std::tuple<const char *, float, float>>{};
  for (const auto &[tree, forestWeight, loneWeight] : megaplants) {
    std::string name = tree;
    // The Megascans-textured cook (tools/usd2gltf/texture_tree.py) when there is one.
    if (std::filesystem::exists(std::filesystem::path(MERIDIAN_ASSET_DIR) / "source/megascans" /
                                (name + "_tex") / (name + "_tex.gltf"))) {
      name += "_tex";
    }
    for (uint32_t id : addPrototypes(renderer, prototypes,
                                     "source/megascans/" + name + "/" + name + ".gltf", false)) {
      forest.emplace_back(id, forestWeight);
      if (loneWeight > 0.0f) {
        lone.emplace_back(id, loneWeight);
      }
    }
  }
  // Megaplants trees are 15-27 m tall; the Poly Haven stand-in is 5 m.
  float treeScale = 1.0f;
  if (trees && lone.empty()) {
    std::printf("Warning: no Megaplants trees (see tools/fetch-sample-assets.sh); placing "
                "island_tree_01 scaled to canopy height instead\n");
    forest.clear();
    for (uint32_t id :
         addPrototypes(renderer, prototypes, "island_tree_01/island_tree_01_2k.gltf", false)) {
      forest.emplace_back(id, 1.0f);
      lone.emplace_back(id, 1.0f);
    }
    treeScale = 4.4f;
  }
  std::vector<std::pair<uint32_t, float>> rocks;
  if (rocksOn) {
    for (const auto &[path, perItem, weight] :
         {std::tuple{"source/megascans/massive_sandstone_cliff_vmmdcj2/vmmdcj2_tier_1.gltf",
                     false, 0.5f},
          {"boulder_01/boulder_01_2k.gltf", false, 1.0f},
          {"namaqualand_boulder_04/namaqualand_boulder_04_2k.gltf", false, 1.0f},
          {"rock_moss_set_01/rock_moss_set_01_2k.gltf", true, 0.3f},
          {"rock_moss_set_02/rock_moss_set_02_2k.gltf", true, 0.3f}}) {
      for (uint32_t id : addPrototypes(renderer, prototypes, path, perItem)) {
        rocks.emplace_back(id, weight);
      }
    }
  }

  // Meadow accents: every variant of a Megascans plant is one prototype
  // (equal weights); `skip` drops variants by index (heavy modelled ones).
  const auto plant = [&](const char *id, std::initializer_list<size_t> skip = {}) {
    std::vector<std::pair<uint32_t, float>> variants;
    if (!groundCover) {
      return variants;
    }
    std::string path;
    const auto dir = std::filesystem::path(MERIDIAN_ASSET_DIR) / id;
    if (std::filesystem::is_directory(dir)) {
      for (const auto &entry : std::filesystem::directory_iterator(dir)) {
        const std::string name = entry.path().filename().string();
        if (name.ends_with("_tier_1_nonUE.gltf") ||
            (path.empty() && name.ends_with("_tier_1.gltf"))) {
          path = std::string(id) + "/" + name;
        }
      }
    }
    if (path.empty()) {
      std::printf("Missing %s plant; see tools/fetch-sample-assets.sh\n", id);
      return variants;
    }
    size_t index = 0;
    for (uint32_t proto : addPrototypes(renderer, prototypes, path, true)) {
      if (std::find(skip.begin(), skip.end(), index++) == skip.end()) {
        variants.emplace_back(proto, 1.0f);
      }
    }
    return variants;
  };
  const auto poppy = plant("field_poppy_vmcobd0ja");
  const auto hawkbit = plant("yellow_flower_xchjef3ia");
  const auto goldenrod = plant("goldenrods_xg1lbfxia", {0, 1, 3});
  const auto clover = plant("clovers_rbdjz");
  const auto fern = plant("common_fern_rhdso");
  // Grass: a short, dense mat (the low Megascans clumps) and taller tufts
  // with seed heads standing out of it.
  const auto gather = [&](std::initializer_list<const char *> ids) {
    std::vector<std::pair<uint32_t, float>> all;
    for (const char *id : ids) {
      const auto variants = plant(id);
      all.insert(all.end(), variants.begin(), variants.end());
    }
    return all;
  };
  const auto grassMat = gather({"wild_grass_vlkhcbxia", "grass_clumps_qmbr2"});
  const auto grassTufts = gather({"rough_meadow_grass_skfjj", "wild_grass_sjliz"});
  // Graded toward target-meadow.png's fresh green and cream-yellow heads
  // (linear albedo multipliers, measured against its mean colour).
  const auto tint = [&](const std::vector<std::pair<uint32_t, float>> &variants,
                        meridian::Vec3 factor) {
    for (const auto &[prototype, weight] : variants) {
      prototypes[prototype].tint = factor;
    }
  };
  tint(grassMat, gGrassTint);
  tint(grassTufts, gGrassTint);
  // The clearings' flowers toward the reference's orange-yellow (2.jpg, 3.jpg).
  tint(hawkbit, forestClearings ? meridian::Vec3{1.3f, 1.0f, 0.35f} : meridian::Vec3{1.1f, 1.0f, 0.6f});

  // Causal layers: each reads the ground's geo channels (geo_channels.h)
  // and, where one layer grows in another's shade or gaps, that layer's
  // density (PlacementLayer::parent). Noise only varies density inside the
  // extent the channels give (clusters, gaps), never decides it.
  namespace geo = meridian::geo;
  using meridian::ChannelRamp;
  std::vector<PlacementLayer> layers;
  std::optional<PlacementLayer> forestLayer; // a copy: layers grows
  if (!forest.empty()) {
    const float pickedFootprint = forestPicks == ForestPicks::All ? PickedForest::kAllFootprint
                                                                  : PickedForest::kFootprint;
    layers.push_back({kForestLayerId, forest,
                      gForestFootprint > 0.0f ? gForestFootprint : pickedFootprint,
                      forestRule(forestClearings), 0.8f * treeScale,
                      1.2f * treeScale, Rotation::Yaw, 0.3f});
    layers.back().farField = farField;
    // Field trees stand on the open pasture the forest leaves. In the
    // clearings they form the forest's skirt instead: groups in a band just
    // outside its edge, where the shared mask noise is a little below the
    // forest's threshold, and the open meadow stays empty.
    PlacementLayer loneTrees{2, lone, 40.0f,
                             {0.0f, 30.0f, -1e9f, 1e9f, 0.3f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f},
                             0.9f * treeScale, 1.3f * treeScale, Rotation::Yaw, 0.3f};
    if (forestClearings) {
      loneTrees.footprint = 22.0f;
      loneTrees.rule.maskFrequency = kClearingsMaskFrequency;
      loneTrees.rule.maskThreshold = kClearingsMaskThreshold - 0.08f;
      loneTrees.rule.maskEdge = 0.04f;
      loneTrees.rule.clusterFrequency = 1.0f / 60.0f;
      loneTrees.rule.clusterAmount = 0.8f;
    }
    loneTrees.farField = farField;
    // In the clearings the parent is the forest without its wetness factor,
    // so the wet valley floors stay open meadow instead of filling with groups.
    PlacementLayer loneParent = layers.front();
    if (forestClearings) {
      loneParent.rule.channels = {};
    }
    loneTrees.parent = meridian::parentRamp(loneParent, 0.5f, 0.1f);
    layers.push_back(loneTrees);
    forestLayer = layers.front();
  }
  // Under-canopy layers follow the forest's density; without trees they go.
  const auto underForest = [&](PlacementLayer layer, float lo, float hi) {
    if (forestLayer) {
      layer.parent = meridian::parentRamp(*forestLayer, lo, hi);
      layers.push_back(layer);
    }
  };
  if (!saplings.empty()) {
    // Saplings in the gaps of the closed forest, where light reaches the floor.
    underForest({12, saplings, 15.0f,
                 {0.0f, 90.0f, -1e9f, 1e9f, 0.15f, 0.0f, 0.0f, 0.0f, 1.0f / 40.0f, 0.5f}, 0.8f,
                 1.2f, Rotation::Yaw, 0.1f, 150.0f},
                0.4f, 0.8f);
  }
  // Rocks where the ground material turns to rock: the density ramps up
  // over the same slopes as the material's blend (kRockNormalY).
  const float rockStart = std::acos(meridian::kRockNormalY[1]) * kDegrees;
  const float rockFull = std::acos(meridian::kRockNormalY[0]) * kDegrees;
  if (!rocks.empty()) {
    layers.push_back({3, rocks, 12.0f,
                      {rockStart, 90.0f, -1e9f, 1e9f, (rockFull - rockStart) / (90.0f - rockStart),
                       0.0f, 0.0f, 0.0f, 1.0f / 80.0f, 0.6f},
                      0.5f, 1.5f, Rotation::Full, 0.3f, 1500.0f});
    // Scree: smaller rocks that fell from the steep ground above, densest at
    // its foot and thinning out along the runout.
    PlacementLayer scree{13, rocks, 8.0f,
                         {0.0f, 45.0f, -1e9f, 1e9f, 0.2f, 0.0f, 0.0f, 0.0f, 1.0f / 30.0f, 0.5f},
                         0.25f, 0.7f, Rotation::Full, 0.15f, 600.0f};
    scree.rule.channels[0] = geo::ramp(geo::kTalus, geo::encodeTalus(0.15f), geo::encodeTalus(0.6f));
    layers.push_back(scree);
  }
  // Meadow plants by how dry and sunny the ground is: poppies, goldenrod
  // and hawkbit on warm, well-drained ground; clover where it stays moist.
  // The grass stops where the forest closes. Patches come from the mask at
  // a layer-specific frequency (gaps between drifts), clumping from the
  // layer's cluster noise. Flat to moderate slopes only.
  const ChannelRamp sunny =
      geo::ramp(geo::kSunExposure, geo::encodeSunExposure(0.85f), geo::encodeSunExposure(1.05f));
  const ChannelRamp dry = geo::ramp(geo::kWetness, geo::encodeWetness(7.0f), geo::encodeWetness(4.5f));
  const ChannelRamp moist =
      geo::ramp(geo::kWetness, geo::encodeWetness(4.0f), geo::encodeWetness(6.5f));
  struct Patch {
    uint32_t id;
    const std::vector<std::pair<uint32_t, float>> &variants;
    float footprint, slopeMax, patchFrequency, patchThreshold, clusterAmount;
    float scaleMin, scaleMax, drawDistance;
    float streamFullDensity;
    std::array<ChannelRamp, 2> ground;
    bool open; // not under the closed forest
  };
  // Streamed (streamFullDensity > 0, see PlacementLayer::streamFullDensity):
  // the grass mat everywhere grass grows, so no ground shows, seed-head
  // tufts and hawkbit in clumped patches, sparse clover; poppies and
  // goldenrod stay static, sparse accents.
  // Without the ground cover the grass mat stays as a layer that places
  // nothing, static, so the terrain's sward still follows its density.
  const std::vector<std::pair<uint32_t, float>> noPlants;
  for (const Patch &patch :
       {Patch{4, poppy, 4.0f, 25.0f, 1.0f / 37.0f, 0.70f, 0.5f, 0.8f, 1.2f, 200.0f, 0.0f, {sunny, dry}, true},
        Patch{5, hawkbit, 0.3f, 28.0f, 1.0f / 15.0f, 0.50f, 1.0f, 2.0f, 2.8f, 120.0f, 30.0f, {sunny, {}}, true},
        Patch{6, goldenrod, 5.0f, 25.0f, 1.0f / 43.0f, 0.70f, 0.5f, 0.8f, 1.2f, 200.0f, 0.0f, {sunny, dry}, true},
        Patch{7, clover, 1.0f, 25.0f, 1.0f / 23.0f, 0.72f, 0.5f, 0.8f, 1.2f, 40.0f, 12.0f, {moist, {}}, true},
        Patch{kGrassMatLayerId, groundCover ? grassMat : noPlants, kGrassMatFootprint, 35.0f, 0.0f, 0.0f, 0.2f, kGrassMatScale[0], kGrassMatScale[1], 120.0f, kGrassMatFullDensity, {}, true},
        Patch{11, grassTufts, 0.5f, 35.0f, 1.0f / 15.0f, 0.52f, 0.8f, 0.45f, 0.7f, 100.0f, 25.0f, {}, true}}) {
    const bool densityOnly = !groundCover && patch.id == kGrassMatLayerId;
    if ((!patch.variants.empty() && (streamed || patch.streamFullDensity == 0.0f)) || densityOnly) {
      PlacementLayer layer{patch.id, patch.variants, patch.footprint,
                           {0.0f, patch.slopeMax, -1e9f, 1e9f, 0.4f, patch.patchFrequency,
                            patch.patchThreshold, 0.08f, 1.0f / 6.0f, patch.clusterAmount},
                           patch.scaleMin, patch.scaleMax, Rotation::Yaw, 0.02f, patch.drawDistance,
                           densityOnly ? 0.0f : patch.streamFullDensity};
      layer.rule.channels[0] = patch.ground[0];
      layer.rule.channels[1] = patch.ground[1];
      // In the clearings the meadow layers read the slope over the forest
      // rule's span: narrow steep banks the forest leaves open (it reads them
      // over 24 m as gentle) get grass and sward instead of bare soil.
      if (forestClearings) {
        layer.rule.slopeSpanM = kClearingsSlopeSpan;
      }
      // The clearings' meadows carry the reference's yellow drifts: larger,
      // more frequent hawkbit patches.
      if (forestClearings && patch.id == 5) {
        layer.rule.maskFrequency = 1.0f / 30.0f;
        layer.rule.maskThreshold = 0.35f;
      }
      if (gGrassBanks && patch.id == kGrassMatLayerId) {
        layer.rule.slopeMaxDeg = rockStart;
      }
      if (patch.open && forestLayer) {
        layer.parent = gGrassTrunk ? meridian::parentRamp(*forestLayer, 0.7f, 0.4f)
                                   : meridian::parentRamp(*forestLayer, 0.6f, 0.2f);
      }
      layers.push_back(layer);
    }
  }
  // Ferns where the ground stays moist and shaded; with trees, mostly under
  // the canopy's edge.
  if (!fern.empty()) {
    PlacementLayer ferns{9, fern, 12.0f,
                         {0.0f, 45.0f, -1e9f, 1e9f, 0.3f, 0.0f, 0.0f, 0.0f, 1.0f / 15.0f, 1.0f},
                         0.8f, 1.2f, Rotation::Yaw, 0.02f, 150.0f};
    ferns.rule.channels[0] = moist;
    ferns.rule.channels[1] =
        geo::ramp(geo::kSunExposure, geo::encodeSunExposure(1.0f), geo::encodeSunExposure(0.75f));
    if (forestLayer) {
      ferns.parent = meridian::parentRamp(*forestLayer, 0.2f, 0.6f);
    }
    layers.push_back(ferns);
  }
  if (!geoChannels) {
    // Without the ground's channels only the layers that read none remain.
    // When a parent goes, a layer that grows under it (rising ramp:
    // saplings) goes too; one that avoids it (inverted: grass, field trees)
    // stays without it.
    std::printf("No geo channels for the terrain: causal placement layers skipped\n");
    const auto reads = [](const meridian::DensityRule &rule) {
      return std::any_of(rule.channels.begin(), rule.channels.end(),
                         [](const ChannelRamp &ramp) { return ramp.channel >= 0; });
    };
    std::vector<PlacementLayer> kept;
    for (PlacementLayer layer : layers) {
      if (reads(layer.rule)) {
        continue;
      }
      if (layer.parent && std::none_of(kept.begin(), kept.end(), [&](const PlacementLayer &k) {
            return k.id == layer.parent->layerId;
          })) {
        if (layer.parent->lo < layer.parent->hi) {
          continue;
        }
        layer.parent.reset();
      }
      kept.push_back(std::move(layer));
    }
    layers = std::move(kept);
  }
  if (layers.empty()) {
    std::printf("Nothing to place (see tools/fetch-sample-assets.sh)\n");
    return;
  }
  renderer.setPlacement(prototypes, layers, kPlacementSeed,
                     std::filesystem::path(MERIDIAN_ASSET_DIR) / "placement-cache");
}

// Summer aerosol over the Swiss Plateau and the Napf, from the boundary
// layer's optical depth at 550 nm and its scale height in km (derivation and
// sources in docs/history/decisions.md, "Summer haze").
meridian::Atmosphere summerHaze(float opticalDepth, float scaleHeight) {
  meridian::Atmosphere atmosphere;
  // Extinction on the Plateau floor (0.5 km); the density reference is sea
  // level.
  const float extinction =
      opticalDepth / scaleHeight * std::exp(0.5f / scaleHeight);
  // Continental aerosol's Angstrom exponents (1.42 above 500 nm, 1.11
  // below) at the 680/550/440 nm the RGB coefficients stand for.
  atmosphere.mieExtinction = meridian::Vec3{0.740f, 1.0f, 1.281f} * extinction;
  atmosphere.mieScattering = atmosphere.mieExtinction * 0.925f;
  atmosphere.mieScaleHeight = scaleHeight;
  atmosphere.miePhaseG = 0.7f;
  return atmosphere;
}

// Summer haze as a boundary layer over the valley floor: near well mixed
// below a sharp-ish top, plus a thin free-troposphere background above it,
// so views from above the layer look through little haze while long paths
// in the valleys stay hazy. layerAod: AOD(550) from the floor to the top.
meridian::Atmosphere summerLayerHaze(float floorKm, float layerAod) {
  constexpr float kLayerDepthKm = 1.2f;      // top above the valley floor
  constexpr float kLayerFadeKm = 0.25f;      // smoothstep width around the top
  constexpr float kScaleHeightKm = 2.0f;     // inside the layer
  constexpr float kBackgroundAod = 0.01f;    // AOD(550) above the top
  constexpr float kBackgroundHeightKm = 2.0f;
  const float top = floorKm + kLayerDepthKm;
  // Sea-level extinction from the layer's optical depth, integrated
  // numerically (midpoint) over the profile from the floor to its fade end.
  const float end = top + 0.5f * kLayerFadeKm;
  constexpr int kSteps = 2000;
  const float dh = (end - floorKm) / kSteps;
  float shape = 0.0f;
  for (int i = 0; i < kSteps; ++i) {
    const float h = floorKm + (i + 0.5f) * dh;
    const float t = std::clamp((h - (top - 0.5f * kLayerFadeKm)) / kLayerFadeKm, 0.0f, 1.0f);
    shape += std::exp(-h / kScaleHeightKm) * (1.0f - t * t * (3.0f - 2.0f * t)) * dh;
  }
  const float extinction = layerAod / shape;
  meridian::Atmosphere atmosphere = summerHaze(layerAod, kScaleHeightKm);
  atmosphere.mieExtinction = meridian::Vec3{0.740f, 1.0f, 1.281f} * extinction;
  atmosphere.mieScattering = atmosphere.mieExtinction * 0.925f;
  atmosphere.mieLayerTop = top;
  atmosphere.mieLayerFade = kLayerFadeKm;
  atmosphere.mieBackgroundScaleHeight = kBackgroundHeightKm;
  atmosphere.mieBackground = kBackgroundAod / (extinction * kBackgroundHeightKm *
                                               std::exp(-top / kBackgroundHeightKm));
  std::printf("Haze layer: floor %.2f km, top %.2f km, sea-level extinction %.3f/km (550 nm), "
              "AOD %.2f + %.2f above, background %.3f of the layer\n",
              floorKm, top, extinction, layerAod, kBackgroundAod, atmosphere.mieBackground);
  return atmosphere;
}

// The 5th percentile of the terrain heights, km above sea level.
float valleyFloorKm(const meridian::Heightfield &terrain) {
  std::vector<uint64_t> histogram(65536, 0);
  for (const uint16_t v : terrain.samples) {
    ++histogram[v];
  }
  const uint64_t target = terrain.samples.size() / 20;
  uint64_t seen = 0;
  size_t bin = 0;
  for (; bin < histogram.size() && seen + histogram[bin] <= target; ++bin) {
    seen += histogram[bin];
  }
  return (terrain.minHeight + terrain.heightScale * static_cast<float>(bin)) * 0.001f;
}

// Layer AODs: summer = a clean summer day after a front, the low end of
// Ingold 2001's Swiss range; clear (the default) = a third of it, the clear
// air of the reference aerials (decisions.md "Haze profile against the
// aerial reference").
constexpr float kSummerLayerAod = 0.03f;
constexpr float kClearLayerAod = 0.01f;

meridian::Atmosphere atmosphereFor(Haze haze, float valleyFloorKm) {
  switch (haze) {
  case Haze::Summer:
    return summerLayerHaze(valleyFloorKm, kSummerLayerAod);
  case Haze::Clear:
    return summerLayerHaze(valleyFloorKm, kClearLayerAod);
  case Haze::SummerHazy:
    return summerHaze(0.2f, 1.5f);
  case Haze::Clean:
    break;
  }
  return {};
}

// "pom=0,micro=0,contact=0": comma-separated name=value over the defaults.
// Names: pom, pom-depth, pom-shadow, terrain-detail, sward, canopy, micro, micro-strength, contact,
// contact-length, bloom, shade-light, grass (on/off are 0/1).
namespace ctl = meridian::control;

// The settings registry (control/settings.h): every setting the migration
// has reached, so the old flags and --effects keys can find their entries.
ctl::Registry &settingsRegistry() {
  static ctl::Registry registry = [] {
    ctl::Registry r;
    ctl::registerRendererSettings(r);
    return r;
  }();
  return registry;
}

// One registered setting given on the command line: --set KEY=VALUE, or an
// old flag or --effects key that is now an alias for a registry entry.
struct CliSetting {
  std::string key;
  std::string text;
  std::string origin; // the flag, for error messages and the inspector
};

// --effects name=value,...: the effects not in the registry yet. Keys that
// are registered settings (e.g. cloud-base-light) go to `registered`
// instead, in order, and reach the renderer through the settings stack.
meridian::Effects parseEffects(const std::string &text, std::vector<CliSetting> &registered) {
  meridian::Effects e;
  size_t begin = 0;
  while (begin < text.size()) {
    size_t end = text.find(',', begin);
    end = end == std::string::npos ? text.size() : end;
    const std::string item = text.substr(begin, end - begin);
    begin = end + 1;
    const size_t eq = item.find('=');
    if (eq == std::string::npos) {
      throw std::runtime_error("--effects takes name=value,... (got " + item + ")");
    }
    const std::string name = item.substr(0, eq);
    if (const ctl::Setting *setting = settingsRegistry().findLegacyEffect(name)) {
      std::string value = item.substr(eq + 1);
      if (setting->type == ctl::Type::Bool) { // --effects bools were any number, on when != 0
        value = std::stof(value) != 0.0f ? "on" : "off";
      }
      registered.push_back({std::string(setting->spec.key), value, "--effects " + name});
      continue;
    }
    const float value = std::stof(item.substr(eq + 1));
    if (!std::isfinite(value)) {
      throw std::runtime_error("--effects: " + name + " needs a finite value");
    }
    if (name == "pom") e.parallax = value != 0.0f;
    else if (name == "pom-depth") e.parallaxDepth = value;
    else if (name == "pom-shadow") e.parallaxSelfShadow = value != 0.0f;
    else if (name == "terrain-detail") e.terrainDetail = value != 0.0f;
    else if (name == "sward") e.sward = value != 0.0f;
    else if (name == "canopy") e.swardCanopy = value != 0.0f;
    else if (name == "micro") e.microShadows = value != 0.0f;
    else if (name == "micro-strength") e.microShadowStrength = value;
    else if (name == "contact") e.contactShadows = value != 0.0f;
    else if (name == "contact-length") e.contactLength = value;
    else if (name == "bloom") e.bloom = value != 0.0f;
    else if (name == "cloud-outline") e.cloudOutline = value;
    else if (name == "cloud-footprint") e.cloudFootprint = value != 0.0f;
    else if (name == "cloud-cirrus") e.cloudCirrusBreakup = value;
    else if (name == "cloud-flat-base") e.cloudFlatBase = value;
    else if (name == "cloud-sun-march") e.cloudSunMarch = value != 0.0f;
    else if (name == "cloud-forward-diffuse") e.cloudForwardDiffuse = value;
    else if (name == "cloud-cirrus-veil") e.cloudCirrusVeil = value;
    else if (name == "cloud-cells") e.cloudCells = static_cast<int>(value);
    else if (name == "cloud-shadow") e.cloudShadowStrength = value;
    else if (name == "aerial-distance") e.aerialDistanceScale = value;
    else if (name == "cutout-bias") e.cutoutMipBias = value;
    else if (name == "gi-clumping") e.giCanopyClumping = value;
    else if (name == "taa-stable") e.stableTaa = value != 0.0f;
    else if (name == "shade-light") e.shadeLight = value != 0.0f;
    else if (name == "patches") e.forestPatches = value != 0.0f;
    else if (name == "far-matte") e.farMatte = value != 0.0f;
    else if (name == "ground-canopy") e.groundCanopy = value != 0.0f;
    else if (name == "exposure-shade") e.exposureShade = value;
    else if (name == "grass") e.grass = value != 0.0f;
    else throw std::runtime_error("--effects: unknown effect " + name);
  }
  return e;
}

// Command-line options for deterministic, automated runs, e.g.
//   game --camera 1119 4354 -431 -1.55 -0.35 --sun 0.5 0.55 -0.4 --capture out.png
struct Options {
  std::optional<meridian::Camera> camera;
  std::optional<meridian::Vec3> sunDirection;
  // Grade file (see overlay.h) to load in any run; interactive runs also
  // load the default one.
  std::optional<std::filesystem::path> gradePath;
  // --terrain FILE: the heightfield (default assets/terrain/napf.height).
  std::optional<std::filesystem::path> terrainPath;
  // --tree-palette NAME|none: the Megascans Trees cooked with that leaf
  // palette (assets/source/megascans/<species>-NAME,
  // tools/unreal/cook_palette.sh); none, the original cooks.
  std::string treePalette = "light1";
  // --forest-picks all|open|domes: which variants make the forest.
  ForestPicks forestPicks = ForestPicks::All;
  // --forest-rule real|clearings: where the forest grows (forestRule).
  bool forestClearings = false;
  // --lone-tree PATH X Z (test view): one model from assets/ on the ground.
  struct LoneTree {
    std::string path;
    float x, z;
  };
  std::optional<LoneTree> loneTree;
  // --score-forest FILE: score the forest rule against canopy truth, exit.
  std::optional<std::filesystem::path> scoreForestPath;
  bool overlayGrade = false;
  bool overlayPerf = false;
  bool overlayNr = false;
  bool overlaySettings = false;
  // --editor: start in the editor (F1 toggles it).
  bool editor = false;
  // --editor-command LINE (repeatable): console lines run when the editor
  // opens (checks of the editor in capture runs).
  std::vector<std::string> editorCommands;
  // Timed run with real frame times and no input; the CSV goes to benchmarkPath.
  float benchmarkSeconds = 0.0f;
  std::filesystem::path benchmarkPath;
  // --route FILE: the benchmark's camera follows these keys (camera_route.h).
  std::vector<meridian::CameraKey> route;
  // Scripted runs move the camera at this velocity (m/s), ending at --camera.
  std::optional<meridian::Vec3> cameraVelocity;
  std::optional<std::pair<float, float>> cameraAngularVelocity;
  // Also saves <capture stem>_NNN.png every this many frames (sequences).
  int captureSequence = 0;
  std::optional<std::filesystem::path> capturePath;
  // The linear diffuse albedo of the --capture frame (.pfm), for the albedo audit.
  std::optional<std::filesystem::path> albedoCapturePath;
  std::optional<std::string> guidesCapturePrefix;
  // Poly Haven models and Megascans trees to scatter around the start.
  int scatter = 0;
  // Forests, lone trees and rocks over the terrain (placeScenery).
  bool placement = true;
  // The streamed meadow layers (grass mat, tufts, hawkbit, clover); not in the
  // TLAS, so --reference views compare without them.
  bool streamed = true;
  // The terrain's sward past the grass mat (TerrainMaterial::sward).
  bool farSward = true;
  // Rocks, the cliff and scree (--rocks on); off until there are good ones.
  bool rocks = false;
  // Grass blades, flowers, clover and ferns (--ground-cover on); off until
  // there are good ones: the meadow is then the sward from the camera out.
  bool groundCover = false;
  // --reference: path traced samples per pixel after the --frames warm-up.
  uint32_t referenceSamples = 0;
  meridian::ReferenceMode referenceMode = meridian::ReferenceMode::Radiance;
  // Trees are hidden by default (--trees): no tree prototypes, no forest
  // or lone-tree layers, no forest floor in the terrain material.
  bool trees = false;
  // Distant forest cells as voxels; off draws every tree (for A/B).
  bool farField = true;
  bool voxelFarShadows = true;
  meridian::GiMode gi = meridian::GiMode::Probes;
  // Fresh GI probes per frame before the periodic share waits; 0: no budget.
  uint32_t giFreshBudget = 0;
  // Trees past the mid switch as prototype voxels; off keeps their clusters (A/B).
  meridian::VoxelLod voxelLod = meridian::VoxelLod::On;
  // Instances nearer than this keep their triangles in the main view.
  float voxelNear = 0.0f;
  meridian::VoxelCoverage voxelCoverage = meridian::VoxelCoverage::AreaPixelPhase;
  meridian::Renderer::FoliageSpecularAa foliageSpecularAa = meridian::Renderer::FoliageSpecularAa::On;
  meridian::Renderer::LeafLight leafLight = meridian::Renderer::LeafLight::GiWeighted;
  meridian::Renderer::CrownFill crownFill = meridian::Renderer::CrownFill::On;
  float foliageRoughnessFloor = 0.0f;
  bool shadeLight = false;
  bool grass = false;
  float voxelSelfShadow = 0.0f;
  bool cascadeLadder = false;
  float voxelFine = 0.0f;
  meridian::Renderer::VoxelLeafAmbient voxelLeafAmbient = meridian::Renderer::VoxelLeafAmbient::Cooked;
  bool occlusion = true;
  bool shadowRefresh = false;
  bool shadowScroll = false;
  // Raster cascades; rt (one TLAS ray per pixel) is an A/B.
  meridian::ShadowMode shadows = meridian::ShadowMode::Raster;
  std::optional<meridian::Bloom> bloom;
  // Horizontal field of view; unset = the grade file's, else 70.
  std::optional<float> fovDegrees;
  std::optional<meridian::Effects> effects;
  // Clean: Bruneton's very clean defaults (for A/B). Unset: clear.
  std::optional<Haze> haze;
  // Largest simplification error on screen in pixels (0: full detail).
  float lodError = 1.0f;
  // Native TAA (decisions.md); --aa dlss is an A/B that falls back to TAA
  // when unsupported.
  meridian::AaMethod aa = meridian::AaMethod::Dlss;
  // Unset: DLAA (RR DLAA costs 4.7 ms at 1440p; optimised from the most
  // demanding configuration down, decisions.md).
  std::optional<meridian::DlssMode> dlssMode;
  char dlssPreset = 0; // 0: the DLSS module's per-mode default
  // Ray Reconstruction under DLSS, an A/B option; Super Resolution DLAA
  // is the default (decisions.md).
  bool rayReconstruction = false;
  // TAA's render size over display size, in (0, 1].
  std::optional<float> renderScale;
  // Fullscreen by default: consistent size for GPU timings, and the way the
  // game is played.
  bool fullscreen = true;
  // Frames to render before exiting; 0 runs until the window closes.
  int frames = 0;
  std::string weather = "fair";
  // Game seconds per real second (time-lapse).
  float timeScale = 1.0f;
  // Blends from the start weather to overcast over this many game seconds.
  std::optional<float> weatherFront;
  bool clouds = true;
  // Saves the weather map after the last frame (debug).
  std::optional<std::filesystem::path> weatherMapPath;
  meridian::DebugView debugView = meridian::DebugView::None;
  // Writes a report bundle at this frame (0: never), as the report key does.
  int reportAt = 0;
  // Game seconds before the first frame (a report's repro line sets it).
  double gameTime = 0.0;
  // The game clock stands still (F7 toggles it).
  bool freezeTime = false;
  // Solo/hide step (1-4, kFilterSteps) applied to the crosshair's pick after
  // this frame (0: never), as F8 does.
  int filterStep = 0;
  int filterAt = 0;
  // --capture-views FILE DIR: one launch renders every view of FILE to
  // DIR/<name>.png (loadCaptureViews).
  std::optional<std::filesystem::path> captureViewsPath;
  std::filesystem::path captureViewsDir;
  // Registered settings from the command line, in order (later wins): --set
  // KEY=VALUE, and the old flags and --effects keys that are aliases for
  // registry entries (--cascade-blend, --sky-reflection, --visibility,
  // --forest-patches; cloud-base-light, voxel-brick-hiz).
  std::vector<CliSetting> settings;
  // --settings FILE (repeatable, later wins): preset files (control/json_io.h).
  std::vector<std::filesystem::path> settingsFiles;
  // --list-settings [text|json|markdown]: print every setting and exit.
  std::optional<std::string> listSettings;
  // --set-at FRAME KEY=VALUE: a live edit after that frame, as the
  // inspector makes one (tests of live and rebuild changes in capture runs).
  std::vector<std::pair<int, CliSetting>> setAt;
};

// F8's cycle after off; --debug-filter's names.
struct FilterStep {
  const char *name;
  meridian::DebugFilterMode mode;
  bool material;
};
constexpr FilterStep kFilterSteps[] = {
    {"off", meridian::DebugFilterMode::None, false},
    {"solo-instance", meridian::DebugFilterMode::Solo, false},
    {"solo-material", meridian::DebugFilterMode::Solo, true},
    {"hide-instance", meridian::DebugFilterMode::Hide, false},
    {"hide-material", meridian::DebugFilterMode::Hide, true}};

// Applies a filter step to a pick (nothing to apply: off, with a message).
void applyFilter(meridian::Renderer &renderer, int step,
                 const std::optional<meridian::PixelPick> &pick) {
  const FilterStep &f = kFilterSteps[step];
  meridian::DebugFilter filter;
  if (step != 0 && pick) {
    if (f.material && pick->material) {
      filter = {f.mode, true, *pick->material};
    } else if (!f.material && (pick->kind == meridian::PickKind::Triangles ||
                               pick->kind == meridian::PickKind::Voxels)) {
      filter = {f.mode, false, pick->instance};
    }
  }
  renderer.setDebugFilter(filter);
  if (step == 0) {
    std::printf("Filter: off\n");
  } else if (filter.mode == meridian::DebugFilterMode::None) {
    std::printf("Filter: %s: no %s at the crosshair\n", f.name,
                f.material ? "material" : "instance");
  } else if (f.material) {
    std::printf("Filter: %s %u (%s)\n", f.name, filter.target, pick->materialName.c_str());
  } else {
    std::printf("Filter: %s %u (%s)\n", f.name, filter.target, pick->meshName.c_str());
  }
  std::fflush(stdout);
}

Options parseOptions(int argc, char **argv) {
  Options options;
  auto number = [&](int &i) {
    if (++i >= argc) {
      throw std::runtime_error("missing value for option");
    }
    return std::stof(argv[i]);
  };
  auto text = [&](int &i) {
    if (++i >= argc) {
      throw std::runtime_error("missing value for " + std::string(argv[i - 1]));
    }
    return std::string(argv[i]);
  };
  const auto splitSetting = [](const std::string &text, const std::string &flag) {
    const size_t eq = text.find('=');
    if (eq == std::string::npos || eq == 0) {
      throw std::runtime_error(flag + " takes KEY=VALUE (got " + text + ")");
    }
    return CliSetting{text.substr(0, eq), text.substr(eq + 1), flag};
  };
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    // Old flags that are now aliases for registered settings.
    if (const ctl::Setting *setting = settingsRegistry().findLegacyFlag(arg)) {
      if (i + 1 >= argc) {
        throw std::runtime_error("missing value for " + arg);
      }
      options.settings.push_back({std::string(setting->spec.key), argv[++i], arg});
      continue;
    }
    if (arg == "--set" && i + 1 < argc) {
      options.settings.push_back(splitSetting(argv[++i], "--set"));
    } else if (arg == "--settings" && i + 1 < argc) {
      options.settingsFiles.emplace_back(argv[++i]);
    } else if (arg == "--list-settings") {
      options.listSettings = "text";
      if (i + 1 < argc && !std::string_view(argv[i + 1]).starts_with("--")) {
        options.listSettings = argv[++i];
        if (*options.listSettings != "text" && *options.listSettings != "json" &&
            *options.listSettings != "markdown") {
          throw std::runtime_error("--list-settings takes text, json or markdown");
        }
      }
    } else if (arg == "--set-at" && i + 2 < argc) {
      const int frame = std::stoi(argv[++i]);
      if (frame < 1) {
        throw std::runtime_error("--set-at takes a frame >= 1 and KEY=VALUE");
      }
      options.setAt.emplace_back(frame, splitSetting(argv[++i], "--set-at"));
    } else if (arg == "--camera") {
      meridian::Camera camera;
      camera.position = {number(i), number(i), number(i)};
      camera.yaw = number(i);
      camera.pitch = number(i);
      options.camera = camera;
    } else if (arg == "--sun") {
      options.sunDirection =
          meridian::normalize({number(i), number(i), number(i)});
    } else if (arg == "--camera-velocity") {
      options.cameraVelocity = {number(i), number(i), number(i)};
    } else if (arg == "--camera-angular-velocity") {
      const float yawRate = number(i);
      options.cameraAngularVelocity = {yawRate, number(i)};
    } else if (arg == "--grade" && i + 1 < argc) {
      options.gradePath = argv[++i];
    } else if (arg == "--overlay" && i + 1 < argc) {
      const std::string_view panel = argv[++i];
      if (panel != "grade" && panel != "perf" && panel != "nr" && panel != "settings") {
        throw std::runtime_error("--overlay takes grade, perf, nr or settings");
      }
      (panel == "grade"      ? options.overlayGrade
       : panel == "perf"     ? options.overlayPerf
       : panel == "settings" ? options.overlaySettings
                             : options.overlayNr) = true;
    } else if (arg == "--benchmark" && i + 2 < argc) {
      options.benchmarkSeconds = std::stof(argv[++i]);
      if (!(options.benchmarkSeconds > 0.0f)) {
        throw std::runtime_error("--benchmark takes seconds > 0 and a file.csv");
      }
      options.benchmarkPath = argv[++i];
    } else if (arg == "--route" && i + 1 < argc) {
      std::ifstream file(argv[++i]);
      if (!file) {
        throw std::runtime_error(std::string("Can't read route ") + argv[i]);
      }
      options.route = meridian::parseRoute(file);
    } else if (arg == "--camera-yaw-rate") {
      options.cameraAngularVelocity = {number(i), 0.0f};
    } else if (arg == "--capture-sequence") {
      options.captureSequence = static_cast<int>(number(i));
    } else if (arg == "--capture-albedo" && i + 1 < argc) {
      options.albedoCapturePath = argv[++i];
    } else if (arg == "--capture-guides" && i + 1 < argc) {
      options.guidesCapturePrefix = argv[++i];
    } else if (arg == "--capture" && i + 1 < argc) {
      options.capturePath = argv[++i];
    } else if (arg == "--capture-views" && i + 2 < argc) {
      options.captureViewsPath = argv[++i];
      options.captureViewsDir = argv[++i];
    } else if (arg == "--editor") {
      options.editor = true;
    } else if (arg == "--editor-command" && i + 1 < argc) {
      options.editorCommands.emplace_back(argv[++i]);
    } else if (arg == "--windowed") {
      options.fullscreen = false;
    } else if (arg == "--haze" && i + 1 < argc) {
      const std::string haze = argv[++i];
      if (haze == "clean") {
        options.haze = Haze::Clean;
      } else if (haze == "summer") {
        options.haze = Haze::Summer;
      } else if (haze == "summer-hazy") {
        options.haze = Haze::SummerHazy;
      } else if (haze == "clear") {
        options.haze = Haze::Clear;
      } else {
        throw std::runtime_error("--haze takes clear, clean, summer or summer-hazy");
      }
    } else if (arg == "--fov") {
      const float fov = number(i);
      if (!(fov > 30.0f && fov < 150.0f)) {
        throw std::runtime_error("--fov takes degrees (horizontal) between 30 and 150");
      }
      options.fovDegrees = fov;
    } else if (arg == "--bloom") {
      options.bloom = meridian::Bloom{number(i), number(i)};
    } else if (arg == "--effects" && i + 1 < argc) {
      std::erase_if(options.settings,
                    [](const CliSetting &e) { return e.origin.starts_with("--effects"); });
      options.effects = parseEffects(argv[++i], options.settings);
    } else if (arg == "--shadows") {
      const std::string mode = argv[++i];
      if (mode == "raster") {
        options.shadows = meridian::ShadowMode::Raster;
      } else if (mode == "rt") {
        options.shadows = meridian::ShadowMode::Rt;
      } else {
        throw std::runtime_error("--shadows takes raster or rt");
      }
    } else if (arg == "--shadow-refresh") {
      options.shadowRefresh = true;
    } else if (arg == "--shadow-scroll" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "on" && mode != "off") {
        throw std::runtime_error("--shadow-scroll takes off or on");
      }
      options.shadowScroll = mode == "on";
    } else if (arg == "--no-occlusion") {
      options.occlusion = false;
    } else if (arg == "--lod-error") {
      options.lodError = number(i);
    } else if (arg == "--render-scale") {
      const float scale = number(i);
      if (!(scale > 0.0f && scale <= 1.0f)) {
        throw std::runtime_error("--render-scale takes a value in (0, 1]");
      }
      options.renderScale = scale;
    } else if (arg == "--aa" && i + 1 < argc) {
      const std::string aa = argv[++i];
      if (aa == "dlss") {
        options.aa = meridian::AaMethod::Dlss;
      } else if (aa == "taa") {
        options.aa = meridian::AaMethod::Taa;
      } else {
        throw std::runtime_error("--aa takes dlss or taa");
      }
    } else if (arg == "--dlss-mode" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode == "dlaa") {
        options.dlssMode = meridian::DlssMode::Dlaa;
      } else if (mode == "quality") {
        options.dlssMode = meridian::DlssMode::Quality;
      } else if (mode == "balanced") {
        options.dlssMode = meridian::DlssMode::Balanced;
      } else if (mode == "performance") {
        options.dlssMode = meridian::DlssMode::Performance;
      } else {
        throw std::runtime_error("--dlss-mode takes dlaa, quality, balanced or performance");
      }
    } else if (arg == "--dlss-preset" && i + 1 < argc) {
      const std::string preset = argv[++i];
      // The presets NGX 310.9.16 names (nvsdk_ngx_defs.h); the other
      // letters are removed or reserved.
      if (preset.size() != 1 || std::string_view("EFJKLM").find(preset[0]) ==
                                    std::string_view::npos) {
        throw std::runtime_error("--dlss-preset takes E, F, J, K, L or M");
      }
      options.dlssPreset = preset[0];
    } else if (arg == "--rr" && i + 1 < argc) {
      const std::string rr = argv[++i];
      if (rr != "on" && rr != "off") {
        throw std::runtime_error("--rr takes on or off");
      }
      options.rayReconstruction = rr == "on";
    } else if (arg == "--terrain" && i + 1 < argc) {
      options.terrainPath = argv[++i];
    } else if (arg == "--lone-tree" && i + 3 < argc) {
      const std::string path = argv[++i];
      try {
        const float x = std::stof(argv[++i]);
        options.loneTree = Options::LoneTree{path, x, std::stof(argv[++i])};
      } catch (const std::logic_error &) {
        throw std::runtime_error("--lone-tree takes PATH X Z (X and Z in meters)");
      }
    } else if (arg == "--forest-picks" && i + 1 < argc) {
      const std::string picks = argv[++i];
      const char *names[] = {"all", "open", "domes"};
      const auto it = std::find(std::begin(names), std::end(names), picks);
      if (it == std::end(names)) {
        throw std::runtime_error("--forest-picks takes all, open or domes");
      }
      options.forestPicks = static_cast<ForestPicks>(it - std::begin(names));
    } else if (arg == "--forest-footprint" && i + 1 < argc) {
      gForestFootprint = std::stof(argv[++i]);
      // Below 1 m the dither pattern's point count ((64 / footprint)^2) explodes.
      if (!(gForestFootprint >= 1.0f && gForestFootprint <= 64.0f)) {
        throw std::runtime_error("--forest-footprint takes meters in 1..64");
      }
    } else if ((arg == "--grass-trunk" || arg == "--grass-banks") && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "off" && mode != "on") {
        throw std::runtime_error(arg + " takes off or on");
      }
      (arg == "--grass-trunk" ? gGrassTrunk : gGrassBanks) = mode == "on";
    } else if (arg == "--sward-tint" && i + 3 < argc) {
      gSwardTint = {std::stof(argv[i + 1]), std::stof(argv[i + 2]), std::stof(argv[i + 3])};
      i += 3;
      for (const float c : {gSwardTint.x, gSwardTint.y, gSwardTint.z}) {
        if (!(c >= 0.0f && c <= 4.0f)) {
          throw std::runtime_error("--sward-tint takes three multipliers in 0..4");
        }
      }
    } else if (arg == "--grass-tint" && i + 3 < argc) {
      gGrassTint = {std::stof(argv[i + 1]), std::stof(argv[i + 2]), std::stof(argv[i + 3])};
      gGrassTintGiven = true;
      i += 3;
      for (const float c : {gGrassTint.x, gGrassTint.y, gGrassTint.z}) {
        if (!(c >= 0.0f && c <= 4.0f)) {
          throw std::runtime_error("--grass-tint takes three multipliers in 0..4");
        }
      }
    } else if (arg == "--look" && i + 1 < argc) {
      // A named look: sets these flags where it stands, so later ones win.
      const std::string_view look = argv[++i];
      if (look != "clearings" && look != "clearings-shade") {
        throw std::runtime_error("--look takes clearings or clearings-shade");
      }
      const bool shadePick = look == "clearings-shade";
      options.forestClearings = true;
      // The source tree's tools/, lexically beside assets/ (which a worktree
      // links to another checkout, so "assets/.." would leave this one).
      options.gradePath = std::filesystem::path(MERIDIAN_ASSET_DIR).parent_path() / "tools" /
                          "grades" /
                          (shadePick ? "clearings-shade-c12-2026-12-02.json"
                                     : "clearings-2026-12-02.json");
      options.haze = Haze::Clean;
      meridian::Effects effects;
      if (shadePick) effects.aerialDistanceScale = 0.5f;
      effects.cloudShadowStrength = 0.6f;
      effects.cloudFootprint = true;
      effects.shadeLight = true;
      std::erase_if(options.settings,
                    [](const CliSetting &e) { return e.origin.starts_with("--effects"); });
      options.effects = effects;
      options.shadeLight = true;
      options.voxelLeafAmbient = meridian::Renderer::VoxelLeafAmbient::Crown;
      gSwardTint = {2.4f, 1.9f, 0.8f};
      options.crownFill = meridian::Renderer::CrownFill::On;
      options.voxelSelfShadow = kVoxelCrownLightSelfShadow;
      options.forestPicks = ForestPicks::Domes;
    } else if (arg == "--forest-rule" && i + 1 < argc) {
      const std::string rule = argv[++i];
      if (rule != "real" && rule != "clearings") {
        throw std::runtime_error("--forest-rule takes real or clearings");
      }
      options.forestClearings = rule == "clearings";
    } else if (arg == "--tree-palette" && i + 1 < argc) {
      options.treePalette = argv[++i];
      if (options.treePalette == "none") {
        options.treePalette.clear();
      } else {
        // A named palette must exist: only the built-in default falls back
        // quietly (a checkout without the palette cook).
        std::string looked;
        bool found = false;
        for (const char *species : {"blackalder", "europeanbeech", "europeanhornbeam"}) {
          const auto dir = std::filesystem::path(MERIDIAN_ASSET_DIR) / "source/megascans" /
                           (std::string(species) + "-" + options.treePalette);
          found = found || std::filesystem::is_directory(dir);
          looked += "\n  " + dir.string();
        }
        if (!found) {
          throw std::runtime_error("--tree-palette " + options.treePalette +
                                   ": no palette cook, looked for" + looked);
        }
      }
    } else if (arg == "--score-forest" && i + 1 < argc) {
      options.scoreForestPath = argv[++i];
    } else if (arg == "--trees") {
      options.trees = true;
    } else if (arg == "--scatter") {
      options.scatter = static_cast<int>(number(i));
    } else if (arg == "--placement" && i + 1 < argc &&
               std::string(argv[i + 1]) == "off") {
      options.placement = false;
      ++i;
    } else if (arg == "--reference") {
      const float samples = number(i);
      if (samples < 1.0f) {
        throw std::runtime_error("--reference takes a sample count >= 1");
      }
      options.referenceSamples = static_cast<uint32_t>(samples);
    } else if (arg == "--reference-mode") {
      const std::string value = text(i);
      using meridian::ReferenceMode;
      const std::pair<const char *, ReferenceMode> modes[] = {
          {"radiance", ReferenceMode::Radiance}, {"albedo", ReferenceMode::Albedo},
          {"white", ReferenceMode::FurnaceWhite}, {"leaf", ReferenceMode::FurnaceLeaf},
          {"sun", ReferenceMode::FurnaceSun}};
      const auto *found = std::find_if(std::begin(modes), std::end(modes),
                                       [&](const auto &m) { return value == m.first; });
      if (found == std::end(modes)) {
        throw std::runtime_error("--reference-mode takes radiance, albedo, white, leaf or sun");
      }
      options.referenceMode = found->second;
    } else if (arg == "--far-sward") {
      const std::string value = text(i);
      if (value != "on" && value != "off") {
        throw std::runtime_error("--far-sward takes on or off");
      }
      options.farSward = value == "on";
    } else if (arg == "--rocks" || arg == "--ground-cover") {
      const std::string value = text(i);
      if (value != "on" && value != "off") {
        throw std::runtime_error(arg + " takes on or off");
      }
      (arg == "--rocks" ? options.rocks : options.groundCover) = value == "on";
    } else if (arg == "--streamed") {
      const std::string value = text(i);
      if (value != "on" && value != "off") {
        throw std::runtime_error("--streamed takes on or off");
      }
      options.streamed = value == "on";
    } else if (arg == "--far-field" && i + 1 < argc &&
               std::string(argv[i + 1]) == "off") {
      options.farField = false;
      ++i;
    } else if (arg == "--far-shadows" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "tlas" && mode != "voxel") {
        throw std::runtime_error("--far-shadows takes tlas or voxel");
      }
      options.voxelFarShadows = mode == "voxel";
    } else if (arg == "--gi" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "off" && mode != "probes" && mode != "hybrid") {
        throw std::runtime_error("--gi takes off, probes or hybrid");
      }
      options.gi = mode == "off"      ? meridian::GiMode::Off
                   : mode == "probes" ? meridian::GiMode::Probes
                                      : meridian::GiMode::Hybrid;
    } else if (arg == "--voxel-lod" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "on" && mode != "off" && mode != "near") {
        throw std::runtime_error("--voxel-lod takes on, off or near");
      }
      options.voxelLod = mode == "off" ? meridian::VoxelLod::Off : meridian::VoxelLod::On;
      if (mode == "near") {
        options.voxelNear = 150.0f;
      }
    } else if (arg == "--gi-fresh-budget" && i + 1 < argc) {
      const int probes = std::stoi(argv[++i]);
      if (probes < 0) {
        throw std::runtime_error("--gi-fresh-budget takes a probe count >= 0");
      }
      options.giFreshBudget = static_cast<uint32_t>(probes);
    } else if (arg == "--voxel-near" && i + 1 < argc) {
      options.voxelNear = std::stof(argv[++i]);
      if (!(options.voxelNear >= 0.0f)) {
        throw std::runtime_error("--voxel-near takes meters >= 0");
      }
    } else if (arg == "--voxel-coverage" && i + 1 < argc) {
      const std::string rule = argv[++i];
      const char *names[] = {"hash", "area-pixel-phase"};
      const auto it = std::find(std::begin(names), std::end(names), rule);
      if (it == std::end(names)) {
        throw std::runtime_error("--voxel-coverage takes hash or area-pixel-phase");
      }
      options.voxelCoverage = static_cast<meridian::VoxelCoverage>(it - std::begin(names));
    } else if (arg == "--foliage-specular-aa" && i + 1 < argc) {
      const std::string mode = argv[++i];
      const char *names[] = {"off", "on", "neighbours"};
      const auto it = std::find(std::begin(names), std::end(names), mode);
      if (it == std::end(names)) {
        throw std::runtime_error("--foliage-specular-aa takes off, on or neighbours");
      }
      options.foliageSpecularAa =
          static_cast<meridian::Renderer::FoliageSpecularAa>(it - std::begin(names));
    } else if (arg == "--shade-light" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "off" && mode != "on") {
        throw std::runtime_error("--shade-light takes off or on");
      }
      options.shadeLight = mode == "on";
    } else if (arg == "--grass" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "off" && mode != "blades") {
        throw std::runtime_error("--grass takes off or blades");
      }
      options.grass = mode == "blades";
    } else if (arg == "--crown-fill" && i + 1 < argc) {
      const std::string mode = argv[++i];
      const char *names[] = {"off", "on"};
      const auto it = std::find(std::begin(names), std::end(names), mode);
      if (it == std::end(names)) {
        throw std::runtime_error("--crown-fill takes off or on");
      }
      options.crownFill = static_cast<meridian::Renderer::CrownFill>(it - std::begin(names));
    } else if (arg == "--foliage-roughness-floor" && i + 1 < argc) {
      options.foliageRoughnessFloor = std::stof(argv[++i]);
      if (!(options.foliageRoughnessFloor >= 0.0f && options.foliageRoughnessFloor <= 1.0f)) {
        throw std::runtime_error("--foliage-roughness-floor takes a perceptual roughness in 0..1");
      }
    } else if (arg == "--voxel-crown-light" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "off" && mode != "on") {
        throw std::runtime_error("--voxel-crown-light takes off or on");
      }
      if (mode == "on") {
        options.crownFill = meridian::Renderer::CrownFill::On;
      }
      options.voxelSelfShadow = mode == "on" ? kVoxelCrownLightSelfShadow : 0.0f;
    } else if (arg == "--voxel-self-shadow" && i + 1 < argc) {
      options.voxelSelfShadow = std::stof(argv[++i]);
      if (!(options.voxelSelfShadow >= 0.0f && options.voxelSelfShadow <= 4.0f)) {
        throw std::runtime_error("--voxel-self-shadow takes a strength in 0..4");
      }
    } else if (arg == "--voxel-leaf-ambient" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "cooked" && mode != "crown") {
        throw std::runtime_error("--voxel-leaf-ambient takes cooked or crown");
      }
      options.voxelLeafAmbient = mode == "crown" ? meridian::Renderer::VoxelLeafAmbient::Crown
                                                 : meridian::Renderer::VoxelLeafAmbient::Cooked;
    } else if (arg == "--voxel-fine" && i + 1 < argc) {
      options.voxelFine = std::stof(argv[++i]);
      if (!(options.voxelFine >= 0.0f && options.voxelFine <= 1000.0f)) {
        throw std::runtime_error("--voxel-fine takes meters in 0..1000");
      }
    } else if (arg == "--cascade-ladder" && i + 1 < argc) {
      const std::string mode = argv[++i];
      if (mode != "on" && mode != "off") {
        throw std::runtime_error("--cascade-ladder takes on or off");
      }
      options.cascadeLadder = mode == "on";
    } else if (arg == "--leaf-light" && i + 1 < argc) {
      const std::string mode = argv[++i];
      const char *names[] = {"off", "on", "gi-weighted"};
      const auto it = std::find(std::begin(names), std::end(names), mode);
      if (it == std::end(names)) {
        throw std::runtime_error("--leaf-light takes off, on or gi-weighted");
      }
      options.leafLight = static_cast<meridian::Renderer::LeafLight>(it - std::begin(names));
    } else if (arg == "--frames") {
      options.frames = static_cast<int>(number(i));
    } else if (arg == "--weather") {
      options.weather = text(i);
      // Throws on an unknown name, before anything loads.
      meridian::weatherPreset(options.weather);
    } else if (arg == "--time-scale") {
      options.timeScale = number(i);
    } else if (arg == "--weather-front") {
      options.weatherFront = number(i);
    } else if (arg == "--clouds") {
      const std::string value = text(i);
      if (value != "on" && value != "off") {
        throw std::runtime_error("--clouds takes on or off");
      }
      options.clouds = value == "on";
    } else if (arg == "--dump-weather-map") {
      options.weatherMapPath = text(i);
    } else if (arg == "--debug-view") {
      const std::string name = text(i);
      const auto view = meridian::parseDebugView(name);
      if (!view) {
        throw std::runtime_error(
            "--debug-view takes none, base-color, lod, stretch, sun, ambient, specular or luminance");
      }
      options.debugView = *view;
    } else if (arg == "--report-at") {
      options.reportAt = static_cast<int>(number(i));
    } else if (arg == "--game-time") {
      options.gameTime = number(i);
    } else if (arg == "--freeze-time") {
      options.freezeTime = true;
    } else if (arg == "--debug-filter") {
      const std::string name = text(i);
      for (int step = 1; step < int(std::size(kFilterSteps)); ++step) {
        if (name == kFilterSteps[step].name) {
          options.filterStep = step;
        }
      }
      if (options.filterStep == 0) {
        throw std::runtime_error(
            "--debug-filter takes solo-instance|solo-material|hide-instance|hide-material and a frame");
      }
      options.filterAt = static_cast<int>(number(i));
    } else {
      throw std::runtime_error("unknown option " + arg +
                               " (use --camera x y z yaw pitch, --sun x y z, "
                               "--camera-velocity x y z, "
                               "--camera-angular-velocity yaw pitch, --camera-yaw-rate rad/s, "
                               "--scatter n, --placement off, --rocks on|off, --ground-cover on|off, --tree-palette name|none, --forest-picks all|open|domes, --look clearings|clearings-shade, --forest-rule real|clearings, --forest-footprint m, --grass-trunk off|on, --grass-banks off|on, --grass off|blades, --grass-tint r g b, --sward-tint r g b, --lone-tree path x z, --streamed on|off, --far-sward on|off, --reference spp, "
                               "--reference-mode radiance|albedo|white|leaf|sun, --trees, --no-occlusion, "
                               "--far-field off, --far-shadows tlas|voxel, --forest-patches off|on, --gi off|probes, --voxel-lod on|off|near, --visibility off|on, --voxel-near m, "
                               "--voxel-coverage hash|area-pixel-phase, --foliage-specular-aa off|on|neighbours, --crown-fill off|on, --sky-reflection mix|filtered|horizon|filtered-horizon, --foliage-roughness-floor R, --voxel-crown-light off|on, --voxel-self-shadow K, --shade-light off|on, --leaf-light off|on|gi-weighted, "
                               "--cascade-blend f, --cascade-ladder on|off, --voxel-fine m, --voxel-leaf-ambient cooked|crown, "
                               "--haze clear|clean|summer|summer-hazy, --grade file.json, --overlay grade|perf|nr, --benchmark seconds file.csv, --route file.route, "
                               "--lod-error px, --render-scale s, --aa dlss|taa, "
                               "--dlss-mode dlaa|quality|balanced|performance, "
                               "--dlss-preset E|F|J|K|L|M, --rr on|off, "
                               "--windowed, --debug-view none|base-color|lod|stretch|sun|ambient|specular|luminance, "
                               "--report-at frame, --game-time s, --freeze-time, "
                               "--debug-filter solo-instance|solo-material|hide-instance|hide-material frame, "
                               "--weather clear|fair|scattered|broken|overcast, --time-scale x, "
                               "--weather-front seconds, --clouds on|off, --dump-weather-map file.png, "
                               "--capture file.png|file.pfm, --capture-albedo file.pfm, --capture-guides prefix, --capture-sequence n, "
                               "--capture-views file dir, "
                               "--frames n)");
    }
  }
  // Enough frames for temporal accumulation and exposure to settle.
  if ((options.capturePath || options.weatherMapPath || options.captureViewsPath) &&
      options.frames == 0 && options.benchmarkSeconds == 0.0f) {
    options.frames = 120;
  }
  if (options.captureViewsPath &&
      (options.capturePath || options.benchmarkSeconds > 0.0f || options.referenceSamples > 0 ||
       options.cameraVelocity || options.cameraAngularVelocity)) {
    throw std::runtime_error("--capture-views can't be combined with --capture, --benchmark, "
                             "--reference or camera velocities");
  }
  if ((options.cameraVelocity || options.cameraAngularVelocity) &&
      options.frames == 0) {
    throw std::runtime_error(
        "--camera-velocity and --camera-angular-velocity need --capture or "
        "--frames");
  }
  if (options.benchmarkSeconds > 0.0f &&
      (options.capturePath || options.cameraVelocity || options.cameraAngularVelocity)) {
    throw std::runtime_error(
        "--benchmark can't be combined with --capture, --camera-velocity or "
        "--camera-angular-velocity");
  }
  if (!options.route.empty() && options.benchmarkSeconds == 0.0f) {
    throw std::runtime_error("--route needs --benchmark");
  }
  if (options.captureSequence > 0 && !options.capturePath) {
    throw std::runtime_error("--capture-sequence needs --capture");
  }
  if (options.albedoCapturePath && !options.capturePath) {
    throw std::runtime_error("--capture-albedo needs --capture");
  }
  if (options.guidesCapturePrefix && !options.capturePath) {
    throw std::runtime_error("--capture-guides needs --capture");
  }
  if (options.referenceSamples > 0 &&
      (!options.capturePath || options.benchmarkSeconds > 0.0f || options.captureSequence > 0 ||
       options.cameraVelocity || options.cameraAngularVelocity || options.albedoCapturePath ||
       options.guidesCapturePrefix)) {
    throw std::runtime_error("--reference needs --capture, without --benchmark, "
                             "--capture-sequence, --capture-albedo, --capture-guides or camera velocities "
                             "(the reference's albedo: --reference-mode albedo)");
  }
  // The reference traces display pixels, while the haze froxels it reads are
  // indexed in render pixels.
  if (options.referenceSamples > 0 &&
      ((options.dlssMode && *options.dlssMode != meridian::DlssMode::Dlaa) ||
       (options.renderScale && *options.renderScale < 1.0f))) {
    throw std::runtime_error("--reference needs native rendering (DLAA or --render-scale 1)");
  }
  return options;
}

// The options a --capture-views line may set: everything that changes
// between frames without a reload. The launch's own flags are every view's
// defaults; a line overrides them.
constexpr std::string_view kViewOptions[] = {
    "--camera",     "--sun",           "--grade",      "--haze",         "--fov",
    "--bloom",      "--effects",       "--game-time",  "--freeze-time",  "--time-scale",
    "--weather",    "--weather-front", "--debug-view", "--debug-filter", "--frames",
    "--sky-reflection", "--foliage-roughness-floor", "--foliage-specular-aa", "--set",
    "--voxel-self-shadow", "--camera-velocity",
    "--camera-angular-velocity", "--camera-yaw-rate"};

struct CaptureView {
  std::string name;
  Options options;
};

// One view per line: a name, then view options. Blank lines, # comments and
// the command lines of report bundles' repro.txt (flock ...) are skipped, so
// bundles concatenate straight into a list.
std::vector<CaptureView> loadCaptureViews(const Options &launch, int argc, char **argv) {
  std::ifstream file(*launch.captureViewsPath);
  if (!file) {
    throw std::runtime_error("can't read " + launch.captureViewsPath->string());
  }
  std::vector<std::string> base;
  for (int i = 0; i < argc; ++i) {
    if (std::string_view(argv[i]) == "--capture-views") {
      i += 2;
    } else {
      base.emplace_back(argv[i]);
    }
  }
  std::vector<CaptureView> views;
  std::string line;
  for (int number = 1; std::getline(file, line); ++number) {
    std::istringstream words(line);
    std::string name;
    if (!(words >> name) || name[0] == '#' || name == "flock") {
      continue;
    }
    const std::string where =
        launch.captureViewsPath->string() + ":" + std::to_string(number) + ": ";
    if (name.find('/') != std::string::npos || name.starts_with("-")) {
      throw std::runtime_error(where + "a line starts with the view's name (no '/')");
    }
    for (const CaptureView &view : views) {
      if (view.name == name) {
        throw std::runtime_error(where + "view " + name + " is listed twice");
      }
    }
    std::vector<std::string> args = base;
    for (std::string word; words >> word;) {
      if (word.starts_with("--") && std::find(std::begin(kViewOptions), std::end(kViewOptions),
                                              word) == std::end(kViewOptions)) {
        throw std::runtime_error(where + word +
                                 " needs a reload: give it to the launch, not to a view");
      }
      args.push_back(word);
    }
    std::vector<char *> pointers;
    for (std::string &arg : args) {
      pointers.push_back(arg.data());
    }
    try {
      views.push_back({name, parseOptions(static_cast<int>(pointers.size()), pointers.data())});
      views.back().options.frames = views.back().options.frames > 0 ? views.back().options.frames
                                                                    : launch.frames;
    } catch (const std::exception &error) {
      throw std::runtime_error(where + error.what());
    }
  }
  if (views.empty()) {
    throw std::runtime_error(launch.captureViewsPath->string() + " lists no views");
  }
  return views;
}

} // namespace

// The forest rule against a canopy truth (tools/canopy-truth.py): a cell is
// forest when the rule's mean density over a 4x4 grid of points in it is at
// least one half. Prints precision, recall and F1 of the forest class, and
// Cohen's kappa: agreement beyond chance, the one to judge by when the truth
// is mostly forest (calling everything forest scores F1 0.82 on the relief
// patch, kappa 0).
int scoreForest(const Options &options) {
  const auto heightPath = options.terrainPath.value_or(
      std::filesystem::path(MERIDIAN_ASSET_DIR) / "terrain" / "napf.height");
  const meridian::Heightfield field = meridian::loadHeightfield(heightPath);
  if (!std::filesystem::exists(meridian::geoPathFor(heightPath))) {
    std::fprintf(stderr, "--score-forest needs %s (meridian-cook --geo)\n",
                 meridian::geoPathFor(heightPath).c_str());
    return 1;
  }
  const meridian::GeoChannels geo = meridian::loadGeoChannels(meridian::geoPathFor(heightPath));
  if (!meridian::geoMatches(geo, field)) {
    std::fprintf(stderr, "%s does not match the heightfield\n",
                 meridian::geoPathFor(heightPath).c_str());
    return 1;
  }
  std::ifstream file(*options.scoreForestPath, std::ios::binary);
  uint32_t header[3] = {};
  file.read(reinterpret_cast<char *>(header), sizeof(header));
  const auto [columns, rows, cell] = header;
  std::vector<uint8_t> truth(size_t{columns} * rows);
  file.read(reinterpret_cast<char *>(truth.data()), static_cast<std::streamsize>(truth.size()));
  if (!file || columns * cell != field.width || rows * cell != field.height) {
    std::fprintf(stderr, "%s does not match the heightfield\n",
                 options.scoreForestPath->c_str());
    return 1;
  }
  meridian::PlacementLayer layer{};
  layer.id = kForestLayerId;
  layer.rule = forestRule(options.forestClearings);
  const auto toFixed = [&](float sample, uint32_t size) {
    const float meters = (sample - 0.5f * static_cast<float>(size - 1)) * field.spacing;
    return static_cast<int64_t>(std::llround(meters * 65536.0));
  };
  uint64_t truePositive = 0, falsePositive = 0, falseNegative = 0, truthForest = 0;
  for (uint32_t row = 0; row < rows; ++row) {
    for (uint32_t column = 0; column < columns; ++column) {
      uint32_t sum = 0;
      for (int b = 0; b < 4; ++b) {
        for (int a = 0; a < 4; ++a) {
          const float sx = static_cast<float>(column * cell) + (a + 0.5f) * cell / 4.0f - 0.5f;
          const float sz = static_cast<float>(row * cell) + (b + 0.5f) * cell / 4.0f - 0.5f;
          sum += meridian::densityAt(field, &geo, layer, kPlacementSeed,
                                     toFixed(sx, field.width), toFixed(sz, field.height));
        }
      }
      const bool ours = sum / 16 >= 32768;
      const bool real = truth[size_t{row} * columns + column] != 0;
      truthForest += real;
      truePositive += ours && real;
      falsePositive += ours && !real;
      falseNegative += !ours && real;
    }
  }
  const double precision = truePositive / std::max(1.0, double(truePositive + falsePositive));
  const double recall = truePositive / std::max(1.0, double(truePositive + falseNegative));
  const double f1 = precision + recall > 0.0 ? 2.0 * precision * recall / (precision + recall) : 0.0;
  const double n = double(columns) * rows;
  const double observed = (n - falsePositive - falseNegative) / n;
  const double ours = (truePositive + falsePositive) / n, real = truthForest / n;
  const double chance = ours * real + (1.0 - ours) * (1.0 - real);
  const double kappa = chance < 1.0 ? (observed - chance) / (1.0 - chance) : 0.0;
  std::printf("Forest score: kappa %.3f, precision %.3f, recall %.3f, F1 %.3f (cells %u, truth "
              "forest %.1f%%, ours %.1f%%)\n",
              kappa, precision, recall, f1, columns * rows, 100.0 * real, 100.0 * ours);
  return 0;
}

// The arguments of a restart ("Restart with these settings", the restart
// command): the launch's, without the one-shot --editor-command and --set-at
// (they would redo themselves over the edits), then --editor if the editor
// is open, every live edit and staged load-phase change as --set (later
// flags win), and the current camera.
std::vector<std::string> restartArgs(int argc, char **argv, const ctl::Stack &settings,
                                     const meridian::Camera &camera, bool editorMode) {
  const ctl::Registry &registry = settings.registry();
  std::vector<std::string> args;
  bool hasEditor = false;
  for (int i = 0; i < argc; ++i) {
    const std::string_view arg = argv[i];
    if (arg == "--editor-command" && i + 1 < argc) {
      i += 1;
      continue;
    }
    if (arg == "--set-at" && i + 2 < argc) {
      i += 2;
      continue;
    }
    hasEditor = hasEditor || arg == "--editor";
    args.emplace_back(arg);
  }
  if (editorMode && !hasEditor) {
    args.emplace_back("--editor");
  }
  const auto set = [&](const std::string &key, const ctl::Value &value) {
    args.emplace_back("--set");
    args.push_back(key + "=" + registry.format(*registry.find(key), value));
  };
  for (const auto &[key, entry] : settings.entries(ctl::Layer::Live)) {
    set(key, entry.value);
  }
  for (const auto &[key, value] : settings.staged()) {
    set(key, value);
  }
  char pose[160];
  std::snprintf(pose, sizeof(pose), "%.3f %.3f %.3f %.4f %.4f", camera.position.x,
                camera.position.y, camera.position.z, camera.yaw, camera.pitch);
  args.emplace_back("--camera");
  std::istringstream words(pose);
  for (std::string word; words >> word;) {
    args.push_back(word);
  }
  return args;
}

// The game itself; `restart` is filled when it should start again (main
// does that once everything here has shut down).
int run(int argc, char **argv, std::vector<std::string> &restart) {
  Options options = parseOptions(argc, argv);
  // The olive sward-only tint stands in for missing blades; with generated
  // blades the sward and blades share one green halfway between it and the
  // scanned grass's (the reference's G/R is 1.3-1.5 at every distance).
  if (!options.groundCover && !gGrassTintGiven) {
    gGrassTint = options.grass ? (kGrassTint + kSwardOnlyGrassTint) * 0.5f : kSwardOnlyGrassTint;
  }
  if (options.scoreForestPath) {
    return scoreForest(options);
  }

  // The settings stack (control/settings.h): the code's defaults, then the
  // project baseline, presets (--settings), the command line (--set and the
  // old flags that are aliases) and live edits (the F2 inspector, --set-at),
  // the last one holding a key winning. It writes into rendererSettings,
  // which reaches the renderer through applySettings below.
  ctl::Registry &registry = settingsRegistry();
  meridian::RendererSettings rendererSettings;
  registry.bind(rendererSettings);
  ctl::Stack settings(registry);
  // The source tree's presets/, lexically beside assets/ (as --look finds
  // tools/grades).
  ctl::readPreset(settings, ctl::Layer::Baseline,
                  std::filesystem::path(MERIDIAN_ASSET_DIR).parent_path() / "presets" /
                      "baseline.json");
  for (const std::filesystem::path &file : options.settingsFiles) {
    ctl::readPreset(settings, ctl::Layer::Preset, file);
  }
  // A run's (or a --capture-views view's) command-line settings.
  const auto putCommandLine = [&](const Options &o) {
    settings.clear(ctl::Layer::CommandLine);
    for (const CliSetting &entry : o.settings) {
      try {
        settings.putText(ctl::Layer::CommandLine, entry.key, entry.text, entry.origin);
      } catch (const std::invalid_argument &error) {
        throw std::runtime_error(entry.origin + ": " + error.what());
      }
    }
  };
  putCommandLine(options);
  for (const auto &[frame, entry] : options.setAt) {
    const ctl::Setting *setting = registry.find(entry.key);
    if (!setting) {
      throw std::runtime_error("--set-at: unknown setting " + entry.key +
                               " (--list-settings lists them)");
    }
    if (setting->spec.phase == ctl::Phase::Load) {
      throw std::runtime_error("--set-at: " + entry.key + " is a load-phase setting and can't "
                               "change while running; give it at launch (--set)");
    }
    try { // refuse a bad value before the long load
      registry.parse(*setting, entry.text);
    } catch (const std::invalid_argument &error) {
      throw std::runtime_error(std::string("--set-at: ") + error.what());
    }
  }
  settings.resolve();
  if (options.listSettings) {
    const std::string &format = *options.listSettings;
    std::fputs((format == "json"       ? ctl::listJson(settings)
                : format == "markdown" ? ctl::listMarkdown(settings)
                                       : ctl::listText(settings))
                   .c_str(),
               stdout);
    return 0;
  }
  const std::vector<CaptureView> views =
      options.captureViewsPath ? loadCaptureViews(options, argc, argv) : std::vector<CaptureView>{};
  if (!views.empty()) {
    std::filesystem::create_directories(options.captureViewsDir);
  }
  // Scripted runs ignore the mouse and keyboard so results are repeatable.
  const bool benchmark = options.benchmarkSeconds > 0.0f;
  const bool interactive = options.frames == 0 && !benchmark;

  if (benchmark && !std::ofstream(options.benchmarkPath, std::ios::app)) {
    std::fprintf(stderr, "Can't write %s\n", options.benchmarkPath.c_str());
    return 1;
  }

  meridian::Window window(1280, 720, "Meridian", options.fullscreen);
#ifdef MERIDIAN_HAS_DLSS
  std::printf("%s\n", meridian::dlss::attribution());
  // NGX finds its snippets next to the binary (copied there by the build).
  const auto upscalerProvider = meridian::dlss::createProvider(
      std::filesystem::read_symlink("/proc/self/exe").parent_path());
#endif
  meridian::AaSettings aa{.method = options.aa,
                          .mode = options.dlssMode.value_or(meridian::DlssMode::Dlaa),
                          .preset = options.dlssPreset,
                          .rayReconstruction = options.aa == meridian::AaMethod::Dlss &&
                                               options.rayReconstruction,
                          .renderScale = options.renderScale.value_or(1.0f)};
#ifndef MERIDIAN_HAS_DLSS
  if (aa.method == meridian::AaMethod::Dlss) {
    std::printf("DLSS unavailable: built with MERIDIAN_DLSS=OFF; using TAA\n");
  }
#endif
#ifdef MERIDIAN_HAS_DLSS
  meridian::Renderer renderer(window, upscalerProvider.get(), aa);
#else
  meridian::Renderer renderer(window, nullptr, aa);
#endif
  window.setCursorCaptured(interactive);
  renderer.setOcclusionCulling(options.occlusion);
  renderer.setShadowMode(options.shadows);
  renderer.setRayTracing(options.shadows == meridian::ShadowMode::Rt ||
                         options.referenceSamples > 0);
  renderer.setShadowRefresh(options.shadowRefresh);
  renderer.setShadowScroll(options.shadowScroll);
  renderer.setCascadeLadder(options.cascadeLadder);
  renderer.setVoxelFarShadows(options.voxelFarShadows);
  renderer.setDebugView(options.debugView);
  Report report(argc, argv);
  renderer.setGiMode(options.gi);
  renderer.setGiFreshBudget(options.giFreshBudget);
  if (options.albedoCapturePath || options.guidesCapturePrefix) {
    renderer.enableAlbedoCapture();
  }
  renderer.setVoxelLod(options.voxelLod);
  renderer.setVoxelNear(options.voxelNear);
  renderer.setVoxelCoverage(options.voxelCoverage);
  renderer.setFoliageSpecularAa(options.foliageSpecularAa);
  renderer.setCrownFill(options.crownFill);
  renderer.setFoliageRoughnessFloor(options.foliageRoughnessFloor);
  renderer.setVoxelSelfShadow(options.voxelSelfShadow);
  renderer.setVoxelFine(options.voxelFine);
  renderer.setVoxelLeafAmbient(options.voxelLeafAmbient);
  renderer.setShadeLight(options.shadeLight);
  // The effects not in the registry yet (--effects, the grade file, the G
  // panel); the registered fields are written over them by the stack.
  meridian::Effects effectsBase;
  const auto applySettings = [&] {
    rendererSettings.effects = effectsBase;
    settings.resolve();
    renderer.setSettings(rendererSettings);
  };
  applySettings();
  // The values a view may not change (rebuild and load phases).
  const meridian::RendererSettings launchSettings = rendererSettings;
  // Generated blades: the scanned grass's own tint near (a blade's green),
  // the sward's (gGrassTint) by 60 m, darker by kFarBladeShade there: sparse
  // far blades are lit like an open surface, while the sward they meet is a
  // shaded mat, so at the same albedo they read as a brighter band.
  constexpr float kFarBladeShade = 0.45f;
  const auto bladeAlbedo = [](meridian::Vec3 tint) {
    return meridian::Vec3{std::min(tint.x, 2.0f) * kGrassMatAlbedo.x,
                          std::min(tint.y, 2.0f) * kGrassMatAlbedo.y,
                          std::min(tint.z, 2.0f) * kGrassMatAlbedo.z};
  };
  renderer.setGrass({options.grass, bladeAlbedo(gGrassTint),
                     bladeAlbedo(gGrassTint) * kFarBladeShade});
  renderer.setLeafLight(options.leafLight);
  renderer.setLodErrorPixels(options.lodError);
  renderer.setCloudsEnabled(options.clouds);

  // Real elevation (swisstopo swissALTI3D, the Napf), or procedural hills.
  const auto heightPath = options.terrainPath.value_or(
      std::filesystem::path(MERIDIAN_ASSET_DIR) / "terrain" / "napf.height");
  meridian::Heightfield terrain;
  if (options.terrainPath || std::filesystem::exists(heightPath)) {
    terrain = meridian::loadHeightfield(heightPath);
  } else {
    std::printf("Missing assets/terrain/napf.height; terrain is procedural (see "
                "tools/fetch-sample-assets.sh)\n");
    terrain = meridian::generateHeightfield({});
  }
  renderer.setTerrain(terrain);
  // Its geo channels (meridian-cook --geo), which the causal placement
  // layers read.
  bool geoChannels = false;
  if (const auto geoPath = meridian::geoPathFor(heightPath); std::filesystem::exists(geoPath)) {
    try {
      const meridian::GeoChannels geo = meridian::loadGeoChannels(geoPath);
      if (meridian::geoMatches(geo, terrain)) {
        renderer.setGeoChannels(geo);
        geoChannels = true;
      } else {
        std::printf("%s does not match the heightfield; ignored\n", geoPath.c_str());
      }
    } catch (const std::exception &error) {
      std::printf("%s; ignored\n", error.what());
    }
  }
  if (options.forestClearings && !geoChannels) {
    // The clearings read the wetness channel; without it only their lone
    // trees would place, as a field over every gentle slope.
    std::printf("--forest-rule clearings needs the terrain's .geo; using real\n");
    options.forestClearings = false;
  }

  const float floorKm = valleyFloorKm(terrain);
  // Megascans surfaces (docs/assets.md has what each one shows and why it
  // got its role): per role, the variants with their real-world tile sizes
  // and parallax depths (m: each surface's Megascans JSON displacementScale,
  // cm, / 100), and the mean linear color they are matched to.
  using meridian::TerrainRole;
  struct Role {
    TerrainRole role;
    meridian::Vec3 target;
    struct Variant {
      const char *id;
      float tileSize;
      float depth;
    };
    std::vector<Variant> variants;
  };
  const Role roles[] = {
      // The grass mat's colour, so the mat thins into ground of the same
      // brightness and hue.
      {TerrainRole::Grass,
       grassMatColor(),
       {{"uncut_grass_oilpt20", 2.0f, 0.0177f},
        {"wild_grass_pjwgw0", 1.0f, 0.0219f},
        {"lawn_grass_sbykrmp0", 0.41f, 0.0107f}}},
      {TerrainRole::Clover, {0.06f, 0.111f, 0.028f}, {{"clover_vlzlbjon", 1.5f, 0.0267f}}},
      {TerrainRole::Mud, {0.07f, 0.046f, 0.021f}, {{"soil_mud_olsetpp0", 0.88f, 0.0251f}}},
      {TerrainRole::Soil,
       {0.13f, 0.095f, 0.05f},
       {{"soil_dirt_pjusf0", 1.0f, 0.0391f}, {"soil_dirt_peioh0", 1.0f, 0.0572f}}},
      {TerrainRole::ForestPath, {0.08f, 0.06f, 0.035f}, {{"forest_path_ugsnfawlw", 2.0f, 0.0355f}}},
      {TerrainRole::ForestFloor,
       {0.05f, 0.05f, 0.016f},
       {{"forest_floor_sfjmafua", 2.0f, 0.0292f}, {"forest_floor_xdfddec", 2.0f, 0.0372f}}},
      {TerrainRole::Gravel, {0.13f, 0.1f, 0.07f}, {{"gravel_on_soil_rmsigwp0", 0.39f, 0.0149f}}},
      {TerrainRole::Scree, {0.1f, 0.065f, 0.04f}, {{"gravel_on_soil_rmrk3sp0", 0.39f, 0.0156f}}},
      {TerrainRole::Rock,
       {0.13f, 0.108f, 0.085f},
       {{"rock_cliff_tg1mcgbl", 2.0f, 0.0891f}, {"layered_rock_vl0fdhdo", 3.0f, 0.1495f}}},
  };
  meridian::TerrainMaterial material;
  // With generated blades the sward carries their grain past where they end.
  material.swardGrain = options.grass ? 1.0f : 0.0f;
  if (options.farSward && (options.streamed || !options.groundCover)) {
    material.sward = grassMatSward();
    material.swardLayerId = kGrassMatLayerId;
    if (!options.groundCover) {
      material.sward.fullDistance = 0.0f;
    }
  }
  if (options.trees) {
    material.forestLayerId = kForestLayerId;
    material.forestFloorClosedOnly = gGrassTrunk;
    // The clearings' meadows grow unevenly, as the reference's do.
    material.swardMottle = options.forestClearings && options.groundCover ? 1.0f : 0.0f;
    // A --sward-tint is for the meadow seen from afar: from 400 m out, back
    // to the blade-matched colour by 100 m.
    if (gSwardTint.x != 1.0f || gSwardTint.y != 1.0f || gSwardTint.z != 1.0f) {
      material.swardNearScale = {1.0f / gSwardTint.x, 1.0f / gSwardTint.y, 1.0f / gSwardTint.z};
      material.swardFarDistance = 400.0f;
    }
  }
  bool layersLoaded = true;
  for (const Role &role : roles) {
    for (const auto &[id, tileSize, depth] : role.variants) {
      auto layer = layersLoaded ? loadTerrainLayer(renderer, id, tileSize, depth, role.target)
                                : std::nullopt;
      layersLoaded = layer.has_value();
      if (layer) {
        material.layers[static_cast<size_t>(role.role)].push_back(*layer);
      }
    }
  }
  if (layersLoaded) {
    renderer.setTerrainMaterial(material);
  }

  // The start: a gentle ridge top (slope under 15 degrees within 20 m)
  // 1.5 km east of the Napf summit, looking at it. Sample assets from
  // tools/fetch-sample-assets.sh stand on the ground a few meters ahead.
  meridian::Camera start;
  start.position = {1119.0f, 0.0f, -431.0f};
  start.yaw = -1.55f;
  start.pitch = -0.1f;
  auto ground = [&](float forward, float right) {
    const meridian::Vec3 p =
        start.position + start.forward() * forward + start.right() * right;
    return meridian::Vec3{p.x, terrain.heightAt(p.x, p.z), p.z};
  };
  if (auto helmet = loadModel(renderer, "FlightHelmet/FlightHelmet.gltf")) {
    addModel(renderer, *helmet, meridian::translation(ground(3.0f, 0.0f)));
  }
  if (auto alpha = loadModel(renderer, "AlphaBlendModeTest/AlphaBlendModeTest.gltf")) {
    addModel(renderer, *alpha, meridian::translation(ground(7.0f, -3.0f)));
  }
  if (options.scatter > 0) {
    scatterModels(renderer, terrain, start.position, 150.0f, options.scatter, options.trees);
  }
  // One model on the ground, unrotated at scale 1 (a single crown's
  // triangle/voxel A/B; with --placement off nothing else is near it).
  if (options.loneTree) {
    const auto model = loadModel(renderer, options.loneTree->path.c_str());
    if (!model) {
      throw std::runtime_error("--lone-tree: no " + options.loneTree->path + " under assets/");
    }
    const float x = options.loneTree->x, z = options.loneTree->z;
    const float y = terrain.heightAt(x, z) - 0.05f;
    addModel(renderer, *model, meridian::translation({x, y, z}));
    std::printf("Lone tree at %.2f %.2f %.2f\n", x, y, z);
  }
  if (options.placement) {
    placeScenery(renderer, options.trees, options.farField, options.streamed, geoChannels,
                 options.treePalette, options.forestPicks, options.forestClearings, options.rocks,
                 options.groundCover);
  }

  const auto makeWeather = [](const Options &o) {
    meridian::Weather weather(1, meridian::weatherPreset(o.weather));
    if (o.weatherFront) {
      weather.setTarget(meridian::weatherPreset("overcast"), *o.weatherFront);
    }
    return weather;
  };
  meridian::Weather weather = makeWeather(options);
  double gameSeconds = options.gameTime;

  meridian::Lighting lighting;
  // The sun, haze and look of the run, or of a --capture-views view.
  const auto setLook = [&](const Options &o) {
    lighting = {};
    lighting.atmosphere = atmosphereFor(o.haze.value_or(Haze::Clear), floorKm);
    if (o.sunDirection) {
      lighting.sunDirection = *o.sunDirection;
    }
    renderer.setBloom(o.bloom.value_or(meridian::Bloom{}));
    effectsBase = o.effects.value_or(meridian::Effects{});
    applySettings();
    renderer.setGrade(kStartingGrade);
    // CLI and defaults are the built-in look; the grade file (interactive
    // runs and --grade) overrides it except for an explicit --sun, --haze or
    // --bloom.
    Look builtIn = lookWithSun(lighting.sunDirection, o.haze.value_or(Haze::Clear));
    builtIn.grade = kStartingGrade;
    builtIn.fovDegrees = o.fovDegrees.value_or(builtIn.fovDegrees);
    builtIn.bloom = o.bloom.value_or(meridian::Bloom{});
    builtIn.effects = o.effects.value_or(meridian::Effects{});
    Look look = builtIn;
    const std::filesystem::path gradePath = o.gradePath.value_or(defaultLookPath());
    if (o.gradePath || interactive) {
      if (auto loaded = loadLook(gradePath, builtIn)) {
        look = *loaded;
        if (o.sunDirection) {
          look.sunAzimuthDegrees = builtIn.sunAzimuthDegrees;
          look.sunElevationDegrees = builtIn.sunElevationDegrees;
        } else {
          lighting.sunDirection = sunDirection(look.sunAzimuthDegrees, look.sunElevationDegrees);
        }
        if (o.haze) {
          look.haze = *o.haze;
        } else {
          lighting.atmosphere = atmosphereFor(look.haze, floorKm);
        }
        if (o.fovDegrees) {
          look.fovDegrees = *o.fovDegrees;
        }
        if (o.bloom) {
          look.bloom = *o.bloom;
        } else {
          renderer.setBloom(look.bloom);
        }
        if (o.effects) {
          look.effects = *o.effects;
        } else {
          effectsBase = look.effects;
          applySettings();
        }
        renderer.setGrade(look.grade);
      } else if (o.gradePath) {
        throw std::runtime_error("cannot read grade file " + o.gradePath->string());
      }
    }
    // The grade file's registered effects (sky.cloud-base-light) are the
    // settings' user layer: under presets and the command line, and unused
    // when --effects is given, as the file's effects were.
    settings.clear(ctl::Layer::User);
    if ((o.gradePath || interactive) && !o.effects) {
      if (std::ifstream file(gradePath); file) {
        std::stringstream text;
        text << file.rdbuf();
        if (const auto value = meridian::jsonNumber(text.str(), "effectCloudBaseLight")) {
          try {
            settings.put(ctl::Layer::User, "sky.cloud-base-light", *value, gradePath.string());
          } catch (const std::invalid_argument &error) {
            std::fprintf(stderr, "%s: %s (ignored)\n", gradePath.c_str(), error.what());
          }
        }
      }
    }
    applySettings();
    return GradePanel(builtIn, look, gradePath);
  };
  GradePanel gradePanel = setLook(options);
  if (options.overlayGrade) {
    gradePanel.setVisible(window, true);
  }
  PerfOverlay perf;
  NrPanel nrPanel;
  if (options.overlayNr) {
    nrPanel.setVisible(true);
    window.setCursorCaptured(false);
  }
  // F2: the settings inspector (control/inspector.h), built from the registry.
  ctl::Inspector inspector;
  bool inspectorOpen = options.overlaySettings;
  bool f2WasDown = false;
  // A live edit waiting for the next frame boundary (a rebuild-phase one
  // waits for the GPU, which must not happen inside an ImGui frame).
  bool settingsDirty = false;
  bool panelOpen = gradePanel.visible() || nrPanel.visible() || inspectorOpen; // any panel: cursor free, camera still
  if (inspectorOpen) {
    window.setCursorCaptured(false);
  }
  perf.setVisible(options.overlayPerf);
  meridian::Camera camera = start;
  camera.position = ground(0.0f, 0.0f) + meridian::Vec3{0.0f, 1.7f, 0.0f};
  if (options.camera) {
    camera = *options.camera;
  }
  const meridian::Camera startCamera = camera;
  // Scripted runs (motion and exposure) use a fixed step so they repeat
  // exactly.
  constexpr int kBenchmarkWarmupFrames = 60;
  constexpr float kScriptedStep = 1.0f / 60.0f;
  // A --capture-views view scripts its own motion, ending at its camera.
  meridian::Vec3 scriptedEnd = camera.position;
  float scriptedYaw = camera.yaw;
  float scriptedPitch = camera.pitch;
  auto scriptMotion = [&](const Options &script, int framesLeft) {
    if (script.cameraAngularVelocity) {
      camera.yaw = meridian::scriptedAngle(
          scriptedYaw, script.cameraAngularVelocity->first, kScriptedStep,
          framesLeft);
      camera.pitch = meridian::scriptedAngle(
          scriptedPitch, script.cameraAngularVelocity->second, kScriptedStep,
          framesLeft);
    }
    if (script.cameraVelocity) {
      camera.position = meridian::scriptedPosition(
          scriptedEnd, *script.cameraVelocity, kScriptedStep, framesLeft);
    }
  };
  scriptMotion(options, options.frames);

  using Clock = std::chrono::steady_clock;
  auto lastFrame = Clock::now();
  auto fpsStart = lastFrame;
  int frames = 0;
  float gpuMsSum = 0.0f;
  int totalFrames = 0;
  bool walking = false;
  bool fWasDown = false;
  bool f5WasDown = false;
  bool f6WasDown = false;
  bool f7WasDown = false;
  bool f8WasDown = false;
  bool timeFrozen = options.freezeTime;
  // The solo/hide step (kFilterSteps) and its pick, made after the draw
  // that F8 (or --debug-filter) kept the id target for.
  int filterStep = 0;
  bool filterPickPending = false;
  std::optional<meridian::PixelPick> filterPick;
  auto startFilter = [&](int step) {
    filterStep = step;
    if (step == 1 || !filterPick) {
      renderer.keepDebugTargets(true);
      filterPickPending = true;
    } else {
      applyFilter(renderer, step, filterPick);
    }
  };
  bool reportRequested = false;
  bool benchmarkDone = false;
  Clock::time_point referenceStart;
  bool benchmarkWritten = true;
  Clock::time_point benchmarkStart;

  // The run's per-view settings: the launch's, or the --capture-views view
  // being rendered (which started after frame viewStart).
  const Options *run = &options;
  size_t viewIndex = 0;
  bool viewPending = !views.empty();
  int viewStart = 0;
  uint32_t viewValidationStart = 0;
  // Each view starts the way a fresh launch's first frame does.
  auto startView = [&] {
    const CaptureView &view = views[viewIndex];
    run = &view.options;
    renderer.cut();
    putCommandLine(*run);
    settings.resolve();
    for (const ctl::Setting &setting : registry.all()) {
      // launchSettings is a RendererSettings: compare only its own fields.
      if (setting.spec.phase != ctl::Phase::Live &&
          setting.owner == typeid(meridian::RendererSettings)) {
        if (setting.get(&launchSettings) != registry.get(setting)) {
          throw std::runtime_error("view " + view.name + ": " + std::string(setting.spec.key) +
                                   " needs a reload: give it to the launch, not to a view");
        }
      }
    }
    gradePanel = setLook(*run);
    camera = run->camera.value_or(startCamera);
    scriptedEnd = camera.position;
    scriptedYaw = camera.yaw;
    scriptedPitch = camera.pitch;
    scriptMotion(*run, run->frames);
    weather = makeWeather(*run);
    gameSeconds = run->gameTime;
    timeFrozen = run->freezeTime;
    renderer.setDebugView(run->debugView);
    renderer.setFoliageRoughnessFloor(run->foliageRoughnessFloor);
    renderer.setFoliageSpecularAa(run->foliageSpecularAa);
    renderer.setVoxelSelfShadow(run->voxelSelfShadow);
    if (filterPickPending) {
      renderer.keepDebugTargets(false);
    }
    filterStep = 0;
    filterPickPending = false;
    filterPick.reset();
    renderer.setDebugFilter({});
    viewStart = totalFrames;
    renderer.resetVisibilityResolveStats();
    std::printf("View %zu/%zu: %s\n", viewIndex + 1, views.size(), view.name.c_str());
    std::fflush(stdout);
  };

  // What a capture run prints at its end (and a --capture-views run per view).
  auto printStats = [&](int frameCount, uint32_t validationErrors) {
    renderer.drainStatistics();
    renderer.printAmbient();
    std::printf("sun shadows: %u cascade renders, max %.2f ms, %u strips\n",
                renderer.sunShadowRenderCount(), renderer.sunShadowMaxMs(),
                renderer.sunShadowStripCount());
    const meridian::CullDrops drops = renderer.droppedCullEntries();
    std::printf("Rendered %d frames, GPU %.2f ms, %u drawn instances, %u clusters, "
                "%u triangles, %u terrain nodes, cells %u, far cells %u, voxel trees %u (bricks %u, voxels %u), bvh nodes %u, "
                "%u dropped by full "
                "cull lists (most in a frame, cascades included: chunks %u, work items %u, "
                "clusters %u, terrain nodes %u, bvh nodes %u), placed %u, %u validation errors\n",
                frameCount, renderer.gpuFrameMs(), renderer.drawnInstanceCount(),
                renderer.drawnClusterCount(), renderer.drawnTriangleCount(),
                renderer.drawnTerrainNodeCount(), renderer.drawnCellCount(),
                renderer.drawnFarCellCount(), renderer.drawnVoxelTreeCount(),
                renderer.drawnVoxelBrickCount(), renderer.drawnVoxelQuadCount(),
                renderer.visitedBvhNodeCount(), renderer.droppedCullEntryCount(), drops.chunks,
                drops.workItems, drops.clusters, drops.terrainNodes, drops.traversalNodes,
                renderer.placedInstanceCount(),
                validationErrors);
    if (options.giFreshBudget > 0) {
      std::printf("GI fresh budget %u: %u frames over it, %u of them on the half-ray pipeline\n",
                  options.giFreshBudget, renderer.giOverBudgetFrames(), renderer.giHalfRayFrames());
    }
    if (renderer.drawnVoxelQuadCount() > 0) {
      std::printf("voxel quads %u: area %.0f px = %.2f x the render's pixels, %.1f%% under 1 px\n",
                  renderer.drawnVoxelQuadCount(), renderer.drawnVoxelQuadArea(),
                  renderer.drawnVoxelQuadComplexity(),
                  100.0 * renderer.drawnSubpixelVoxelQuads() / renderer.drawnVoxelQuadCount());
    }
    if (renderer.retestedBrickBatchCount() > 0 || renderer.droppedBrickRetestCount() > 0) {
      std::printf("voxel brick retests: %u batches in the last frame, most dropped in a frame %u\n",
                  renderer.retestedBrickBatchCount(), renderer.droppedBrickRetestCount());
    }
    const meridian::Renderer::StreamStats stream = renderer.streamStats();
    std::printf("streamed: %u layers, window %ux%u, ring %u slots, %u live\n", stream.layers,
                stream.window, stream.window, stream.ringInstances, stream.live);
    const meridian::Renderer::VisibilityResolveStats resolve = renderer.visibilityResolveStats();
    if (resolve.resolvedPixels > 0) {
      std::printf("resolve: %u pixels, %u clamped > 1e-3 (%.2e; every 16th frame)\n",
                  resolve.resolvedPixels, resolve.clampedPixels,
                  double(resolve.clampedPixels) / resolve.resolvedPixels);
    }
    std::printf("GPU passes:");
    const char *separator = " ";
    for (const meridian::PassTime &pass : renderer.gpuPassTimes()) {
      std::printf("%s%s %.2f", separator, pass.name, pass.ms);
      separator = ", ";
    }
    std::printf("\n");
    // Wind as reported in meteorology: where it comes from, clockwise from
    // north (-z).
    const meridian::WeatherState here = weather.stateAt(camera.position);
    const meridian::Vec3 toward = here.wind.direction;
    const float from = std::fmod(
        std::atan2(-toward.x, toward.z) * 180.0f / 3.14159265f + 360.0f, 360.0f);
    std::printf("Weather at the camera: coverage %.2f, type %.2f, wind %.1f m/s from "
                "%.0f deg, gustiness %.2f (game time %.0f s)\n",
                here.coverage, here.type, here.wind.speed10m, from, here.wind.gustiness,
                gameSeconds);
    for (const bool cascades : {false, true}) {
      const meridian::CullNeed need = renderer.cullNeed(cascades);
      std::printf("cull list need, %s, most in a frame: chunks %u, work items %u, bvh nodes %u, "
                  "drawn clusters %u, voxel clusters %u, voxel quads %u, terrain nodes %u, "
                  "retest clusters %u; %u dropped\n",
                  cascades ? "sun shadow cascades" : "main view", need.chunks, need.workItems,
                  need.traversalNodes, need.drawnClusters, need.voxelClusters, need.voxelQuads,
                  need.terrainNodes, need.retestClusters, need.dropped);
    }
    const uint32_t cascades =
        (options.cascadeLadder ? meridian::kLadderCascades : meridian::kQuadCascades).count;
    for (uint32_t i = 0; i < cascades; ++i) {
      const meridian::CullNeed need = renderer.cascadeCullNeed(i);
      std::printf("cull list need, cascade %u: chunks %u, work items %u, bvh nodes %u, drawn "
                  "clusters %u, voxel clusters %u, voxel quads %u; %u dropped\n",
                  i, need.chunks, need.workItems, need.traversalNodes, need.drawnClusters,
                  need.voxelClusters, need.voxelQuads, need.dropped);
    }
    std::fflush(stdout);
    if (renderer.droppedCullEntryCount() > 0) {
      std::fprintf(stderr,
                   "WARNING: up to %u entries dropped by full cull lists in a frame (main view "
                   "and sun shadow cascades): the image is incomplete\n",
                   renderer.droppedCullEntryCount());
    }
  };

  // ---- The editor (F1, --editor): a docked engine UI over the 3D view ----
  // Commands are what the console, and later scripts and agents, run; the
  // panels and menus call the same things.
  // Capture runs may show it too (their input is off): checks of the UI itself.
  bool editorMode = options.editor;
  bool editorSelect = false; // a click or `select`: pick after this frame's draw
  uint32_t selectX = 0, selectY = 0;
  ctl::Commands commands;
  meridian::editor::Console console(commands);
  ctl::addSettingsCommands(commands, settings, [&] { settingsDirty = true; });
  const auto loadPresetLive = [&](const std::filesystem::path &path) {
    // Live and rebuild keys become live edits; load-phase ones are staged
    // for a restart, as the inspector stages them.
    ctl::Stack file(registry);
    ctl::readPreset(file, ctl::Layer::Preset, path);
    size_t staged = 0;
    for (const auto &[key, entry] : file.entries(ctl::Layer::Preset)) {
      const ctl::Setting &setting = *registry.find(key);
      if (setting.spec.phase == ctl::Phase::Load) {
        if (entry.value == registry.get(setting)) {
          settings.unstage(key);
        } else {
          settings.stage(key, entry.value);
          ++staged;
        }
      } else {
        settings.put(ctl::Layer::Live, key, entry.value, path.string());
      }
    }
    settings.resolve();
    settingsDirty = true;
    return ctl::Result{true, "loaded " + std::to_string(file.entries(ctl::Layer::Preset).size()) +
                                 " setting(s) from " + path.string() +
                                 (staged ? " (" + std::to_string(staged) + " staged: restart)" : "")};
  };
  // Everything set above the baseline (presets, command line, live edits),
  // so the file reproduces this session's settings on the same baseline.
  const auto savePreset = [&](const std::filesystem::path &path) {
    std::map<std::string, ctl::Value> values;
    for (const ctl::Layer layer : {ctl::Layer::Preset, ctl::Layer::CommandLine, ctl::Layer::Live}) {
      for (const auto &[key, entry] : settings.entries(layer)) {
        values[key] = entry.value;
      }
    }
    for (const auto &[key, value] : settings.staged()) {
      values[key] = value;
    }
    if (path.has_parent_path()) {
      std::filesystem::create_directories(path.parent_path());
    }
    ctl::writePreset(registry, values, path);
    return ctl::Result{true, "saved " + std::to_string(values.size()) + " setting(s) to " +
                                 path.string()};
  };
  const auto timestamp = [] {
    const std::time_t now = std::time(nullptr);
    char text[32];
    std::strftime(text, sizeof(text), "%Y%m%d-%H%M%S", std::localtime(&now));
    return std::string(text);
  };
  commands.add({"load-preset", "FILE", "applies a preset file as live edits",
                [&](std::span<const std::string> args) {
                  if (args.size() != 1) {
                    return ctl::Result{false, "load-preset takes FILE"};
                  }
                  return loadPresetLive(args[0]);
                }});
  commands.add({"save-preset", "[FILE]",
                "writes every setting set above the baseline (default presets/session-TIME.json)",
                [&](std::span<const std::string> args) {
                  const std::filesystem::path path =
                      args.empty() ? std::filesystem::path(MERIDIAN_ASSET_DIR).parent_path() /
                                         "presets" / ("session-" + timestamp() + ".json")
                                   : std::filesystem::path(args[0]);
                  return savePreset(path);
                }});
  commands.add({"camera", "[X Y Z YAW PITCH]", "prints or sets the camera (as --camera)",
                [&](std::span<const std::string> args) {
                  if (args.size() == 5) {
                    camera.position = {std::stof(args[0]), std::stof(args[1]), std::stof(args[2])};
                    camera.yaw = std::stof(args[3]);
                    camera.pitch = std::stof(args[4]);
                  } else if (!args.empty()) {
                    return ctl::Result{false, "camera takes X Y Z YAW PITCH"};
                  }
                  char text[160];
                  std::snprintf(text, sizeof(text), "--camera %.2f %.2f %.2f %.4f %.4f",
                                camera.position.x, camera.position.y, camera.position.z,
                                camera.yaw, camera.pitch);
                  return ctl::Result{true, text};
                }});
  commands.add({"debug-view", "NAME", "switches the debug view (none, base-color, lod, ...)",
                [&](std::span<const std::string> args) {
                  const auto view = args.size() == 1 ? meridian::parseDebugView(args[0])
                                                     : std::nullopt;
                  if (!view) {
                    std::string names;
                    for (uint32_t v = 0; v < uint32_t(meridian::DebugView::Count); ++v) {
                      names += std::string(v ? ", " : "") +
                               meridian::debugViewName(meridian::DebugView(v));
                    }
                    return ctl::Result{false, "debug-view takes " + names};
                  }
                  renderer.setDebugView(*view);
                  return ctl::Result{true, std::string("debug view ") +
                                               meridian::debugViewName(*view)};
                }});
  commands.add({"capture", "[FILE.png]", "saves the next frame (default meridian-TIME.png)",
                [&](std::span<const std::string> args) {
                  const std::filesystem::path path =
                      args.empty() ? std::filesystem::path("meridian-" + timestamp() + ".png")
                                   : std::filesystem::path(args[0]);
                  renderer.requestCapture(path);
                  return ctl::Result{true, "capturing the next frame to " + path.string()};
                }});
  commands.add({"weather", "PRESET [SECONDS]",
                "blends to clear, fair, scattered, broken or overcast (default over 20 s)",
                [&](std::span<const std::string> args) {
                  static constexpr std::string_view kPresets[] = {"clear", "fair", "scattered",
                                                                   "broken", "overcast"};
                  if (args.empty() || std::find(std::begin(kPresets), std::end(kPresets),
                                                args[0]) == std::end(kPresets)) {
                    return ctl::Result{false, "weather takes clear, fair, scattered, broken or "
                                              "overcast, and seconds"};
                  }
                  const float seconds = args.size() > 1 ? std::stof(args[1]) : 20.0f;
                  if (!(seconds > 0.0f)) {
                    return ctl::Result{false, "weather: seconds must be > 0"};
                  }
                  weather.setTarget(meridian::weatherPreset(args[0]), seconds);
                  return ctl::Result{true, "weather -> " + args[0] + " over " +
                                               std::to_string(seconds) + " game s"};
                }});
  commands.add({"time", "[SECONDS | freeze | run]", "the game clock (wind, clouds, weather)",
                [&](std::span<const std::string> args) {
                  if (!args.empty() && args[0] == "freeze") {
                    timeFrozen = true;
                  } else if (!args.empty() && args[0] == "run") {
                    timeFrozen = false;
                  } else if (!args.empty()) {
                    gameSeconds = std::stod(args[0]);
                  }
                  char text[96];
                  std::snprintf(text, sizeof(text), "game time %.1f s%s", gameSeconds,
                                timeFrozen ? " (frozen)" : "");
                  return ctl::Result{true, text};
                }});
  commands.add({"restart", "", "starts again with every live edit and staged change",
                [&](std::span<const std::string>) {
                  restart = restartArgs(argc, argv, settings, camera, editorMode);
                  window.close(); // the loop ends, everything shuts down, main restarts
                  return ctl::Result{true, "restarting after this frame"};
                }});
  commands.add({"select", "[X Y]",
                "selects what a render pixel shows (default the centre), as a click does",
                [&](std::span<const std::string> args) {
                  if (args.size() != 0 && args.size() != 2) {
                    return ctl::Result{false, "select takes X Y (render pixels) or nothing"};
                  }
                  selectX = args.empty() ? renderer.renderWidth() / 2 : uint32_t(std::stoul(args[0]));
                  selectY = args.empty() ? renderer.renderHeight() / 2 : uint32_t(std::stoul(args[1]));
                  if (selectX >= renderer.renderWidth() || selectY >= renderer.renderHeight()) {
                    return ctl::Result{false, "select: outside the render"};
                  }
                  renderer.keepDebugTargets(true);
                  editorSelect = true;
                  return ctl::Result{true, "selecting after the next frame"};
                }});
  commands.add({"filter", "solo|hide instance|material ID | clear",
                "solo or hide one instance or material (as F8 and the Details panel do)",
                [&](std::span<const std::string> args) {
                  if (args.size() == 1 && args[0] == "clear") {
                    renderer.setDebugFilter({});
                    return ctl::Result{true, "filter cleared"};
                  }
                  if (args.size() != 3 || (args[0] != "solo" && args[0] != "hide") ||
                      (args[1] != "instance" && args[1] != "material")) {
                    return ctl::Result{false, "filter takes solo|hide instance|material ID, or clear"};
                  }
                  renderer.setDebugFilter({args[0] == "solo" ? meridian::DebugFilterMode::Solo
                                                             : meridian::DebugFilterMode::Hide,
                                           args[1] == "material", uint32_t(std::stoul(args[2]))});
                  return ctl::Result{true, "filter " + args[0] + " " + args[1] + " " + args[2]};
                }});
  commands.add({"quit", "", "closes the game", [&](std::span<const std::string>) {
                  window.close();
                  return ctl::Result{true, "bye"};
                }});

  meridian::editor::Editor editor;
  meridian::editor::StatsPanel statsPanel;
  meridian::editor::DebugPanel debugPanel;
  debugPanel.setRun([&](const std::string &line) { console.run(line); });
  bool f1WasDown = false;
  bool escWasDown = false;
  bool dropTextFocus = false;
  bool editorNav = false;       // right mouse held over the view: flying
  float flySpeedScale = 1.0f;
  char presetPathInput[512] = "presets/";
  bool openLoadPreset = false;
  if (editorMode || options.editor) {
    meridian::editor::applyEditorStyle();
  }
  editor.setQuit([&] { window.close(); });
  editor.setControls({
      "F1: editor on/off (off: the game, mouse-look always on)",
      "Right mouse held over the view: look around; WASD, Space/Ctrl up/down, Shift faster",
      "Mouse wheel while flying: fly speed",
      "Left click in the view: select what a pixel shows (Details)",
      "F2 settings, G look/grade, F3 performance, F5 next debug view, F6 report",
      "F7 freeze time, F8 solo/hide the centre pick, Esc quit",
      "Console: help lists commands; Up/Down walk the history",
  });
  editor.setFileMenu([&] {
    if (ImGui::MenuItem("Save settings preset")) {
      console.run("save-preset");
    }
    if (ImGui::MenuItem("Load settings preset...")) {
      openLoadPreset = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Screenshot")) {
      console.run("capture");
    }
    if (ImGui::MenuItem("Report bundle", "F6")) {
      reportRequested = true;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Restart with these settings", nullptr, false,
                        !settings.staged().empty() || !settings.entries(ctl::Layer::Live).empty())) {
      console.run("restart");
    }
  });
  editor.addMenu("View", [&] {
    for (uint32_t v = 0; v < uint32_t(meridian::DebugView::Count); ++v) {
      const meridian::DebugView view = meridian::DebugView(v);
      if (ImGui::MenuItem(meridian::debugViewName(view), v == 0 ? "" : nullptr,
                          renderer.debugView() == view)) {
        console.run(std::string("debug-view ") + meridian::debugViewName(view));
      }
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Clear solo/hide", nullptr, false,
                        renderer.debugFilter().mode != meridian::DebugFilterMode::None)) {
      console.run("filter clear");
    }
  });
  editor.addMenu("World", [&] {
    ImGui::MenuItem("Freeze time", "F7", &timeFrozen);
    ImGui::MenuItem("Walk (on the ground)", "F", &walking);
    if (ImGui::BeginMenu("Weather")) {
      for (const char *preset : {"clear", "fair", "scattered", "broken", "overcast"}) {
        if (ImGui::MenuItem(preset)) {
          console.run(std::string("weather ") + preset);
        }
      }
      ImGui::EndMenu();
    }
  });
  editor.setToolbar([&] {
    if (ImGui::Button(walking ? "Walk" : "Fly")) {
      walking = !walking;
    }
    ImGui::SetItemTooltip("Fly or walk on the ground (F)");
    ImGui::SameLine();
    if (ImGui::Button(timeFrozen ? "Time: frozen" : "Time: running")) {
      timeFrozen = !timeFrozen;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(170.0f);
    if (ImGui::BeginCombo("##view", meridian::debugViewName(renderer.debugView()))) {
      for (uint32_t v = 0; v < uint32_t(meridian::DebugView::Count); ++v) {
        const meridian::DebugView view = meridian::DebugView(v);
        if (ImGui::Selectable(meridian::debugViewName(view), renderer.debugView() == view)) {
          console.run(std::string("debug-view ") + meridian::debugViewName(view));
        }
      }
      ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("Debug view (F5 cycles)");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150.0f);
    ImGui::SliderFloat("##speed", &flySpeedScale, 0.05f, 20.0f, "speed x%.2f",
                       ImGuiSliderFlags_Logarithmic);
    ImGui::SetItemTooltip("Fly speed (mouse wheel while flying)");
    ImGui::SameLine();
    if (ImGui::Button("Screenshot")) {
      console.run("capture");
    }
    ImGui::SameLine();
    if (ImGui::Button("Save preset")) {
      console.run("save-preset");
    }
    if (!settings.staged().empty()) {
      ImGui::SameLine();
      ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.55f, 0.12f, 0.08f, 1.0f));
      if (ImGui::Button("Restart to apply")) {
        console.run("restart");
      }
      ImGui::PopStyleColor();
    }
    ImGui::SameLine(ImGui::GetWindowWidth() - 230.0f);
    ImGui::TextDisabled("GPU %.2f ms   %.0f fps", renderer.gpuFrameMs(),
                        ImGui::GetIO().Framerate);
  });
  editor.setStatusBar([&] {
    ImGui::Text("%.1f, %.1f, %.1f   yaw %.2f pitch %.2f", camera.position.x, camera.position.y,
                camera.position.z, camera.yaw, camera.pitch);
    ImGui::SameLine(0.0f, 30.0f);
    if (const auto &pick = debugPanel.selection()) {
      ImGui::Text("selected: %s %s", meridian::pickKindName(pick->kind),
                  pick->meshName.empty() ? pick->materialName.c_str() : pick->meshName.c_str());
      ImGui::SameLine(0.0f, 30.0f);
    }
    const size_t live = settings.entries(ctl::Layer::Live).size();
    ImGui::TextDisabled("%zu live edit(s)%s   right mouse: fly   left click: select   F1: game",
                        live,
                        settings.staged().empty() ? "" : ", restart pending");
  });

  editor.addPanel({.title = "Settings###settings",
                   .dock = meridian::editor::Dock::Left,
                   .draw = [&] {
                     const ctl::InspectorResult edit = inspector.drawContents(settings);
                     settingsDirty = settingsDirty || edit.changed;
                     for (const std::string &command : edit.commands) {
                       console.log(command);
                     }
                     if (edit.restart) {
                       console.run("restart");
                     }
                   }});
  editor.addPanel({.title = "Grade",
                   .dock = meridian::editor::Dock::Left,
                   .ownsWindow = true,
                   .isOpen = [&] { return gradePanel.visible(); },
                   .setOpen = [&](bool open) {
                     gradePanel.setVisible(window, open);
                     window.setCursorCaptured(editorNav);
                   }});
  editor.addPanel({.title = "Details",
                   .dock = meridian::editor::Dock::Right,
                   .draw = [&] { debugPanel.draw(renderer); }});
  editor.addPanel({.title = "Camera",
                   .dock = meridian::editor::Dock::Right,
                   .draw = [&] {
                     float position[3] = {camera.position.x, camera.position.y, camera.position.z};
                     if (ImGui::DragFloat3("position", position, 0.5f, 0.0f, 0.0f, "%.1f")) {
                       camera.position = {position[0], position[1], position[2]};
                     }
                     ImGui::DragFloat("yaw", &camera.yaw, 0.005f, 0.0f, 0.0f, "%.3f rad");
                     ImGui::SliderFloat("pitch", &camera.pitch, -1.5f, 1.5f, "%.3f rad");
                     ImGui::SliderFloat("fly speed", &flySpeedScale, 0.05f, 20.0f, "x%.2f",
                                        ImGuiSliderFlags_Logarithmic);
                     ImGui::Checkbox("walk on the ground", &walking);
                     ImGui::Text("Field of view %.0f deg (Grade panel)",
                                 gradePanel.look().fovDegrees);
                     if (ImGui::Button("Copy as --camera")) {
                       const ctl::Result line = commands.run("camera");
                       ImGui::SetClipboardText(line.message.c_str());
                       console.log(line.message + "  (copied)");
                     }
                     ImGui::SameLine();
                     if (ImGui::Button("Back to start")) {
                       camera = startCamera;
                     }
                   }});
  editor.addPanel({.title = "World",
                   .dock = meridian::editor::Dock::Right,
                   .draw = [&] {
                     ImGui::Text("Game time %.1f s", gameSeconds);
                     ImGui::Checkbox("freeze time", &timeFrozen);
                     ImGui::SeparatorText("Weather (blends over 20 game s)");
                     for (const char *preset : {"clear", "fair", "scattered", "broken",
                                                "overcast"}) {
                       if (ImGui::Button(preset)) {
                         console.run(std::string("weather ") + preset);
                       }
                       ImGui::SameLine();
                     }
                     ImGui::NewLine();
                     ImGui::SeparatorText("Sun");
                     ImGui::Text("Azimuth %.1f deg, elevation %.1f deg (Grade panel)",
                                 gradePanel.look().sunAzimuthDegrees,
                                 gradePanel.look().sunElevationDegrees);
                     if (ImGui::Button("Open the Grade panel")) {
                       gradePanel.setVisible(window, true);
                       window.setCursorCaptured(editorNav);
                     }
                   }});
  editor.addPanel({.title = "Console",
                   .dock = meridian::editor::Dock::Bottom,
                   .draw = [&] { console.draw(); }});
  editor.addPanel({.title = "Stats",
                   .dock = meridian::editor::Dock::Bottom,
                   .draw = [&] { statsPanel.draw(renderer); }});
  if (editorMode) {
    window.setCursorCaptured(false);
    console.log("Meridian editor. help lists the commands; F1 switches to the game.");
    for (const std::string &line : options.editorCommands) {
      console.run(line);
    }
  }

  while (!window.shouldClose() &&
         (interactive ||
          (benchmark         ? !benchmarkDone
           : !views.empty() ? viewIndex < views.size()
                            : totalFrames < options.frames +
                                                static_cast<int>(options.referenceSamples)))) {
    if (viewPending) {
      startView();
      viewPending = false;
    }
    for (const auto &[frame, entry] : options.setAt) {
      if (frame == totalFrames) {
        settings.putText(ctl::Layer::Live, entry.key, entry.text, "--set-at");
        settingsDirty = true;
        std::printf("set %s=%s (after frame %d)\n", entry.key.c_str(), entry.text.c_str(), frame);
      }
    }
    if (settingsDirty) {
      applySettings();
      settingsDirty = false;
    }
    auto now = Clock::now();
    const float frameMs = std::chrono::duration<float, std::milli>(now - lastFrame).count();
    // Clamped so a long stall (loading, dragging the window) doesn't
    // teleport the camera.
    float deltaSeconds =
        std::min(std::chrono::duration<float>(now - lastFrame).count(), 0.1f);
    lastFrame = now;

    window.pollEvents();
    {
      // Edge-triggered and never while a text field or popup has the keys:
      // Esc there only leaves the field.
      const bool escDown = window.isKeyDown(meridian::Key::Escape);
      if (escDown && !escWasDown && !ImGui::GetIO().WantTextInput &&
          !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId)) {
        window.close();
      }
      escWasDown = escDown;
    }
    if (totalFrames > 0) { // the first frame's time is loading
      perf.addFrame(frameMs, renderer);
      statsPanel.addFrame(frameMs);
      // Measure after pipelines and exposure have settled.
      if (benchmark && !perf.recording() && totalFrames == kBenchmarkWarmupFrames) {
        perf.startRecording();
        benchmarkStart = now;
      } else if (benchmark && perf.recording() &&
                 std::chrono::duration<float>(now - benchmarkStart).count() >=
                     options.benchmarkSeconds) {
        benchmarkWritten = perf.stopRecording(options.benchmarkPath);
        benchmarkDone = true;
      }
    }

    if (interactive) {
      const bool typing = ImGui::GetIO().WantTextInput;
      const bool f1Down = window.isKeyDown(meridian::Key::F1);
      if (f1Down && !f1WasDown && !typing) {
        editorMode = !editorMode;
        editorNav = false;
        if (editorMode) {
          meridian::editor::applyEditorStyle();
          inspectorOpen = false; // the editor's Settings panel takes over
          window.setCursorCaptured(false);
        } else {
          panelOpen = gradePanel.visible() || nrPanel.visible();
          window.setCursorCaptured(!panelOpen);
        }
      }
      f1WasDown = f1Down;
      const bool gradeWasVisible = gradePanel.visible();
      if (!typing) {
        gradePanel.handleToggle(window);
        nrPanel.handleToggle(window);
      }
      const bool f2Down = window.isKeyDown(meridian::Key::F2);
      if (f2Down && !f2WasDown && !typing) {
        if (editorMode) {
          editor.togglePanel("Settings###settings");
        } else {
          inspectorOpen = !inspectorOpen;
        }
      }
      f2WasDown = f2Down;
      if (editorMode) {
        // The editor keeps the cursor free; the right mouse button held over
        // the view flies the camera, as engine viewports do.
        if (gradePanel.visible() != gradeWasVisible) {
          window.setCursorCaptured(editorNav);
        }
        const bool rmb = window.isMouseButtonDown(meridian::MouseButton::Right);
        if (rmb && !editorNav && editor.viewportHovered()) {
          editorNav = true;
          window.setCursorCaptured(true);
          dropTextFocus = true; // WASD fly, not type into the console
        } else if (!rmb && editorNav) {
          editorNav = false;
          window.setCursorCaptured(false);
        }
        panelOpen = true;
      } else if (const bool open = gradePanel.visible() || nrPanel.visible() || inspectorOpen;
                 open != panelOpen) {
        panelOpen = open;
        window.setCursorCaptured(!open);
      }
      perf.handleKeys(window);
      const bool fDown = window.isKeyDown(meridian::Key::F);
      if (fDown && !fWasDown && (!panelOpen || editorNav)) {
        walking = !walking;
      }
      fWasDown = fDown;
      const bool f5Down = window.isKeyDown(meridian::Key::F5);
      if (f5Down && !f5WasDown && !typing) {
        const auto next = (uint32_t(renderer.debugView()) + 1) % uint32_t(meridian::DebugView::Count);
        renderer.setDebugView(meridian::DebugView(next));
        std::printf("Debug view: %s\n", meridian::debugViewName(meridian::DebugView(next)));
      }
      f5WasDown = f5Down;
      const bool f6Down = window.isKeyDown(meridian::Key::F6);
      reportRequested = reportRequested || (f6Down && !f6WasDown && !typing);
      f6WasDown = f6Down;
      const bool f7Down = window.isKeyDown(meridian::Key::F7);
      if (f7Down && !f7WasDown && !typing) {
        timeFrozen = !timeFrozen;
        std::printf("Time: %s\n", timeFrozen ? "frozen" : "running");
      }
      f7WasDown = f7Down;
      const bool f8Down = window.isKeyDown(meridian::Key::F8);
      if (f8Down && !f8WasDown && !typing) {
        startFilter((filterStep + 1) % int(std::size(kFilterSteps)));
      }
      f8WasDown = f8Down;
      if (editorNav) {
        flySpeedScale = std::clamp(flySpeedScale * std::pow(1.2f, ImGui::GetIO().MouseWheel),
                                   0.05f, 20.0f);
        updateFlyCamera(camera, window, deltaSeconds, walking ? &terrain : nullptr,
                        flySpeedScale);
      } else if (!panelOpen) {
        updateFlyCamera(camera, window, deltaSeconds,
                        walking ? &terrain : nullptr);
      }
    }
    if (benchmark && !options.route.empty()) {
      const float t = perf.recording()
                          ? std::chrono::duration<float>(now - benchmarkStart).count()
                          : 0.0f;
      const meridian::CameraPose pose = meridian::routePose(options.route, t);
      camera.position = pose.position;
      camera.yaw = pose.yaw;
      camera.pitch = pose.pitch;
    }
    ++totalFrames;
    const int runFrame = totalFrames - viewStart;
    scriptMotion(*run, views.empty() ? options.frames - totalFrames : run->frames - runFrame);
    if (options.referenceSamples > 0 && totalFrames == options.frames + 1) {
      renderer.beginReference(options.referenceMode);
      referenceStart = Clock::now();
    }
    if (options.capturePath &&
        totalFrames == options.frames + static_cast<int>(options.referenceSamples)) {
      renderer.requestCapture(*options.capturePath);
      if (options.albedoCapturePath) {
        renderer.requestCapture(*options.albedoCapturePath, meridian::CaptureSource::DiffuseAlbedo);
      }
      if (options.guidesCapturePrefix) {
        const std::string &prefix = *options.guidesCapturePrefix;
        renderer.requestCapture(prefix + "-diffuse.pfm", meridian::CaptureSource::DiffuseAlbedo);
        renderer.requestCapture(prefix + "-motion.pfm", meridian::CaptureSource::Motion);
        renderer.requestCapture(prefix + "-specular.pfm", meridian::CaptureSource::SpecularAlbedo);
        renderer.requestCapture(prefix + "-normal.pfm", meridian::CaptureSource::NormalRoughness);
        renderer.requestCapture(prefix + "-sun.pfm", meridian::CaptureSource::SunLight);
      }
    } else if (options.captureSequence > 0 && totalFrames % options.captureSequence == 0) {
      char suffix[24];
      std::snprintf(suffix, sizeof(suffix), "_%03d.png",
                    totalFrames / options.captureSequence - 1);
      std::filesystem::path path = *options.capturePath;
      renderer.requestCapture(path.replace_filename(path.stem().string() + suffix));
    } else if (!views.empty() && runFrame == run->frames) {
      const std::string &name = views[viewIndex].name;
      renderer.requestCapture(options.captureViewsDir /
                              (name.ends_with(".pfm") ? name : name + ".png"));
    }
    if (run->filterAt > 0 && runFrame == run->filterAt) {
      startFilter(run->filterStep);
    }
    const bool reporting =
        reportRequested || (options.reportAt > 0 && totalFrames == options.reportAt);
    if (reporting) {
      report.begin(renderer);
      reportRequested = false;
    }
    const bool crosshair = renderer.debugView() != meridian::DebugView::None;
    if (panelOpen || perf.visible() || crosshair || editorMode) {
      renderer.beginOverlay();
      if (editorMode) {
        if (dropTextFocus) {
          ImGui::SetWindowFocus(nullptr);
          dropTextFocus = false;
        }
        editor.draw();
        if (openLoadPreset) {
          ImGui::OpenPopup("Load settings preset");
          openLoadPreset = false;
        }
        if (ImGui::BeginPopupModal("Load settings preset", nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize)) {
          ImGui::TextUnformatted("A preset file ({\"settings\": {...}}), as --settings takes:");
          ImGui::SetNextItemWidth(480.0f);
          const bool enter = ImGui::InputText("##path", presetPathInput, sizeof(presetPathInput),
                                              ImGuiInputTextFlags_EnterReturnsTrue);
          if (enter || ImGui::Button("Load")) {
            console.run(std::string("load-preset ") + presetPathInput);
            ImGui::CloseCurrentPopup();
          }
          ImGui::SameLine();
          if (ImGui::Button("Cancel")) {
            ImGui::CloseCurrentPopup();
          }
          ImGui::EndPopup();
        }
        // A left click in the view selects what that pixel shows: the id
        // target is kept for this frame, and picked after its draw.
        if (!editorNav && editor.viewportHovered() &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
          const ImGuiIO &io = ImGui::GetIO();
          const float fx = std::clamp(io.MousePos.x / std::max(io.DisplaySize.x, 1.0f), 0.0f, 1.0f);
          const float fy = std::clamp(io.MousePos.y / std::max(io.DisplaySize.y, 1.0f), 0.0f, 1.0f);
          selectX = std::min(uint32_t(fx * float(renderer.renderWidth())), renderer.renderWidth() - 1);
          selectY = std::min(uint32_t(fy * float(renderer.renderHeight())), renderer.renderHeight() - 1);
          renderer.keepDebugTargets(true);
          editorSelect = true;
        }
      }
      if (crosshair) {
        // The pixel the report picks: the render's centre.
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const ImVec2 c(std::floor(size.x * 0.5f) + 0.5f, std::floor(size.y * 0.5f) + 0.5f);
        ImDrawList *draw = ImGui::GetForegroundDrawList();
        for (const auto &[dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
          draw->AddLine(ImVec2(c.x + dx * 4.0f, c.y + dy * 4.0f),
                        ImVec2(c.x + dx * 14.0f, c.y + dy * 14.0f), IM_COL32(255, 0, 255, 255),
                        1.0f);
        }
      }
      if (gradePanel.visible()) {
        const GradePanel::Changes changes = gradePanel.draw();
        if (changes.grade) {
          renderer.setGrade(gradePanel.grade());
        }
        if (changes.lighting) {
          lighting.sunDirection = sunDirection(gradePanel.look().sunAzimuthDegrees,
                                               gradePanel.look().sunElevationDegrees);
          lighting.atmosphere = atmosphereFor(gradePanel.look().haze, floorKm);
        }
        if (changes.effects) {
          effectsBase = gradePanel.effects();
          settingsDirty = true; // applied before the next frame, not inside this ImGui frame
        }
        if (changes.bloom) {
          renderer.setBloom(gradePanel.look().bloom);
        }
      }
      if (nrPanel.visible()) {
        nrPanel.draw();
      }
      if (inspectorOpen && !editorMode) {
        const ctl::InspectorResult edit = inspector.draw(settings, &inspectorOpen);
        settingsDirty = settingsDirty || edit.changed;
        for (const std::string &command : edit.commands) {
          std::printf("%s\n", command.c_str());
        }
        if (!edit.commands.empty()) {
          std::fflush(stdout);
        }
        if (edit.restart) {
          restart = restartArgs(argc, argv, settings, camera, editorMode);
          window.close();
        }
      }
      if (perf.visible()) {
        perf.draw(panelOpen);
      }
    }
    // Game time (wind, clouds, weather) stands still while the reference accumulates.
    const float frameSeconds = interactive || benchmark ? deltaSeconds
                               : runFrame > run->frames ? 0.0f
                                                        : kScriptedStep;
    if (!timeFrozen) {
      gameSeconds += static_cast<double>(frameSeconds) * run->timeScale;
    }
    weather.update(gameSeconds);
    renderer.setWeather(weather);
    {
      int width = 0, height = 0;
      window.framebufferSize(width, height);
      constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
      camera.fovY = meridian::verticalFov(gradePanel.look().fovDegrees * kRadians,
                                          static_cast<float>(width) / static_cast<float>(height));
    }
    renderer.draw(camera, lighting, frameSeconds);
    if (report.pending()) {
      report.finish(renderer, {camera, lighting.sunDirection, gradePanel.look(), gameSeconds,
                               interactive ? 120 : runFrame, run->timeScale, timeFrozen,
                               renderer.debugFilter(), [&] {
                                 // Live edits, so the repro line shows the same settings.
                                 std::vector<std::string> args;
                                 for (const auto &[key, entry] : settings.entries(ctl::Layer::Live)) {
                                   args.push_back("--set");
                                   args.push_back(key + "=" + registry.format(*registry.find(key), entry.value));
                                 }
                                 return args;
                               }()});
    }
    if (editorSelect) {
      debugPanel.select(renderer.pick(selectX, selectY));
      if (!filterPickPending) {
        renderer.keepDebugTargets(false);
      }
      editorSelect = false;
      if (const auto &pick = debugPanel.selection()) {
        console.log(std::string("selected ") + meridian::pickKindName(pick->kind) + " at " +
                    std::to_string(selectX) + "," + std::to_string(selectY) +
                    (pick->meshName.empty() ? "" : " mesh " + pick->meshName) +
                    (pick->materialName.empty() ? "" : " material " + pick->materialName));
      }
    }
    if (filterPickPending) {
      filterPick = renderer.pick(renderer.renderWidth() / 2, renderer.renderHeight() / 2);
      renderer.keepDebugTargets(false);
      filterPickPending = false;
      applyFilter(renderer, filterStep, filterPick);
    }
    if (!views.empty() && runFrame == run->frames) {
      printStats(runFrame, renderer.validationErrorCount() - viewValidationStart);
      renderer.resetStatistics();
      viewValidationStart = renderer.validationErrorCount();
      viewPending = ++viewIndex < views.size();
    }

    ++frames;
    gpuMsSum += renderer.gpuFrameMs();
    if (now - fpsStart >= std::chrono::seconds(1)) {
      char gpuMs[16];
      std::snprintf(gpuMs, sizeof(gpuMs), "%.2f", gpuMsSum / frames);
      std::string title = "Meridian - " + std::to_string(frames) + " FPS, GPU " +
                          gpuMs + " ms";
      window.setTitle(title.c_str());
      frames = 0;
      gpuMsSum = 0.0f;
      fpsStart = now;
    }
  }

  if (perf.recording()) { // Esc or window close mid-recording
    benchmarkWritten = perf.stopRecording(benchmark ? options.benchmarkPath : std::filesystem::path{});
  }

  if (options.weatherMapPath) {
    renderer.dumpWeatherMap(*options.weatherMapPath);
  }
  if (options.referenceSamples > 0) {
    std::printf("Reference: %u spp, total %.1f s, noise %.2f%%\n", renderer.referenceSamples(),
                std::chrono::duration<double>(Clock::now() - referenceStart).count(),
                100.0 * renderer.referenceNoise());
  }
  if (!interactive && views.empty()) {
    printStats(totalFrames, renderer.validationErrorCount());
  }
  return renderer.validationErrorCount() == 0 && benchmarkWritten ? 0 : 1;
}

int main(int argc, char **argv) {
  std::vector<std::string> restart;
  const int code = run(argc, argv, restart);
  if (restart.empty()) {
    return code;
  }
  // The binary's path: after a rebuild the running one is "(deleted)", and
  // the restart should pick up the new build at the same path.
  std::string exe = std::filesystem::read_symlink("/proc/self/exe").string();
  if (constexpr std::string_view deleted = " (deleted)"; exe.ends_with(deleted)) {
    exe.resize(exe.size() - deleted.size());
  }
  std::printf("Restarting: %s", exe.c_str());
  for (size_t i = 1; i < restart.size(); ++i) {
    std::printf(" %s", restart[i].c_str());
  }
  std::printf("\n");
  std::fflush(stdout);
  std::vector<char *> pointers;
  for (std::string &arg : restart) {
    pointers.push_back(arg.data());
  }
  pointers.push_back(nullptr);
  execv(exe.c_str(), pointers.data());
  std::perror("restart: execv");
  return 1;
}
