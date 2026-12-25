#include <meridian/forest/forest.h>
#include <meridian/forest/growth.h>

#include "../terrain/placed_noise.h"

#include <meridian/core/log.h>
#include <meridian/world/key.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <tuple>

namespace meridian {

namespace {

using placed::mixKeys;

// The square of the 1 m grid a tree is named by.
std::pair<int32_t, int32_t> squareOf(const StandingTree &tree) { return {static_cast<int32_t>(std::floor(tree.x)), static_cast<int32_t>(std::floor(tree.z))}; }

// How far a value lies outside a range.
float outside(const std::array<float, 2> &range, float value) { return std::max({range[0] - value, value - range[1], 0.0f}); }

// One of the shapes that suit a tree best, by chance.
uint8_t shapeFor(const TreeSpecies &species, float height, float crowded, float cold, bool dead, uint32_t key) {
  constexpr float kAsWell = 1e-4f;
  const bool some = std::ranges::any_of(species.shapes, [&](const TreeShape &shape) { return shape.dead == dead; });
  std::vector<float> off;
  for (const TreeShape &shape : species.shapes) {
    // Height first: a tree stretched to twice its size is worse than one from another wood.
    off.push_back(some && shape.dead != dead ? INFINITY : 4.0f * outside(shape.heights, height) / std::max(height, 0.5f) + outside(shape.crowded, crowded) + 0.01f * outside(shape.cold, cold));
  }
  const float best = off.empty() ? 0.0f : std::ranges::min(off);
  float sum = 0.0f;
  for (size_t i = 0; i < off.size(); ++i) {
    sum += off[i] <= best + kAsWell ? species.shapes[i].often : 0.0f;
  }
  float pick = placed::chance(key, 2) * sum;
  for (size_t i = 0; i < off.size(); ++i) {
    if (off[i] <= best + kAsWell && (pick -= species.shapes[i].often) <= 0.0f) {
      return static_cast<uint8_t>(i);
    }
  }
  return 0;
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
  const auto start = std::chrono::steady_clock::now();
  std::vector<StandingTree> standing = trees.survey.empty() ? grownTrees(*land, species) : surveyedTrees(readTreeSurvey(land->assets() / trees.survey), trees);
  land->growUnder(underTrees(*land, standing));
  auto forest = std::make_shared<const Forest>(std::move(land), std::move(species), std::move(standing));
  log(LogLevel::Info, "forest", "%zu trees %s, in %zu cells, %.2f s", forest->trees_.size(), trees.survey.empty() ? "grew" : "surveyed", forest->spans_.size(),
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  return forest;
}

std::vector<UnderTrees> underTrees(const Land &land, std::span<const StandingTree> trees) {
  const GroundCover &ground = land.cover();
  const uint32_t width = ground.farWidth(), height = ground.farHeight();
  const float spacing = ground.farSpacing();
  std::vector<UnderTrees> all;
  std::vector<int> of; // of each species, its number in `all`
  for (const PlaceTree &tree : land.place().trees->species) {
    auto found = std::ranges::find(all, tree.under, &UnderTrees::cover);
    if (!tree.under.empty() && found == all.end()) {
      all.push_back({tree.under, std::vector<uint8_t>(size_t{width} * height)});
      found = all.end() - 1;
    }
    of.push_back(tree.under.empty() ? -1 : static_cast<int>(found - all.begin()));
  }
  for (const StandingTree &tree : trees) {
    if (of[tree.kind] < 0) {
      continue;
    }
    std::vector<uint8_t> &share = all[static_cast<size_t>(of[tree.kind])].share;
    // What falls from a crown lies as wide as it and somewhat further, thickest by the trunk; a small tree hasn't
    // stood long enough for much.
    const float reach = 0.6f * 0.01f * static_cast<float>(tree.width) + 0.5f, most = 0.85f * std::clamp(0.01f * static_cast<float>(tree.height) / 8.0f, 0.1f, 1.0f);
    const float u = tree.x / spacing + 0.5f * static_cast<float>(width) - 0.5f, v = tree.z / spacing + 0.5f * static_cast<float>(height) - 0.5f, wide = reach / spacing + 0.7f;
    for (int j = std::max(static_cast<int>(std::ceil(v - wide)), 0); j <= std::min(static_cast<int>(v + wide), static_cast<int>(height) - 1); ++j) {
      for (int i = std::max(static_cast<int>(std::ceil(u - wide)), 0); i <= std::min(static_cast<int>(u + wide), static_cast<int>(width) - 1); ++i) {
        const float away = std::hypot(static_cast<float>(i) - u, static_cast<float>(j) - v) / wide;
        const float falls = most * std::max(1.0f - away * away, 0.0f);
        uint8_t &there = share[static_cast<size_t>(j) * width + static_cast<size_t>(i)];
        there = static_cast<uint8_t>(std::lround(255.0f - (255.0f - static_cast<float>(there)) * (1.0f - falls))); // under two crowns lies more
      }
    }
  }
  return all;
}

std::vector<StandingTree> surveyedTrees(const TreeSurvey &survey, const PlaceTrees &place) {
  std::vector<int> of(survey.kinds.size(), -1);
  for (size_t i = 0; i < place.species.size(); ++i) {
    const std::string &name = place.species[i].surveyed;
    const auto kind = std::ranges::find(survey.kinds, name);
    if (kind == survey.kinds.end()) {
      throw std::runtime_error("the survey knows no \"" + name + "\"");
    }
    int &one = of[static_cast<size_t>(kind - survey.kinds.begin())];
    if (one >= 0) {
      throw std::runtime_error("two trees for the survey's \"" + name + "\"");
    }
    one = static_cast<int>(i);
  }
  std::vector<StandingTree> trees;
  for (StandingTree tree : survey.trees) {
    if (of[tree.kind] >= 0) {
      tree.kind = static_cast<uint16_t>(of[tree.kind]);
      trees.push_back(tree);
    }
  }
  return trees;
}

std::vector<StandingTree> grownTrees(const Land &land, std::span<const TreeSpecies> species) {
  const PlaceTrees &place = land.place().trees.value();
  std::vector<int> layers;
  for (size_t s = 0; s < species.size(); ++s) {
    if (!species[s].life) {
      throw std::runtime_error(species[s].id + " has no \"life\": it can't grow without a survey");
    }
    layers.push_back(place.species[s].layer);
  }
  const TreeGrowth growth(StandMap::of(land, species, layers, place.open), land.levels(), land.place().habitat.treeline, species, layers);
  const Heightfield &heights = land.heights();
  const float halfX = 0.5f * heights.spacing * static_cast<float>(heights.width), halfZ = 0.5f * heights.spacing * static_cast<float>(heights.height);
  const Forest::Cell first = Forest::cellAt(-halfX, -halfZ), last = Forest::cellAt(halfX, halfZ);
  const int across = last.i - first.i + 1, down = last.j - first.j + 1;
  std::vector<std::vector<StandingTree>> cells(static_cast<size_t>(across) * static_cast<size_t>(down));
  placed::inParallel(static_cast<int>(cells.size()), [&](int k) {
    cells[static_cast<size_t>(k)] = growth.square(static_cast<float>(first.i + k % across) * Forest::kCell, static_cast<float>(first.j + k / across) * Forest::kCell, Forest::kCell);
  });
  std::vector<StandingTree> all;
  for (const std::vector<StandingTree> &cell : cells) {
    all.insert(all.end(), cell.begin(), cell.end());
  }
  return all;
}

Forest::Forest(std::shared_ptr<const Land> land, std::vector<TreeSpecies> species, std::vector<StandingTree> trees)
    : land_(std::move(land)), species_(std::move(species)), trees_(std::move(trees)) {
  const std::string &name = land_->place().name;
  if (land_->place().trees.value().species.size() != species_.size() || species_.size() > 255) {
    throw std::runtime_error(name + ": needs a species for each of its trees, 255 at most");
  }
  // Only what can stand here, cell by cell.
  const Heightfield &heights = land_->heights();
  const float halfX = 0.5f * heights.spacing * static_cast<float>(heights.width) - 2.0f, halfZ = 0.5f * heights.spacing * static_cast<float>(heights.height) - 2.0f;
  std::erase_if(trees_, [&](const StandingTree &tree) { return tree.kind >= species_.size() || std::abs(tree.x) > halfX || std::abs(tree.z) > halfZ || tree.height == 0; });
  const auto order = [](const StandingTree &tree) {
    const Cell cell = cellAt(tree.x, tree.z);
    const auto [i, j] = squareOf(tree);
    return std::tuple{cell.j, cell.i, j, i};
  };
  std::ranges::sort(trees_, {}, order);
  if (std::ranges::adjacent_find(trees_, {}, order) != trees_.end()) {
    throw std::runtime_error(name + ": two trees in one square metre: they would share a name");
  }
  for (uint32_t i = 0; i < trees_.size(); ++i) {
    const Cell cell = cellAt(trees_[i].x, trees_[i].z);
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
    const StandingTree &from = trees_[k];
    const size_t of = from.kind;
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
    tree.state = from.dead != 0 ? TreeState::Dead : TreeState::Alive;
    tree.crowded = from.crowded;
    tree.shape = shapeFor(species_[of], 0.01f * static_cast<float>(from.height), static_cast<float>(from.crowded) / 255.0f, foot.y - land_->place().habitat.treeline, from.dead != 0, key);
  }
  return trees;
}

} // namespace meridian
