#include <meridian/forest/forest.h>

#include "../terrain/placed_noise.h"

#include <meridian/core/log.h>
#include <meridian/world/key.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace meridian {

namespace {

using placed::mixKeys;

// The square of the 1 m grid a tree is named by.
std::pair<int32_t, int32_t> squareOf(const SurveyedTree &tree) { return {static_cast<int32_t>(std::floor(tree.x)), static_cast<int32_t>(std::floor(tree.z))}; }

// Of the shapes that can stand for so tall a tree one by chance; if none can, the nearest.
uint8_t shapeFor(const TreeSpecies &species, float height, uint32_t key) {
  uint32_t fitting = 0;
  size_t nearest = 0;
  float off = INFINITY;
  for (size_t i = 0; i < species.shapes.size(); ++i) {
    const auto [low, high] = species.shapes[i].heights;
    fitting += height >= low && height < high ? 1 : 0;
    if (const float d = std::max(low - height, height - high); d < off) {
      off = d;
      nearest = i;
    }
  }
  if (fitting == 0) {
    return static_cast<uint8_t>(nearest);
  }
  uint32_t which = mixKeys(key, 2) % fitting;
  for (size_t i = 0;; ++i) {
    const auto [low, high] = species.shapes[i].heights;
    if (height >= low && height < high && which-- == 0) {
      return static_cast<uint8_t>(i);
    }
  }
}

// The place on the finest ground nearest to straight over or under (x, z). The land's surface stands
// out from the smooth land along LandFrame::out, level where it is steep: what is over a place there
// grew out of another one, which is sought here.
Vec3 onGround(const Land &land, float x, float z, RockFace::Memory &memory) {
  constexpr float kNear = 0.01f; // m
  constexpr int kMost = 12;
  Vec3 best;
  float bestOff = INFINITY, step = 1.0f;
  float fromX = x, fromZ = z;
  for (int i = 0; i < kMost; ++i) {
    const LandFrame frame = landFrame(land.levels(), fromX, fromZ, 0.0f);
    const Vec3 there = Vec3{fromX, frame.land, fromZ} + frame.out * land.cover().at(fromX, fromZ, land.levels(), frame, 0.05f, memory).height;
    const float off = std::hypot(there.x - x, there.z - z);
    if (off < bestOff) {
      bestOff = off;
      best = there;
    } else {
      step *= 0.6f; // over a ledge's edge and back
    }
    if (bestOff < kNear) {
      break;
    }
    fromX += step * (x - there.x);
    fromZ += step * (z - there.z);
  }
  return best;
}

} // namespace

Forest::Cell Forest::cellAt(float x, float z) { return {static_cast<int32_t>(std::floor(x / kCell)), static_cast<int32_t>(std::floor(z / kCell))}; }

std::shared_ptr<const Forest> Forest::open(std::shared_ptr<const Land> land, const std::filesystem::path &place) {
  if (!land->described() || !land->place().trees) {
    return nullptr;
  }
  const PlaceTrees &trees = *land->place().trees;
  const std::map<std::string, TreeSpecies> all = readSpecies(place.parent_path().parent_path() / "trees");
  std::vector<TreeSpecies> species;
  for (const PlaceTree &entry : trees.species) {
    auto found = all.find(entry.tree);
    if (found == all.end()) {
      found = std::ranges::find_if(all, [&](const auto &one) { return std::ranges::find(one.second.was, entry.tree) != one.second.was.end(); });
    }
    if (found == all.end()) {
      throw std::runtime_error(place.string() + ": there is no tree called " + entry.tree);
    }
    species.push_back(found->second);
  }
  TreeSurvey survey = readTreeSurvey(land->assets() / trees.survey);
  auto forest = std::make_shared<const Forest>(std::move(land), std::move(species), std::move(survey));
  size_t standing = 0;
  for (const Span &span : forest->spans_) {
    standing += span.count;
  }
  log(LogLevel::Info, "forest", "%zu trees of %zu surveyed, in %zu cells (%s)", standing, forest->survey_.trees.size(), forest->spans_.size(), forest->survey_.source.c_str());
  return forest;
}

