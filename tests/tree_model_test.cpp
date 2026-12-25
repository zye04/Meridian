#include <doctest/doctest.h>
#include <meridian/geometry/tree_model.h>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

using namespace meridian;

namespace {

// Two shapes, of three pieces and two branches together, as tools/trees/make-species.py writes them.
std::string species(uint32_t version = 1, uint32_t lastPart = 1) {
  std::string out = "MTRE";
  const auto put = [&](const auto &value) { out.append(reinterpret_cast<const char *>(&value), sizeof(value)); };
  const std::string names = std::string("young") + '\0' + "old and dead" + '\0';
  for (const uint32_t n : {version, 2u, 3u, 2u, static_cast<uint32_t>(names.size())}) {
    put(n);
  }
  put(TreeModel::Shape{.firstLevel = 0, .levels = 2, .firstPiece = 0, .pieces = 1, .firstPart = 0, .parts = 0, .tall = 3.0f, .wide = 1.5f, .low = -0.25f});
  put(TreeModel::Shape{.firstLevel = 2, .levels = 2, .firstPiece = 1, .pieces = 2, .firstPart = 0, .parts = 2, .tall = 14.0f, .wide = 4.0f, .low = -0.25f});
  put(TreeModel::Piece{.at = {0, 0, 0}, .length = 3, .along = {0, 1, 0}, .trunk = 1, .mesh = 4});
  put(TreeModel::Piece{.at = {0, 0, 0}, .length = 14, .along = {0, 1, 0}, .trunk = 1, .mesh = 5, .wood = 6});
  put(TreeModel::Piece{.at = {0, 8, 0}, .length = 2, .along = {1, 0, 0}, .mesh = 7, .firstPart = 0, .parts = 2});
  put(TreeModel::Part{.mesh = 8, .piece = 2});
  put(TreeModel::Part{.mesh = 9, .piece = lastPart});
  return out + names;
}

std::filesystem::path written(const std::string &bytes) {
  const std::filesystem::path file = std::filesystem::temp_directory_path() / "meridian-tree-model" / "fir.tree";
  std::filesystem::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << bytes;
  return file;
}

} // namespace

TEST_CASE("tree model: a species is read as it was written") {
  const TreeModel model = readTreeModel(written(species()));
  REQUIRE(model.shapes.size() == 2);
  CHECK(model.find("old and dead") == 1);
  CHECK(model.find("old") == -1);
  CHECK(model.shapes[1].tall == 14.0f);
  CHECK(model.pieces.at(0).wood == TreeModel::kNone);
  CHECK(model.pieces.at(2).at.y == 8.0f);
  CHECK(model.parts.at(1).mesh == 9);
}

TEST_CASE("tree model: a file that is broken, cut short or of another version is an error that names it") {
  CHECK_THROWS_WITH(readTreeModel(written(species(7))), doctest::Contains("another version"));
  CHECK_THROWS_WITH(readTreeModel(written("MTRX")), doctest::Contains("fir.tree"));
  const std::string whole = species();
  CHECK_THROWS_WITH(readTreeModel(written(whole.substr(0, whole.size() - 40))), doctest::Contains("not as long"));
  CHECK_THROWS_WITH(readTreeModel(written(whole + "x")), doctest::Contains("not as long"));
  CHECK_THROWS_WITH(readTreeModel(written(species(1, 99))), doctest::Contains("broken")); // a branch of a piece that isn't there
  CHECK_THROWS(readTreeModel("/nowhere/fir.tree"));
}

TEST_CASE("tree model: a bough knows the length of trunk that carries it, so that wind can't part them") {
  TreeModel model;
  const auto piece = [&](float x, float y, float up, float length, uint32_t trunk) { model.pieces.push_back({{x, y, 0}, length, {0, up, 0}, trunk}); };
  piece(5, 0, 1, 9, 1); // of another tree
  piece(0, 0, 1, 1.5f, 1);
  piece(0, 1.5f, 1, 1.5f, 1);
  piece(0.1f, 2.0f, 0.2f, 1, 0);
  piece(0.1f, 0.4f, 0.2f, 1, 0);
  piece(0, 3.4f, 1, 1, 0); // over the last length: the top's own shoots
  TreeModel::Shape shape;
  shape.firstPiece = 1;
  shape.pieces = 5;
  using Ends = std::array<float, 2>;
  CHECK(model.trunkAt(shape, model.pieces[2]) == Ends{1.5f, 3.0f});
  CHECK(model.trunkAt(shape, model.pieces[3]) == Ends{1.5f, 3.0f});
  CHECK(model.trunkAt(shape, model.pieces[4]) == Ends{0.0f, 1.5f});
  CHECK(model.trunkAt(shape, model.pieces[5]) == Ends{1.5f, 3.0f});
}
