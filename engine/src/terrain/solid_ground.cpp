#include <meridian/terrain/solid_ground.h>

#include <meridian/core/log.h>

#include <algorithm>

namespace meridian {

namespace {

std::vector<float> radii(const std::vector<KindShape> &shapes) {
  std::vector<float> out;
  for (const KindShape &shape : shapes) {
    out.push_back(shape.radius);
  }
  return out;
}

} // namespace

SolidGround::SolidGround(std::shared_ptr<const Land> land, std::vector<KindShape> shapes) : land_(std::move(land)), shapes_(std::move(shapes)), stands_(land_, radii(shapes_)) {}

GroundPiece::Stone SolidGround::posed(const Standing &one, RockFace::Memory &memory) const {
  const std::vector<KindShape::Shape> &shapes = shapes_[one.kind].shapes;
  const uint32_t which = one.shape(static_cast<uint32_t>(shapes.size()));
  return {one, {land_->recipe().stands[one.kind].layer, one.i, one.j}, which, stands_.pose(one, shapes[which].low, shapes[which].high, memory)};
}

std::optional<GroundPiece::Stone> SolidGround::stone(size_t kind, int32_t i, int32_t j) const {
  if (kind >= shapes_.size() || !land_->recipe().stands[kind].solid || shapes_[kind].shapes.empty()) {
    return std::nullopt;
  }
  const std::optional<Standing> one = stands_.at(kind, i, j);
  RockFace::Memory memory;
  return one ? std::optional(posed(*one, memory)) : std::nullopt;
}

GroundPiece SolidGround::piece(int32_t i, int32_t j) const {
  GroundPiece piece;
  piece.i = i;
  piece.j = j;
  const float west = static_cast<float>(i) * kWide, north = static_cast<float>(j) * kWide, south = north + kWide;
  const HeightLevels &levels = land_->levels();
  const LandShape shape(land_->cover(), levels);
  RockFace::Memory memory;
  std::vector<TileCorner> corners(static_cast<size_t>(kNetCorners) * kNetCorners);
  for (int row = 0; row < kNetCorners; ++row) {
    for (int column = 0; column < kNetCorners; ++column) {
      corners[static_cast<size_t>(row) * kNetCorners + static_cast<size_t>(column)] =
          shape.corner(west + static_cast<float>(column - kNetAround) * kCell, south - static_cast<float>(row - kNetAround) * kCell, kCell, memory, CornerFrom::OnePoint);
    }
  }
  const float base = levels.at(west, south, 0.0f).height;
  TileNet net;
  if (!net.make(corners, base, kCell)) {
    // Too broken for a net. Nobody may fall through: the smooth land then.
    log(LogLevel::Warning, "land", "the ground at %d, %d can't be made into a net; the smooth land is stood on there", i, j);
    for (TileCorner &corner : corners) {
      corner.height = 0.0f;
    }
    const bool made = net.make(corners, base, kCell);
    MERIDIAN_ASSERT(made, "no ground at %d, %d", i, j);
  }
  piece.from = {west, base, north};
  piece.places.reserve(net.vertices.size());
  for (const TileNet::Vertex &v : net.vertices) {
    piece.places.push_back({v.x, v.y, v.z + kWide}); // the net counts from the south
  }
  piece.indices = std::move(net.indices);

  const std::vector<GroundStand> &kinds = land_->recipe().stands;
  for (size_t kind = 0; kind < kinds.size(); ++kind) {
    if (!kinds[kind].solid || shapes_[kind].shapes.empty()) {
      continue;
    }
    stands_.within(kind, west, north, west + kWide, south, [&](const Standing &one) { piece.stones.push_back(posed(one, memory)); });
  }
  return piece;
}

} // namespace meridian
