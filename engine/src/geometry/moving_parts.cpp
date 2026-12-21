// How a mesh becomes moving parts. Vertices are gathered into small cells
// per connected piece; a shortest path from the ground along the surface
// (and across small gaps, since exporters leave branches as loose pieces)
// gives every cell its distance along the plant. Cells at the same distance
// that touch are one slice of one branch: the slices form the skeleton.
// Each slice's thickness and the leaf area beyond it give its stiffness.
#include <meridian/geometry/moving_parts.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <unordered_map>

namespace meridian {
namespace {

constexpr uint32_t kNone = ~0u;
constexpr float kPi = 3.14159265f;
constexpr float kInfinity = std::numeric_limits<float>::infinity();

// Green wood (Niklas 1992, Plant Biomechanics: 5-12 GPa, 800-1100 kg/m^3).
constexpr float kYoungsModulus = 8e9f;
constexpr float kWoodDensity = 900.0f;
constexpr float kLeafMass = 0.2f; // kg per m^2 of leaf, fresh
// Randomly turned leaves face the wind with half their area.
constexpr float kLeafDragShare = 0.5f;
// Drag coefficient of a crown's silhouette in a moderate wind, its gaps
// included (Mayhead 1973, Vollsinger et al. 2005: 0.2-0.5).
constexpr float kCrownDrag = 0.35f;
// Sapwood per leaf area (Huber value, broadleaves about 2e-4): what a branch
// must at least measure to feed its leaves. Exported twigs are often thinner.
constexpr float kHuberValue = 2e-4f;
// A stretch of branch up to this many radii long moves as one piece.
constexpr float kSlender = 20.0f;
// How far a sleeve reaches back over the cut, in radii.
constexpr float kSleeve = 1.5f;

struct Groups {
  std::vector<uint32_t> parent;
  explicit Groups(size_t n) : parent(n) { std::iota(parent.begin(), parent.end(), 0u); }
  uint32_t find(uint32_t a) {
    while (parent[a] != a) {
      a = parent[a] = parent[parent[a]];
    }
    return a;
  }
  void join(uint32_t a, uint32_t b) {
    a = find(a);
    b = find(b);
    parent[std::max(a, b)] = std::min(a, b);
  }
};

uint64_t mix(uint64_t h) {
  h ^= h >> 33;
  h *= 0xff51afd7ed558ccdull;
  h ^= h >> 33;
  h *= 0xc4ceb9fe1a85ec53ull;
  return h ^ (h >> 33);
}

struct Hash {
  size_t operator()(uint64_t v) const { return mix(v); }
};

struct PositionKey {
  uint32_t x, y, z;
  bool operator==(const PositionKey &) const = default;
};
struct PositionHash {
  size_t operator()(const PositionKey &k) const {
    return mix(uint64_t{k.x} << 32 | k.y) ^ mix(k.z + 0x9e3779b97f4a7c15ull);
  }
};

// 21 bits per axis; cells are at least a millionth of the plant.
uint64_t cellKey(int x, int y, int z) {
  const auto part = [](int v) { return uint64_t(v + (1 << 20)) & 0x1FFFFF; };
  return part(x) | part(y) << 21 | part(z) << 42;
}

struct Node { // a cell of one connected piece
  Vec3 position;
  uint32_t count = 0;
  uint32_t piece = 0;
  bool leaf = false;
  float distance = kInfinity;
  uint32_t previous = kNone;
  uint32_t slice = kNone;
};

struct Slice {
  Vec3 centre;
  uint32_t count = 0; // wood cells
  float start = kInfinity;
  uint32_t first = kNone; // the cell the path enters by
  uint32_t parent = kNone;
  uint32_t mainChild = kNone;
  float radius = 0.0f;
  bool wood = false;
  // It and all beyond it.
  float drag = 0.0f, mass = 0.0f, end = 0.0f, leafArea = 0.0f;
  Vec3 load; // drag-weighted position sum
  float spread = 0.0f; // drag-weighted squared position sum
  uint32_t part = 0, axis = 0;
};

} // namespace

MovingParts splitMovingParts(std::span<const MeshData> meshes, std::span<const uint8_t> foliage,
                             uint32_t maxParts) {
  if (foliage.size() != meshes.size() || maxParts == 0 || maxParts > 65534) {
    throw std::runtime_error("splitMovingParts: bad arguments");
  }
  MovingParts result;
  result.parts.push_back({});
  for (const MeshData &mesh : meshes) {
    result.partOfTriangle.emplace_back(mesh.indices.size() / 3, uint16_t{0});
  }

  // Weld by position over all meshes, then find the connected pieces.
  std::vector<Vec3> points;
  std::vector<uint8_t> pointLeaf;
  std::vector<std::vector<uint32_t>> corners(meshes.size()); // per index: its point
  {
    std::unordered_map<PositionKey, uint32_t, PositionHash> welded;
    for (size_t m = 0; m < meshes.size(); ++m) {
      std::vector<uint32_t> pointOf(meshes[m].vertices.size(), kNone);
      corners[m].reserve(meshes[m].indices.size());
      for (uint32_t index : meshes[m].indices) {
        if (pointOf[index] == kNone) {
          const Vec3 p = meshes[m].vertices[index].position;
          // + 0.0f: -0 and 0 are one place.
          const PositionKey key{std::bit_cast<uint32_t>(p.x + 0.0f),
                                std::bit_cast<uint32_t>(p.y + 0.0f),
                                std::bit_cast<uint32_t>(p.z + 0.0f)};
          const auto [it, added] = welded.emplace(key, uint32_t(points.size()));
          if (added) {
            points.push_back(p);
            pointLeaf.push_back(1);
          }
          pointOf[index] = it->second;
        }
        pointLeaf[pointOf[index]] &= foliage[m] != 0 ? 1 : 0;
        corners[m].push_back(pointOf[index]);
      }
    }
  }
  if (points.empty()) {
    return result;
  }
  Groups pieces(points.size());
  for (const auto &mesh : corners) {
    for (size_t i = 0; i + 2 < mesh.size(); i += 3) {
      pieces.join(mesh[i], mesh[i + 1]);
      pieces.join(mesh[i], mesh[i + 2]);
    }
  }
  Vec3 low = points[0], high = points[0];
  for (const Vec3 &p : points) {
    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
  }
  const float size = std::max({high.x - low.x, high.y - low.y, high.z - low.z, 1e-3f});
  const float cell = size / 1000.0f;
  const float sliceLength = size / 70.0f;

  std::vector<Node> nodes;
  std::vector<uint32_t> nodeOf(points.size());
  std::unordered_map<uint64_t, std::vector<uint32_t>, Hash> grid; // cell -> nodes
  const auto cellOf = [&](const Vec3 &p, float edge) {
    return std::array<int, 3>{int(std::floor((p.x - low.x) / edge)),
                              int(std::floor((p.y - low.y) / edge)),
                              int(std::floor((p.z - low.z) / edge))};
  };
  bool anyWood = false;
  {
    std::unordered_map<PositionKey, uint32_t, PositionHash> found;
    for (uint32_t p = 0; p < points.size(); ++p) {
      const auto c = cellOf(points[p], cell);
      const uint64_t key = cellKey(c[0], c[1], c[2]);
      const uint32_t piece = pieces.find(p);
      const auto [it, added] = found.emplace(
          PositionKey{uint32_t(key), uint32_t(key >> 32), piece}, uint32_t(nodes.size()));
      if (added) {
        nodes.push_back({.position = {0.0f, 0.0f, 0.0f}, .piece = piece, .leaf = true});
        grid[key].push_back(it->second);
      }
      Node &node = nodes[it->second];
      node.position = node.position + points[p];
      ++node.count;
      node.leaf = node.leaf && pointLeaf[p] != 0;
      anyWood = anyWood || pointLeaf[p] == 0;
      nodeOf[p] = it->second;
    }
    for (Node &node : nodes) {
      node.position = node.position * (1.0f / float(node.count));
      node.leaf = node.leaf && anyWood; // a plant of leaves only stands on them
    }
  }

  // Mesh edges between cells, as offsets into one list.
  std::vector<std::pair<uint32_t, uint32_t>> edges;
  for (const auto &mesh : corners) {
    for (size_t i = 0; i + 2 < mesh.size(); i += 3) {
      for (int k = 0; k < 3; ++k) {
        const uint32_t a = nodeOf[mesh[i + k]], b = nodeOf[mesh[i + (k + 1) % 3]];
        if (a != b) {
          edges.emplace_back(a, b);
          edges.emplace_back(b, a);
        }
      }
    }
  }
  std::sort(edges.begin(), edges.end());
  edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
  std::vector<uint32_t> firstEdge(nodes.size() + 1, 0);
  for (const auto &[a, b] : edges) {
    ++firstEdge[a + 1];
  }
  std::partial_sum(firstEdge.begin(), firstEdge.end(), firstEdge.begin());

  // Distance along the plant. Stepping onto another piece costs extra, more
  // through leaves, so a branch is entered at its base rather than where a
  // neighbour happens to touch its tip.
  using Step = std::pair<float, uint32_t>;
  std::priority_queue<Step, std::vector<Step>, std::greater<>> queue;
  const auto reach = [&](uint32_t node, float distance, uint32_t from) {
    if (distance < nodes[node].distance) {
      nodes[node].distance = distance;
      nodes[node].previous = from;
      queue.emplace(distance, node);
    }
  };
  const auto spread = [&] {
    while (!queue.empty()) {
      const auto [distance, a] = queue.top();
      queue.pop();
      if (distance > nodes[a].distance) {
        continue;
      }
      for (uint32_t e = firstEdge[a]; e < firstEdge[a + 1]; ++e) {
        const uint32_t b = edges[e].second;
        reach(b, distance + length(nodes[b].position - nodes[a].position), a);
      }
      const auto c = cellOf(nodes[a].position, cell);
      for (int i = 0; i < 27; ++i) {
        const auto it =
            grid.find(cellKey(c[0] + i % 3 - 1, c[1] + i / 3 % 3 - 1, c[2] + i / 9 - 1));
        if (it == grid.end()) {
          continue;
        }
        for (uint32_t b : it->second) {
          if (nodes[b].piece != nodes[a].piece) {
            const float cost = nodes[a].leaf || nodes[b].leaf ? 8.0f : 3.0f;
            reach(b, distance + cost * (length(nodes[b].position - nodes[a].position) + cell), a);
          }
        }
      }
    }
  };
  for (uint32_t n = 0; n < nodes.size(); ++n) {
    if (nodes[n].position.y <= low.y + 0.01f * size && !nodes[n].leaf) {
      reach(n, 0.0f, kNone);
    }
  }
  if (queue.empty()) { // only leaves touch the ground
    const auto lowest = std::min_element(nodes.begin(), nodes.end(), [](auto &a, auto &b) {
      return std::pair(a.leaf, a.position.y) < std::pair(b.leaf, b.position.y);
    });
    reach(uint32_t(lowest - nodes.begin()), 0.0f, kNone);
  }
  spread();
  // Pieces that float free join the nearest reached cell, over ever wider
  // gaps; past the last width they hang on whatever is nearest the ground.
  for (float edge = cell * 2.0f; edge < size; edge *= 2.0f) {
    std::unordered_map<uint64_t, std::vector<uint32_t>, Hash> coarse;
    bool missing = false;
    for (uint32_t n = 0; n < nodes.size(); ++n) {
      if (nodes[n].distance == kInfinity) {
        missing = true;
      } else if (!nodes[n].leaf) {
        const auto c = cellOf(nodes[n].position, edge);
        auto &list = coarse[cellKey(c[0], c[1], c[2])];
        if (list.size() < 32) {
          list.push_back(n);
        }
      }
    }
    if (!missing) {
      break;
    }
    struct Link {
      float gap = kInfinity;
      uint32_t from = kNone, to = kNone;
    };
    std::unordered_map<uint32_t, Link> links; // per piece
    for (uint32_t n = 0; n < nodes.size(); ++n) {
      if (nodes[n].distance != kInfinity) {
        continue;
      }
      const auto c = cellOf(nodes[n].position, edge);
      for (int i = 0; i < 27; ++i) {
        const auto it =
            coarse.find(cellKey(c[0] + i % 3 - 1, c[1] + i / 3 % 3 - 1, c[2] + i / 9 - 1));
        if (it == coarse.end()) {
          continue;
        }
        for (uint32_t b : it->second) {
          const float gap = length(nodes[b].position - nodes[n].position);
          Link &link = links[nodes[n].piece];
          if (gap < link.gap) {
            link = {gap, b, n};
          }
        }
      }
    }
    for (const auto &[piece, link] : links) {
      reach(link.to, nodes[link.from].distance + 3.0f * link.gap, link.from);
    }
    spread();
  }

  // Slices: touching cells at the same distance.
  Groups same(nodes.size());
  const auto level = [&](uint32_t n) { return int(nodes[n].distance / sliceLength); };
  for (Node &node : nodes) {
    if (node.distance == kInfinity) {
      node.distance = 0.0f;
    }
  }
  for (const auto &[a, b] : edges) {
    if (level(a) == level(b)) {
      same.join(a, b);
    }
  }
  for (uint32_t n = 0; n < nodes.size(); ++n) {
    if (nodes[n].previous != kNone && level(nodes[n].previous) == level(n)) {
      same.join(n, nodes[n].previous);
    }
  }
  std::vector<Slice> slices;
  {
    std::vector<uint32_t> sliceOf(nodes.size(), kNone);
    for (uint32_t n = 0; n < nodes.size(); ++n) {
      const uint32_t root = same.find(n);
      if (sliceOf[root] == kNone) {
        sliceOf[root] = uint32_t(slices.size());
        slices.push_back({});
      }
      nodes[n].slice = sliceOf[root];
      Slice &s = slices[nodes[n].slice];
      if (!nodes[n].leaf) {
        s.centre = s.centre + nodes[n].position;
        ++s.count;
      }
      if (nodes[n].distance < s.start) {
        s.start = nodes[n].distance;
        s.first = n;
      }
      s.end = std::max(s.end, nodes[n].distance);
    }
  }
  for (Slice &s : slices) {
    s.wood = s.count > 0;
    s.centre = s.wood ? s.centre * (1.0f / float(s.count)) : nodes[s.first].position;
    const uint32_t before = nodes[s.first].previous;
    s.parent = before == kNone ? kNone : nodes[before].slice;
  }
  // The path enters every slice from a nearer one, so by start is parents
  // first.
  std::vector<uint32_t> order(slices.size());
  std::iota(order.begin(), order.end(), 0u);
  std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) {
    return std::pair(slices[a].start, a) < std::pair(slices[b].start, b);
  });

  // Thickness: the wood cells' mean distance from the slice's axis.
  {
    std::vector<Vec3> along(slices.size());
    for (uint32_t s = 0; s < slices.size(); ++s) {
      const uint32_t p = slices[s].parent;
      const Vec3 d = p == kNone ? Vec3{0.0f, 1.0f, 0.0f} : slices[s].centre - slices[p].centre;
      along[s] = length(d) > 1e-6f ? normalize(d) : Vec3{0.0f, 1.0f, 0.0f};
    }
    for (const Node &node : nodes) {
      if (!node.leaf) {
        Slice &s = slices[node.slice];
        const Vec3 d = node.position - s.centre;
        s.radius += length(d - along[node.slice] * dot(d, along[node.slice])) / float(s.count);
      }
    }
    for (Slice &s : slices) {
      s.radius = std::max(s.radius, size * 5e-5f);
    }
  }

  // What the wind pushes on, triangle by triangle, then summed towards the
  // ground.
  std::vector<float> volume(slices.size(), 0.0f);
  for (size_t m = 0; m < corners.size(); ++m) {
    for (size_t i = 0; i + 2 < corners[m].size(); i += 3) {
      const Vec3 a = points[corners[m][i]], b = points[corners[m][i + 1]],
                 c = points[corners[m][i + 2]];
      const float area = 0.5f * length(cross(b - a, c - a));
      const float drag = area * (foliage[m] ? kLeafDragShare : 1.0f / kPi);
      Slice &s = slices[nodes[nodeOf[corners[m][i]]].slice];
      const Vec3 centre = (a + b + c) * (1.0f / 3.0f);
      s.drag += drag;
      s.load = s.load + centre * drag;
      s.spread += dot(centre, centre) * drag;
      if (foliage[m]) {
        s.mass += area * kLeafMass;
        s.leafArea += area;
      } else {
        // The volume under a tube's side seen from its middle is 2/3 of the
        // tube's; offsets of several tubes in one slice cancel.
        volume[size_t(&s - slices.data())] +=
            dot(a - s.centre, cross(b - s.centre, c - s.centre)) / 6.0f;
      }
    }
  }
  for (size_t i = 0; i < slices.size(); ++i) {
    slices[i].mass += 1.5f * std::abs(volume[i]) * kWoodDensity;
  }
  for (size_t i = order.size(); i-- > 0;) {
    Slice &s = slices[order[i]];
    s.radius = std::max(s.radius, std::sqrt(s.leafArea * kHuberValue / kPi));
    if (s.parent == kNone) {
      continue;
    }
    Slice &p = slices[s.parent];
    p.drag += s.drag;
    p.mass += s.mass;
    p.leafArea += s.leafArea;
    p.load = p.load + s.load;
    p.spread += s.spread;
    p.end = std::max(p.end, s.end);
    // The branch continues in its thickest, most loaded child.
    const auto rank = [&](const Slice &c) { return c.radius * c.radius * c.drag; };
    if (s.wood && (p.mainChild == kNone || rank(slices[p.mainChild]) < rank(s))) {
      p.mainChild = order[i];
    }
  }
  const auto loadCentre = [&](const Slice &s) {
    return s.drag > 0.0f ? s.load * (1.0f / s.drag) : s.centre;
  };
  // Leaves shelter each other: many of them push like the silhouette they
  // fill (Beer's law), a sphere with the load's variance.
  const auto alone = [&](const Slice &s) {
    if (s.drag <= 0.0f) {
      return 0.0f;
    }
    const Vec3 centre = loadCentre(s);
    const float variance = std::max(s.spread / s.drag - dot(centre, centre), 0.0f);
    const float silhouette = kPi * 5.0f / 3.0f * variance + 1e-6f;
    return kCrownDrag * silhouette * (1.0f - std::exp(-s.drag / silhouette));
  };
  // And branches shelter each other: together they take what their whole
  // plant does.
  std::vector<uint32_t> stemOf(slices.size());
  for (uint32_t index : order) {
    stemOf[index] = slices[index].parent == kNone ? index : stemOf[slices[index].parent];
  }
  const auto facing = [&](const Slice &s) {
    const Slice &stem = slices[stemOf[size_t(&s - slices.data())]];
    return stem.drag > 0.0f ? std::min(alone(s), alone(stem) * s.drag / stem.drag) : 0.0f;
  };
  // Turn per newton pushing on what the slice carries (a cantilever's
  // M l / (E I), I = pi r^4 / 4).
  const auto turnPerNewton = [&](const Slice &s) {
    const float r2 = s.radius * s.radius;
    return length(loadCentre(s) - s.centre) * sliceLength /
           (kYoungsModulus * 0.25f * kPi * r2 * r2);
  };

  // A new part starts where a side branch longer than `shortest` leaves, and
  // along a branch every `shortest`, less often where it is too thick to
  // bend visibly.
  const auto assign = [&](float shortest) {
    uint32_t count = 0;
    std::vector<float> partStart;
    for (uint32_t index : order) {
      Slice &s = slices[index];
      bool starts = s.parent == kNone;
      if (!starts && s.wood) {
        const Slice &p = slices[s.parent];
        starts = s.end - s.start >= shortest &&
                 (p.mainChild != index ||
                  s.start - partStart[p.part - 1] >= std::max(shortest, kSlender * s.radius));
      }
      if (starts) {
        s.part = ++count;
        partStart.push_back(s.start);
        s.axis = s.parent != kNone && slices[s.parent].mainChild == index
                     ? slices[s.parent].axis
                     : count;
      } else {
        s.part = slices[s.parent].part;
        s.axis = slices[s.parent].axis;
      }
    }
    return count;
  };
  float few = size * 4.0f, many = sliceLength;
  if (assign(many) > maxParts) {
    for (int i = 0; i < 24; ++i) {
      const float middle = std::sqrt(few * many);
      (assign(middle) > maxParts ? many : few) = middle;
    }
    if (assign(few) > maxParts) { // more separate stems than parts
      for (Slice &s : slices) {
        s.part = (s.part - 1) % maxParts + 1;
        s.axis = s.part;
      }
    }
  }

  uint32_t count = 0;
  for (const Slice &s : slices) {
    count = std::max(count, s.part);
  }
  result.parts.resize(count + 1);
  std::vector<uint8_t> made(count + 1, 0);
  std::vector<uint32_t> startSlice(count + 1, kNone);
  for (uint32_t index : order) {
    const Slice &s = slices[index];
    MovingPart &part = result.parts[s.part];
    if (made[s.part]) {
      // Slices further along the same branch bend too.
      const bool main = s.parent != kNone && slices[s.parent].mainChild == index;
      if (main && s.wood && s.axis == part.axis && slices[s.parent].axis == s.axis) {
        part.compliance += turnPerNewton(s) * facing(s);
      }
      continue;
    }
    made[s.part] = 1;
    startSlice[s.part] = index;
    part.parent = s.parent == kNone ? 0 : slices[s.parent].part;
    part.axis = s.axis;
    const bool continues = s.parent != kNone && slices[s.parent].mainChild == index;
    const uint32_t before = nodes[s.first].previous;
    part.pivot = continues ? (s.centre + slices[s.parent].centre) * 0.5f
                 : before != kNone ? nodes[before].position
                                   : Vec3{s.centre.x, nodes[s.first].position.y, s.centre.z};
    const Vec3 load = loadCentre(s) - part.pivot;
    part.toLoad = length(load) > 1e-6f ? normalize(load) : Vec3{0.0f, 1.0f, 0.0f};
    part.compliance = turnPerNewton(s) * facing(s);
    if (continues) {
      part.frequency = result.parts[part.parent].frequency;
      continue;
    }
    // Rayleigh's estimate: a beam that sags d under its own weight swings at
    // about sqrt(g / d) / 2 pi.
    float sag = 0.0f;
    for (uint32_t at = index; at != kNone; at = slices[at].mainChild) {
      sag += turnPerNewton(slices[at]) * slices[at].mass * 9.81f * (s.end - slices[at].start);
    }
    part.frequency = std::clamp(std::sqrt(9.81f / std::max(sag, 1e-6f)) / (2.0f * kPi), 0.15f, 6.0f);
  }

  // Loose foliage pieces move whole; wood goes by its end nearest the
  // ground, so a cut runs between triangles.
  std::unordered_map<uint32_t, uint32_t> leafEntry;
  for (uint32_t n = 0; n < nodes.size(); ++n) {
    if (nodes[n].leaf) {
      const auto [it, added] = leafEntry.emplace(nodes[n].piece, n);
      if (!added && nodes[n].distance < nodes[it->second].distance) {
        it->second = n;
      }
    }
  }
  for (size_t m = 0; m < corners.size(); ++m) {
    for (size_t t = 0; t < result.partOfTriangle[m].size(); ++t) {
      uint32_t entry = nodeOf[corners[m][3 * t]];
      for (int k = 1; k < 3; ++k) {
        const uint32_t n = nodeOf[corners[m][3 * t + k]];
        entry = nodes[n].distance < nodes[entry].distance ? n : entry;
      }
      if (nodes[entry].leaf) {
        entry = leafEntry.at(nodes[entry].piece);
      }
      result.partOfTriangle[m][t] = uint16_t(slices[nodes[entry].slice].part);
    }
  }

  // Sleeves: where a part was cut from the same piece as its parent, the
  // parent's triangles around the pivot.
  std::unordered_map<uint32_t, std::vector<uint32_t>> cuts; // piece -> parts
  for (uint32_t p = 1; p <= count; ++p) {
    if (startSlice[p] == kNone) {
      continue;
    }
    const Node &first = nodes[slices[startSlice[p]].first];
    if (!first.leaf && first.previous != kNone && nodes[first.previous].piece == first.piece) {
      cuts[first.piece].push_back(p);
    }
  }
  for (uint32_t m = 0; m < corners.size(); ++m) {
    for (uint32_t t = 0; t < result.partOfTriangle[m].size(); ++t) {
      const auto it = cuts.find(nodes[nodeOf[corners[m][3 * t]]].piece);
      if (it == cuts.end()) {
        continue;
      }
      for (uint32_t p : it->second) {
        const MovingPart &part = result.parts[p];
        if (result.partOfTriangle[m][t] != part.parent) {
          continue;
        }
        const Slice &slice = slices[startSlice[p]];
        const float reach = kSleeve * slice.radius + length(slice.centre - part.pivot);
        for (int k = 0; k < 3; ++k) {
          if (length(points[corners[m][3 * t + k]] - part.pivot) < reach) {
            result.sleeves.push_back({p, m, t});
            break;
          }
        }
      }
    }
  }
  return result;
}

