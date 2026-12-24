#include "config.h"
#include "world.h"

#include "geo_channels.h"

#include <meridian/core/log.h>
#include <meridian/geometry/model.h>
#include <meridian/geometry/texture.h>
#include <meridian/placement/placement.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <random>
#include <span>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <vector>

namespace {

// The grass mat's base colour: the alpha-weighted mean linear RGB of its two
// scans as the renderer transcodes them (`meridian-cook --stats` on
// T_vlkhcbxia_4K_B-O.ktx2: 0.2127 0.2426 0.0762, T_qmBr2_4K_B-O.ktx2:
// 0.1571 0.1552 0.0571; averaged), and the tint it is placed with.
constexpr meridian::Vec3 kGrassMatAlbedo = {0.1849f, 0.1989f, 0.0667f};
constexpr meridian::Vec3 kGrassTint = {1.15f, 1.9f, 0.95f};
// Without the ground cover the meadow is the sward alone, tinted toward the
// reference's mid olive (decisions.md, "Ground cover and rocks off by
// default"); warm1 of the meadow tint A/B.
constexpr meridian::Vec3 kSwardOnlyGrassTint = {1.6f, 2.0f, 0.75f};
// The sward's colour over the tinted blades' albedo, per channel: the
// blades shade each other, so the mat is darker than its albedo, and the
// light that reaches the eye has scattered between green blades, so it is
// greener. Measured in-frame, blades at 15 m against the sward at 150 m with
// three sun directions and no haze (decisions.md, "Far ground matched to
// the blades").
constexpr meridian::Vec3 kGrassMatShade = {0.066f, 0.086f, 0.069f};

// The tint of the grass and the sward's blades. The olive sward-only tint
// stands in for missing blades; with generated blades the sward and blades
// share one green halfway between it and the scanned grass's (the reference's
// G/R is 1.3-1.5 at every distance).
meridian::Vec3 grassTintOf(const WorldOptions &options) {
  if (options.grassTint) {
    return *options.grassTint;
  }
  if (options.groundCover) {
    return kGrassTint;
  }
  return options.grass ? (kGrassTint + kSwardOnlyGrassTint) * 0.5f : kSwardOnlyGrassTint;
}

meridian::Vec3 grassMatColor(const WorldOptions &options) {
  const meridian::Vec3 grass = grassTintOf(options), sward = options.swardTint;
  return {sward.x * kGrassMatShade.x * grass.x * kGrassMatAlbedo.x,
          sward.y * kGrassMatShade.y * grass.y * kGrassMatAlbedo.y,
          sward.z * kGrassMatShade.z * grass.z * kGrassMatAlbedo.z};
}

// The pictures of a terrain layer, on their way from its folder in assets/terrain.
struct TerrainLayerFiles {
  std::filesystem::path directory;
  std::future<meridian::TextureData> baseColor, normal, arm, height;
};

// Nothing (after saying which file) if any is missing.
std::optional<TerrainLayerFiles> readTerrainLayer(const char *id) {
  TerrainLayerFiles files;
  files.directory = assets() / "terrain" / id;
  const char *names[] = {"base_color.ktx2", "normal.ktx2", "arm.ktx2", "height.ktx2",
                         "albedo.txt"};
  for (const char *name : names) {
    const auto path = files.directory / name;
    if (!std::filesystem::exists(path)) {
      std::printf("Missing %s; terrain stays procedural (see "
                  "tools/fetch-sample-assets.sh)\n",
                  path.c_str());
      return std::nullopt;
    }
  }
  files.baseColor = meridian::loadKtx2Async(files.directory / names[0], meridian::ColorSpace::Srgb);
  files.normal = meridian::loadKtx2Async(files.directory / names[1], meridian::ColorSpace::Linear);
  files.arm = meridian::loadKtx2Async(files.directory / names[2], meridian::ColorSpace::Linear);
  files.height = meridian::loadKtx2Async(files.directory / names[3], meridian::ColorSpace::Linear);
  return files;
}

// Loads one cooked ground texture set from assets/terrain/<id>/, its base
// color scaled from its mean (albedo.txt, linear RGB) 85% of the way to
// `target`, so neighbouring layers match and a hint of each one's own tint
// stays.
meridian::TerrainLayer loadTerrainLayer(meridian::Renderer &renderer, TerrainLayerFiles files,
                                        float tileSize, float heightScale, meridian::Vec3 target) {
  meridian::TerrainLayer layer;
  layer.baseColor = renderer.uploadTexture(files.baseColor.get());
  layer.normal = renderer.uploadTexture(files.normal.get());
  layer.arm = renderer.uploadTexture(files.arm.get());
  layer.height = renderer.uploadTexture(files.height.get());
  layer.tileSize = tileSize;
  layer.heightScale = heightScale;
  float mean[3] = {};
  if (FILE *file = std::fopen((files.directory / "albedo.txt").c_str(), "r")) {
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
                                         const char *relativePath,
                                         meridian::Plants plants = meridian::Plants::None) {
  const auto path = assets() / relativePath;
  if (!std::filesystem::exists(path)) {
    std::printf("Missing %s; see tools/fetch-sample-assets.sh\n", relativePath);
    return std::nullopt;
  }
  return meridian::loadGltf(renderer, path, plants);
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
  const auto model = loadModel(renderer, path.c_str(),
                               perItem ? meridian::Plants::PerItem : meridian::Plants::Whole);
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

meridian::Sward grassMatSward(const WorldOptions &options) {
  const float scale = 0.5f * (kGrassMatScale[0] + kGrassMatScale[1]);
  const float depth = kGrassMatClumpHeight * scale;
  // Randomly oriented leaves cast half their area (G = 0.5).
  return {grassMatColor(options), kGrassMatClumpWidth * scale, depth,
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
void placeScenery(meridian::Renderer &renderer, const WorldOptions &options, bool geoChannels) {
  const auto &[trees, farField, streamed, treePalette, forestPicks, forestClearings, rocksOn,
               groundCover] =
      std::tie(options.trees, options.farField, options.streamed, options.treePalette,
               options.forestPicks, options.forestClearings, options.rocks, options.groundCover);
  const meridian::Vec3 grassTint = grassTintOf(options);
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
        return std::filesystem::exists(assets() / relative);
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
  if (trees && !options.plant.empty()) {
    for (uint32_t id : addPrototypes(renderer, prototypes, options.plant, options.plantVariants)) {
      forest.emplace_back(id, 1.0f);
    }
    if (forest.empty()) {
      throw std::runtime_error("--plant " + options.plant + ": nothing loaded");
    }
    // Each layer needs prototypes of its own; copies share the meshes.
    for (auto *layer : {&lone, &saplings}) {
      for (const auto &[id, weight] : forest) {
        const meridian::Prototype copy = prototypes[id];
        layer->emplace_back(static_cast<uint32_t>(prototypes.size()), weight);
        prototypes.push_back(copy);
      }
    }
  } else if (trees) {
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
    if (std::filesystem::exists(assets() / "source/megascans" /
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
    const auto dir = assets() / id;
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
  tint(grassMat, grassTint);
  tint(grassTufts, grassTint);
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
                      options.forestFootprint > 0.0f ? options.forestFootprint : pickedFootprint,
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
      if (options.grassBanks && patch.id == kGrassMatLayerId) {
        layer.rule.slopeMaxDeg = rockStart;
      }
      if (patch.open && forestLayer) {
        layer.parent = options.grassTrunk ? meridian::parentRamp(*forestLayer, 0.7f, 0.4f)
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
                     assets() / "placement-cache");
}

} // namespace

namespace {

// --lone-tree: one model to look at, on the land.
void addLoneTree(meridian::Renderer &renderer, const WorldOptions &options, const meridian::Heightfield &land) {
  if (!options.loneTree) {
    return;
  }
  const auto model = loadModel(renderer, options.loneTree->path.c_str());
  if (!model) {
    throw std::runtime_error("--lone-tree: no " + options.loneTree->path + " under assets/");
  }
  const float x = options.loneTree->x, z = options.loneTree->z, y = land.heightAt(x, z) - 0.05f;
  addModel(renderer, *model, meridian::translation({x, y, z}));
  std::printf("Lone tree at %.2f %.2f %.2f\n", x, y, z);
}

} // namespace

World buildWorld(meridian::Renderer &renderer, const WorldOptions &launch) {
  WorldOptions options = launch; // the clearings go without geo channels
  World world;
  if (launch.placePath) {
    world.land = meridian::Land::open(*launch.placePath, assets(), assets() / "cooked");
    renderer.setLand(world.land);
    if (const auto &start = world.land->place().start) {
      world.start.position = {(*start)[0], (*start)[1], (*start)[2]};
      world.start.yaw = (*start)[3];
      world.start.pitch = (*start)[4];
    }
    addLoneTree(renderer, launch, world.land->heights());
    return world;
  }
  const meridian::Vec3 grassTint = grassTintOf(options);
  // Generated blades: the scanned grass's own tint near (a blade's green),
  // the sward's (grassTint) by 60 m, darker by kFarBladeShade there: sparse
  // far blades are lit like an open surface, while the sward they meet is a
  // shaded mat, so at the same albedo they read as a brighter band.
  constexpr float kFarBladeShade = 0.45f;
  const auto bladeAlbedo = [](meridian::Vec3 tint) {
    return meridian::Vec3{std::min(tint.x, 2.0f) * kGrassMatAlbedo.x,
                          std::min(tint.y, 2.0f) * kGrassMatAlbedo.y,
                          std::min(tint.z, 2.0f) * kGrassMatAlbedo.z};
  };
  renderer.setGrass({options.grass, bladeAlbedo(grassTint),
                     bladeAlbedo(grassTint) * kFarBladeShade});
  // Real elevation (swisstopo swissALTI3D, the Napf), or procedural hills.
  const auto heightPath = options.terrainPath.value_or(
      assets() / "terrain" / "napf.height");
  if (options.terrainPath || std::filesystem::exists(heightPath)) {
    world.land = std::make_shared<const meridian::Land>(meridian::loadHeightfield(heightPath));
  } else {
    std::printf("Missing assets/terrain/napf.height; terrain is procedural (see "
                "tools/fetch-sample-assets.sh)\n");
    world.land = std::make_shared<const meridian::Land>(meridian::generateHeightfield({}));
  }
  const meridian::Heightfield &terrain = world.land->heights();
  renderer.setLand(world.land);
  if (std::filesystem::exists(std::filesystem::path(heightPath).replace_extension(".ground.json"))) {
    meridian::log(meridian::LogLevel::Warning, "land", "%s is shown bare: what lies and stands on it is in content/places now (--place)", heightPath.c_str());
  }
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
       grassMatColor(options),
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
    material.sward = grassMatSward(options);
    material.swardLayerId = kGrassMatLayerId;
    if (!options.groundCover) {
      material.sward.fullDistance = 0.0f;
    }
  }
  if (options.trees) {
    material.forestLayerId = kForestLayerId;
    material.forestFloorClosedOnly = options.grassTrunk;
    // The clearings' meadows grow unevenly, as the reference's do.
    material.swardMottle = options.forestClearings && options.groundCover ? 1.0f : 0.0f;
    // A --sward-tint is for the meadow seen from afar: from 400 m out, back
    // to the blade-matched colour by 100 m.
    if (options.swardTint.x != 1.0f || options.swardTint.y != 1.0f || options.swardTint.z != 1.0f) {
      material.swardNearScale = {1.0f / options.swardTint.x, 1.0f / options.swardTint.y, 1.0f / options.swardTint.z};
      material.swardFarDistance = 400.0f;
    }
  }
  // All read at once, then taken in turn.
  bool layersLoaded = true;
  std::vector<TerrainLayerFiles> layerFiles;
  for (const Role &role : roles) {
    for (const auto &variant : role.variants) {
      auto files = layersLoaded ? readTerrainLayer(variant.id) : std::nullopt;
      layersLoaded = files.has_value();
      if (files) {
        layerFiles.push_back(std::move(*files));
      }
    }
  }
  for (size_t next = 0; const Role &role : roles) {
    for (const auto &[id, tileSize, depth] : role.variants) {
      if (layersLoaded) {
        material.layers[static_cast<size_t>(role.role)].push_back(
            loadTerrainLayer(renderer, std::move(layerFiles[next++]), tileSize, depth, role.target));
      }
    }
  }
  if (layersLoaded) {
    renderer.setTerrainMaterial(material);
  }

  // The start: a gentle ridge top (slope under 15 degrees within 20 m)
  // 1.5 km east of the Napf summit, looking at it. Sample assets from
  // tools/fetch-sample-assets.sh stand on the ground a few meters ahead.
  meridian::Camera &start = world.start;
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
  addLoneTree(renderer, options, terrain);
  if (options.placement) {
    placeScenery(renderer, options, geoChannels);
  }
  // The scattered and test models stand around the ground point; the eye is
  // a person's above it.
  start.position = ground(0.0f, 0.0f) + meridian::Vec3{0.0f, 1.7f, 0.0f};
  return world;
}

// The forest rule against a canopy truth (tools/canopy-truth.py): a cell is
// forest when the rule's mean density over a 4x4 grid of points in it is at
// least one half. Prints precision, recall and F1 of the forest class, and
// Cohen's kappa: agreement beyond chance, the one to judge by when the truth
// is mostly forest (calling everything forest scores F1 0.82 on the relief
// patch, kappa 0).
int scoreForest(const WorldOptions &options, const std::filesystem::path &truthPath) {
  const auto heightPath = options.terrainPath.value_or(
      assets() / "terrain" / "napf.height");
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
  std::ifstream file(truthPath, std::ios::binary);
  uint32_t header[3] = {};
  file.read(reinterpret_cast<char *>(header), sizeof(header));
  const auto [columns, rows, cell] = header;
  std::vector<uint8_t> truth(size_t{columns} * rows);
  file.read(reinterpret_cast<char *>(truth.data()), static_cast<std::streamsize>(truth.size()));
  if (!file || columns * cell != field.width || rows * cell != field.height) {
    std::fprintf(stderr, "%s does not match the heightfield\n",
                 truthPath.c_str());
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
