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
  static const std::set<std::string> kLicences{"cc0", "credit", "ship-only", "own", "check"};
  for (const std::filesystem::path &file : files) {
    Kind kind = readJson<Kind>(file);
    if (kind.id.empty() || kind.model.empty()) {
      throw std::runtime_error(file.string() + ": a kind needs an \"id\" and a \"model\"");
    }
    if (kind.origin.from.empty() || !kLicences.contains(kind.origin.licence)) {
      throw std::runtime_error(file.string() + ": needs an \"origin\": where it is \"from\", and its \"licence\", one of cc0, credit, ship-only, own, check");
    }
    const std::string id = kind.id;
    if (!kinds.emplace(id, std::move(kind)).second) {
      throw std::runtime_error(file.string() + ": there is another kind called " + id);
    }
  }
  return kinds;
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
  for (const PlaceStand &where : place.stands) {
    const Kind &what = find(where.kind);
    GroundStand &stand = recipe.stands.emplace_back();
    stand.layer = where.layer;
    stand.name = what.id;
    stand.models = what.model;
    stand.only = what.only;
    stand.levels = what.levels;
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
  }
  checkLayers(recipe.stands, place.name);
  return recipe;
}

void checkLayers(const std::vector<GroundStand> &stands, const std::string &where) {
  constexpr int kMost = 32767; // 15 bits of a key
  std::set<int> layers;
  for (const GroundStand &stand : stands) {
    if (stand.layer < 0) {
      throw std::runtime_error(where + ": " + stand.models + " needs a \"layer\", a number of its own for ever");
    }
    if (stand.layer > kMost || !layers.insert(stand.layer).second) {
      throw std::runtime_error(where + ": " + stand.models + " has the layer " + std::to_string(stand.layer) + ", which is another's or over " + std::to_string(kMost));
    }
  }
}

} // namespace meridian