namespace {

// Raise it when splitMovingParts changes what it returns.
constexpr uint32_t kMovingPartsVersion = 2;

uint64_t hashBytes(uint64_t h, const void *data, size_t bytes) {
  const auto *at = static_cast<const uint8_t *>(data);
  for (; bytes >= 8; at += 8, bytes -= 8) {
    uint64_t word;
    std::memcpy(&word, at, 8);
    h = (h ^ word) * 1099511628211ull;
  }
  for (; bytes > 0; ++at, --bytes) {
    h = (h ^ *at) * 1099511628211ull;
  }
  return h;
}

} // namespace

uint64_t movingPartsKey(std::span<const MeshData> meshes, std::span<const uint8_t> foliage,
                        uint32_t maxParts) {
  uint64_t h = 0xcbf29ce484222325ull;
  h = hashBytes(h, &kMovingPartsVersion, sizeof kMovingPartsVersion);
  h = hashBytes(h, &maxParts, sizeof maxParts);
  h = hashBytes(h, foliage.data(), foliage.size());
  for (const MeshData &mesh : meshes) {
    // Not the vertex count: the cluster cache appends vertices of its own.
    const uint64_t indices = mesh.indices.size();
    h = hashBytes(h, &indices, sizeof indices);
    h = hashBytes(h, mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t));
    for (uint32_t index : mesh.indices) {
      h = hashBytes(h, &mesh.vertices[index].position, sizeof(Vec3));
    }
  }
  return h;
}

