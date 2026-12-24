#include <meridian/forest/tree_survey.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <span>
#include <stdexcept>

namespace meridian {

namespace {
constexpr uint32_t kVersion = 1;
struct Head {
  char magic[4];
  uint32_t version, trees, squares, kinds, text;
};
} // namespace

TreeSurvey readTreeSurvey(const std::filesystem::path &path) {
  const auto wrong = [&](const std::string &what) { return std::runtime_error(path.string() + ": " + what); };
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw wrong("cannot open it");
  }
  const std::vector<char> bytes{std::istreambuf_iterator<char>(file), {}};
  Head head{};
  if (bytes.size() < sizeof(head)) {
    throw wrong("not a tree survey");
  }
  std::memcpy(&head, bytes.data(), sizeof(head));
  if (std::memcmp(head.magic, "MTRS", 4) != 0) {
    throw wrong("not a tree survey");
  }
  if (head.version != kVersion) {
    throw wrong("a tree survey of version " + std::to_string(head.version) + ", this engine reads " + std::to_string(kVersion));
  }
  const uint64_t squares = uint64_t{head.squares} * sizeof(TreeSurvey::Square), trees = uint64_t{head.trees} * sizeof(SurveyedTree);
  if (bytes.size() != sizeof(head) + squares + head.text + trees) {
    throw wrong("its length doesn't fit what it says it holds");
  }
  TreeSurvey survey;
  const char *at = bytes.data() + sizeof(head);
  survey.squares.resize(head.squares);
  if (squares > 0) {
    std::memcpy(survey.squares.data(), at, squares);
  }
  at += squares;
  std::vector<std::string> names;
  for (const char *const end = at + head.text; at < end;) {
    const void *zero = std::memchr(at, 0, static_cast<size_t>(end - at));
    if (zero == nullptr) {
      throw wrong("a name in it has no end");
    }
    names.emplace_back(at, static_cast<const char *>(zero));
    at = static_cast<const char *>(zero) + 1;
  }
  if (names.size() != size_t{head.kinds} + 1) {
    throw wrong("it should name its kinds and its source");
  }
  survey.source = std::move(names.back());
  names.pop_back();
  survey.kinds = std::move(names);
  survey.trees.resize(head.trees);
  if (trees > 0) {
    std::memcpy(survey.trees.data(), at, trees);
  }
  for (const SurveyedTree &tree : survey.trees) {
    if (tree.kind >= survey.kinds.size()) {
      throw wrong("a tree in it is of a kind it doesn't name");
    }
  }
  return survey;
}

void writeTreeSurvey(const TreeSurvey &survey, const std::filesystem::path &path) {
  std::string text;
  for (const std::string &kind : survey.kinds) {
    text += kind + '\0';
  }
  text += survey.source + '\0';
  const Head head{{'M', 'T', 'R', 'S'}, kVersion, static_cast<uint32_t>(survey.trees.size()), static_cast<uint32_t>(survey.squares.size()), static_cast<uint32_t>(survey.kinds.size()),
                  static_cast<uint32_t>(text.size())};
  std::ofstream file(path, std::ios::binary);
  const auto put = [&](const auto &list) { file.write(reinterpret_cast<const char *>(std::data(list)), static_cast<std::streamsize>(std::size(list) * sizeof(*std::data(list)))); };
  put(std::span(&head, 1));
  put(survey.squares);
  put(text);
  put(survey.trees);
  if (!file) {
    throw std::runtime_error("cannot write " + path.string());
  }
}

} // namespace meridian
