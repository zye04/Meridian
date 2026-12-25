#pragma once

// The world as it is written down (content/): places, kinds and rocks, as text in the repository.
//   content/kinds/*.json   what a kind of stone or plant is, wherever it stands
//   content/rocks/*.json   how a kind of rock is built (terrain/rock.h)
//   content/trees/*.json   what a kind of tree is (forest/species.h)
//   content/places/*.json  a piece of land: its heights, what lies on it, and which kinds stand where
// Heavy files (heights, models, scans) are in the assets, and named from there. A field nobody
// knows is an error, not ignored: a typing mistake would only look like a weak effect.

#include <meridian/terrain/ground_cover.h>
#include <meridian/terrain/rock.h>

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace meridian {

// Where something came from, and what may be done with it.
struct Origin {
  std::string from; // "own", "fab", "poly-haven", ...
  std::string name, url;
  // "cc0": may be given away. "credit": with its author's name. "ship-only": inside a game, never
  // as files. "own". "check": not known yet, and in no build that leaves this machine.
  std::string licence;
  std::string note;
};

struct Kind {
  std::string id;               // for ever: "plant.bilberry". Saves and places name it by this
  std::vector<std::string> was; // earlier names, still understood
  std::string model;            // a glTF. Each of its meshes is a shape of it
  std::vector<int> only;        // which of them; none: all
  int levels = 1;               // so many of them in a row are one shape, ever simpler
  std::vector<float> blades;    // GroundStand::blades
  bool solid = false;           // stops who walks into it
  // As in GroundStand.
  std::array<float, 2> size{1.0f, 1.0f};
  float sunk = 0.0f, upright = 0.0f, tilt = 0.0f;
  std::array<float, 3> tint{1.0f, 1.0f, 1.0f};
  float vary = 0.0f, sway = 0.0f, uneven = 0.0f;
  bool ofRock = false;
  Origin origin;
};

// Which kind stands where in a place, by the land's causes.
struct PlaceStand {
  int layer = -1; // GroundStand::layer
  std::string kind;
  float every = 1.0f, often = 1.0f;
  std::array<float, 2> clump{10.0f, 0.0f};
  std::string by; // the kind of large stones that is in its way
  float beside = 0.0f;
  CauseRange steepness = kAnyCause, debris = kAnyCause, water = kAnyCause, stream = kAnyCause, altitude = kAnyCause;
  CoverShares covers; // the plant covers it belongs to
  CoverShares buried; // GroundStand::buried
};

// Which trees a place has (forest/forest.h). Their layers are numbers of the place's like all others.
struct PlaceTree {
  int layer = -1;
  std::string tree;     // content/trees
  std::string surveyed; // only with a survey: what that calls it, such as "needles"
  std::string under;    // which of the place's covers lives under it (PlantCover::crowns); none: the same as beside it
};
struct PlaceTrees {
  std::string survey;  // surveys/X.trees in the assets: these trees and no others. None: they grow by what their species like (forest/stand_map.h)
  float open = 1.0f;   // how strong open ground is against them all: a dry or grazed place has more of it
  std::vector<PlaceTree> species;
};

struct Place {
  std::string name;
  std::string heights;                        // X.height
  float aboveSea = 0.0f;                      // so high the heights' zero lies above the sea, m: how thin the air is
  std::optional<std::array<float, 5>> start;  // where one stands at first: x, y, z, yaw, pitch
  std::string rock;                           // content/rocks
  std::array<float, 2> rockSteepness{45.0f, 57.0f}, rest{24.0f, 38.0f}; // as in GroundRecipe, like the rest
  float streamFrom = 0.4f, streamWidth = 2.4f;
  Habitat habitat;                // the climate, for its plants
  std::vector<PlantCover> covers; // the communities they live in (plant_cover.h)
  std::vector<GroundLayer> layers;
  std::vector<PlaceStand> stands;
  std::optional<PlaceTrees> trees;
};

// Throw std::runtime_error with the file and what is wrong with it.
Place readPlace(const std::filesystem::path &path);
std::map<std::string, Kind> readKinds(const std::filesystem::path &folder); // by id
// The two together, as the land is made from it.
GroundRecipe groundOf(const Place &place, const std::map<std::string, Kind> &kinds);
// Every number a place gives its layers is there once and fits a key; else throws, naming `where`.
void checkLayers(const std::vector<GroundStand> &stands, const std::string &where, const std::optional<PlaceTrees> &trees = {});
// It says where the thing came from and its licence is one we know; else throws, naming `where`.
void checkOrigin(const Origin &origin, const std::string &where);

} // namespace meridian