Forest::Forest(std::shared_ptr<const Land> land, std::vector<TreeSpecies> species, TreeSurvey survey)
    : land_(std::move(land)), species_(std::move(species)), survey_(std::move(survey)), of_(survey_.kinds.size(), -1) {
  const std::string &name = land_->place().name;
  const std::vector<PlaceTree> &entries = land_->place().trees.value().species;
  if (entries.size() != species_.size() || species_.size() > 255) {
    throw std::runtime_error(name + ": needs a species for each of its trees, 255 at most");
  }
  for (size_t i = 0; i < entries.size(); ++i) {
    const auto kind = std::ranges::find(survey_.kinds, entries[i].surveyed);
    if (kind == survey_.kinds.end()) {
      throw std::runtime_error(name + ": its survey knows no \"" + entries[i].surveyed + "\"");
    }
    int &of = of_[static_cast<size_t>(kind - survey_.kinds.begin())];
    if (of >= 0) {
      throw std::runtime_error(name + ": two trees for the survey's \"" + entries[i].surveyed + "\"");
    }
    of = static_cast<int>(i);
  }
  // Only what can stand here, cell by cell.
  const Heightfield &heights = land_->heights();
  const float halfX = 0.5f * heights.spacing * static_cast<float>(heights.width) - 2.0f, halfZ = 0.5f * heights.spacing * static_cast<float>(heights.height) - 2.0f;
  std::erase_if(survey_.trees, [&](const SurveyedTree &tree) { return of_[tree.kind] < 0 || std::abs(tree.x) > halfX || std::abs(tree.z) > halfZ || tree.height == 0; });
  const auto order = [](const SurveyedTree &tree) {
    const Cell cell = cellAt(tree.x, tree.z);
    const auto [i, j] = squareOf(tree);
    return std::tuple{cell.j, cell.i, j, i};
  };
  std::ranges::sort(survey_.trees, {}, order);
  if (std::ranges::adjacent_find(survey_.trees, {}, order) != survey_.trees.end()) {
    throw std::runtime_error(name + ": two surveyed trees in one square metre: they would share a name");
  }
  for (uint32_t i = 0; i < survey_.trees.size(); ++i) {
    const Cell cell = cellAt(survey_.trees[i].x, survey_.trees[i].z);
    if (spans_.empty() || spans_.back().cell != cell) {
      spans_.push_back({cell, i, 0});
    }
    ++spans_.back().count;
  }
}

std::vector<Forest::Cell> Forest::cells() const {
  std::vector<Cell> cells;
  cells.reserve(spans_.size());
  for (const Span &span : spans_) {
    cells.push_back(span.cell);
  }
  return cells;
}

const Forest::Span *Forest::spanOf(Cell cell) const {
  const auto row = [](Cell c) { return std::pair{c.j, c.i}; };
  const auto span = std::ranges::lower_bound(spans_, row(cell), {}, [&](const Span &s) { return row(s.cell); });
  return span == spans_.end() || span->cell != cell ? nullptr : &*span;
}

uint32_t Forest::count(Cell cell) const {
  const Span *const span = spanOf(cell);
  return span != nullptr ? span->count : 0;
}

std::vector<TreeRecord> Forest::cell(Cell cell) const {
  std::vector<TreeRecord> trees;
  const Span *const span = spanOf(cell);
  if (span == nullptr) {
    return trees;
  }
  trees.reserve(span->count);
  RockFace::Memory memory;
  for (uint32_t k = span->first; k < span->first + span->count; ++k) {
    const SurveyedTree &from = survey_.trees[k];
    const auto of = static_cast<size_t>(of_[from.kind]);
    const auto [i, j] = squareOf(from);
    const int layer = land_->place().trees->species[of].layer;
    const uint32_t key = mixKeys(static_cast<uint32_t>(i), static_cast<uint32_t>(j), static_cast<uint32_t>(layer));
    const Vec3 foot = onGround(*land_, from.x, from.z, memory);
    TreeRecord &tree = trees.emplace_back();
    tree.key = keyOf(LandSquare{layer, i, j}).value;
    tree.x = foot.x;
    tree.y = foot.y;
    tree.z = foot.z;
    tree.height = from.height;
    tree.width = from.width;
    tree.turn = static_cast<uint16_t>(mixKeys(key, 1));
    tree.species = static_cast<uint8_t>(of);
    tree.shape = shapeFor(species_[of], 0.01f * static_cast<float>(from.height), key);
  }
  return trees;
}

} // namespace meridian