std::optional<MovingParts> readMovingParts(const std::filesystem::path &path, uint64_t key) {
  std::ifstream in(path, std::ios::binary);
  uint64_t header[4] = {}; // key, parts, meshes, sleeves
  if (!in.read(reinterpret_cast<char *>(header), sizeof header) || header[0] != key ||
      header[1] == 0 || header[1] > 65535 || header[2] > 65536 || header[3] > (1u << 28)) {
    return std::nullopt;
  }
  MovingParts result;
  result.parts.resize(header[1]);
  in.read(reinterpret_cast<char *>(result.parts.data()),
          std::streamsize(result.parts.size() * sizeof(MovingPart)));
  for (uint64_t m = 0; m < header[2] && in; ++m) {
    uint64_t triangles = 0;
    in.read(reinterpret_cast<char *>(&triangles), sizeof triangles);
    if (!in || triangles > (uint64_t{1} << 32)) {
      return std::nullopt;
    }
    auto &list = result.partOfTriangle.emplace_back(triangles);
    in.read(reinterpret_cast<char *>(list.data()), std::streamsize(triangles * sizeof(uint16_t)));
    if (std::any_of(list.begin(), list.end(), [&](uint16_t p) { return p >= header[1]; })) {
      return std::nullopt;
    }
  }
  result.sleeves.resize(header[3]);
  in.read(reinterpret_cast<char *>(result.sleeves.data()),
          std::streamsize(result.sleeves.size() * sizeof(MovingParts::Sleeve)));
  for (const MovingParts::Sleeve &s : result.sleeves) {
    if (s.part >= header[1] || s.mesh >= header[2] ||
        s.triangle >= result.partOfTriangle[s.mesh].size()) {
      return std::nullopt;
    }
  }
  for (uint32_t p = 1; p < result.parts.size(); ++p) {
    if (result.parts[p].parent >= p) {
      return std::nullopt;
    }
  }
  return in ? std::optional(std::move(result)) : std::nullopt;
}

