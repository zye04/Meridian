#pragma once

// The world of the game: the Napf's terrain, its ground materials, the
// forest and the meadow, and the test models. Built once, at load.

#include <meridian/core/camera.h>
#include <meridian/renderer/renderer.h>
#include <meridian/terrain/land.h>

#include <filesystem>
#include <optional>
#include <string>

// Which variants make the forest (--forest-picks). All: every forest-grown
// variant at 6 m (poles among broad crowns). Open: the broad, dense,
// round-crowned variants only (the closed canopy seen from above), spaced so
// neighbouring crowns touch. Domes: the closed, dome-crowned ones of those
// (leaf area index 4.3-4.8, no tiered or lobed crowns).
enum class ForestPicks { All, Open, Domes };

struct WorldOptions {
  // --place NAME|FILE.json: a place of content/places. It is path traced and has everything it needs
  // of its own, so none of the rest here applies but --lone-tree.
  std::optional<std::filesystem::path> placePath;
  // --terrain FILE: the heightfield (default assets/terrain/napf.height).
  std::optional<std::filesystem::path> terrainPath;
  // --tree-palette NAME|none: the Megascans Trees cooked with that leaf
  // palette (assets/source/megascans/<species>-NAME,
  // tools/unreal/cook_palette.sh); none, the original cooks.
  std::string treePalette = "light1";
  ForestPicks forestPicks = ForestPicks::All;
  // --plant FILE: this glTF (under assets/) in place of every tree, to look
  // at any plant; --plant-variants: each of its draw items is a plant.
  std::string plant;
  bool plantVariants = false;
  // --forest-rule real|clearings: where the forest grows (forestRule).
  bool forestClearings = false;
  // --forest-footprint: the forest layer's spacing at full density, m; 0 = the
  // picks' own (PickedForest).
  float forestFootprint = 0.0f;
  // --lone-tree PATH X Z (test view): one model from assets/ on the ground.
  struct LoneTree {
    std::string path;
    float x, z;
  };
  std::optional<LoneTree> loneTree;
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
  // Trees are hidden by default (--trees): no tree prototypes, no forest
  // or lone-tree layers, no forest floor in the terrain material.
  bool trees = false;
  // Distant forest cells as voxels; off draws every tree (for A/B).
  bool farField = true;
  // --grass blades: the ground-cover generator's blades.
  bool grass = false;
  // --grass-tint: replaces the grass's own tint (look A/B).
  std::optional<meridian::Vec3> grassTint;
  // --sward-tint: multiplies the far meadow's colour (the sward and the grass
  // ground under it) but not the blades (look A/B).
  meridian::Vec3 swardTint = {1.0f, 1.0f, 1.0f};
  // --grass-trunk on: the meadow's grass and sward reach the trunks of lone and
  // edge trees; the forest path and floor start under closed canopy.
  bool grassTrunk = false;
  // --grass-banks on: the sward's grass mat holds on slopes up to where the
  // ground turns to rock (kRockNormalY), so cut banks and gully walls stay green.
  bool grassBanks = false;
};

struct World {
  std::shared_ptr<const meridian::Land> land;
  meridian::Camera start;
};

// Loads everything into the renderer.
World buildWorld(meridian::Renderer &renderer, const WorldOptions &options);

// --score-forest FILE: the forest rule against a canopy truth. Returns the
// program's exit code.
int scoreForest(const WorldOptions &options, const std::filesystem::path &truth);
