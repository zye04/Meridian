#include <meridian/terrain/place.h>

#include "land_json.h"

#include <meridian/core/log.h>

#include <algorithm>
#include <set>
#include <stdexcept>

namespace meridian {

Place readPlace(const std::filesystem::path &path) {
  Place place = readJson<Place>(path);
  if (place.heights.empty() || place.rock.empty()) {
    throw std::runtime_error(path.string() + ": a place needs \"heights\" and a \"rock\"");
  }
  return place;
}

std::map<std::string, Kind> readKinds(const std::filesystem::path &folder) {
  std::map<std::string, Kind> kinds;
  std::vector<std::filesystem::path> files;
  for (const auto &entry : std::filesystem::directory_iterator(folder)) {
    if (entry.path().extension() == ".json") {
      files.push_back(entry.path());
    }
  }
  std::ranges::sort(files);
  for (const std::filesystem::path &file : files) {
    Kind kind = readJson<Kind>(file);
    if (kind.id.empty() || kind.model.empty()) {
      throw std::runtime_error(file.string() + ": a kind needs an \"id\" and a \"model\"");
    }
    checkOrigin(kind.origin, file.string());
    const std::string id = kind.id;
    if (!kinds.emplace(id, std::move(kind)).second) {
      throw std::runtime_error(file.string() + ": there is another kind called " + id);
    }
  }
  return kinds;
}

void checkOrigin(const Origin &origin, const std::string &where) {
  static const std::set<std::string> kLicences{"cc0", "credit", "ship-only", "own", "check"};
  if (origin.from.empty() || !kLicences.contains(origin.licence)) {
    throw std::runtime_error(where + ": needs an \"origin\": where it is \"from\", and its \"licence\", one of cc0, credit, ship-only, own, check");
  }
}

GroundRecipe groundOf(const Place &place, const std::map<std::string, Kind> &kinds) {
  const auto find = [&](const std::string &id) -> const Kind & {
    if (const auto found = kinds.find(id); found != kinds.end()) {
      return found->second;
    }
    for (const auto &[now, kind] : kinds) {
      if (std::ranges::find(kind.was, id) != kind.was.end()) {
        log(LogLevel::Info, "land", "%s: %s is called %s now", place.name.c_str(), id.c_str(), now.c_str());
        return kind;
      }
    }
    throw std::runtime_error(place.name + ": there is no kind called " + id);
  };
  GroundRecipe recipe;
  recipe.rock = place.rock;
  recipe.rockSteepness = place.rockSteepness;
  recipe.rest = place.rest;
  recipe.streamFrom = place.streamFrom;
  recipe.streamWidth = place.streamWidth;
  recipe.layers = place.layers;
  recipe.habitat = place.habitat;
  recipe.covers = place.covers;
  for (const PlaceStand &where : place.stands) {
    const Kind &what = find(where.kind);
    GroundStand &stand = recipe.stands.emplace_back();
    stand.layer = where.layer;
    stand.name = what.id;
    stand.models = what.model;
    stand.only = what.only;
    stand.levels = what.levels;
    stand.blades = what.blades;
    if (!what.blades.empty() && (what.blades.size() != static_cast<size_t>(what.levels) || !std::ranges::is_sorted(what.blades) || !(what.blades.front() > 0.0f))) {
      throw std::runtime_error(what.id + ": \"blades\" has one width for each of its \"levels\", from narrow to broad");
    }
    stand.solid = what.solid;
    stand.every = where.every;
    stand.often = where.often;
    stand.size = what.size;
    stand.sunk = what.sunk;
    stand.upright = what.upright;
    stand.tilt = what.tilt;
    stand.clump = where.clump;
    stand.tint = what.tint;
    stand.vary = what.vary;
    stand.by = where.by.empty() ? "" : find(where.by).id;
    stand.beside = where.beside;
    stand.sway = what.sway;
    stand.uneven = what.uneven;
    stand.ofRock = what.ofRock;
    stand.steepness = where.steepness;
    stand.debris = where.debris;
    stand.water = where.water;
    stand.stream = where.stream;
    stand.altitude = where.altitude;
    stand.covers = where.covers;
    stand.buried = where.buried;
  }
  checkLayers(recipe.stands, place.name, place.trees);
  return recipe;
}

void checkLayers(const std::vector<GroundStand> &stands, const std::string &where, const std::optional<PlaceTrees> &trees) {
  constexpr int kMost = 32767; // 15 bits of a key
  std::set<int> layers;
  const auto take = [&](int layer, const std::string &name) {
    if (layer < 0) {
      throw std::runtime_error(where + ": " + name + " needs a \"layer\", a number of its own for ever");
    }
    if (layer > kMost || !layers.insert(layer).second) {
      throw std::runtime_error(where + ": " + name + " has the layer " + std::to_string(layer) + ", which is another's or over " + std::to_string(kMost));
    }
  };
  for (const GroundStand &stand : stands) {
    take(stand.layer, stand.models);
  }
  if (trees) {
    for (const PlaceTree &tree : trees->species) {
      take(tree.layer, tree.tree);
    }
  }
}

} // namespace meridian