void writeMovingParts(const std::filesystem::path &path, uint64_t key, const MovingParts &parts) {
  // Written aside and renamed, so a killed run leaves no half file.
  std::filesystem::path aside = path;
  aside += ".tmp";
  {
    std::ofstream out(aside, std::ios::binary);
    const uint64_t header[4] = {key, parts.parts.size(), parts.partOfTriangle.size(),
                                parts.sleeves.size()};
    out.write(reinterpret_cast<const char *>(header), sizeof header);
    out.write(reinterpret_cast<const char *>(parts.parts.data()),
              std::streamsize(parts.parts.size() * sizeof(MovingPart)));
    for (const auto &list : parts.partOfTriangle) {
      const uint64_t triangles = list.size();
      out.write(reinterpret_cast<const char *>(&triangles), sizeof triangles);
      out.write(reinterpret_cast<const char *>(list.data()),
                std::streamsize(list.size() * sizeof(uint16_t)));
    }
    out.write(reinterpret_cast<const char *>(parts.sleeves.data()),
              std::streamsize(parts.sleeves.size() * sizeof(MovingParts::Sleeve)));
    if (!out.flush()) {
      throw std::runtime_error("cannot write " + aside.string());
    }
  }
  std::filesystem::rename(aside, path);
}

} // namespace meridian
