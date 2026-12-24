#include <meridian/core/cook_store.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <unistd.h>

using namespace meridian;

namespace {
std::span<const std::byte> bytes(std::string_view text) { return std::as_bytes(std::span(text)); }
struct Folder {
  std::filesystem::path path = std::filesystem::temp_directory_path() / ("meridian-cook-test-" + std::to_string(getpid()));
  ~Folder() { std::filesystem::remove_all(path); }
};
} // namespace

TEST_CASE("hash64 is XXH64") {
  // The reference implementation's own numbers.
  CHECK(hash64({}) == 0xEF46DB3751D8E999ull);
  CHECK(hash64(bytes("a")) == 0xD24EC4F1A98C6E5Bull);
  CHECK(hash64(bytes("abc")) == 0x44BC2CF5AD770999ull);
  CHECK(hash64(bytes("Nobody inspects the spammish repetition")) == 0xFBCEA83C8A378BF1ull);
}

TEST_CASE("cook key: every input, their order and where one ends count") {
  std::set<std::string> names;
  names.insert(CookKey("flow", 1).add("ab").add("c").name());
  names.insert(CookKey("flow", 1).add("a").add("bc").name());
  names.insert(CookKey("flow", 1).add("c").add("ab").name());
  names.insert(CookKey("flow", 2).add("ab").add("c").name());
  names.insert(CookKey("flown", 1).add("ab").add("c").name());
  names.insert(CookKey("flow", 1).add("ab").add("c").add(1.0f).name());
  names.insert(CookKey("flow", 1).add("ab").add("c").add(1u).name());
  names.insert(CookKey("flow", 1).add("ab").add("c").add("").name());
  CHECK(names.size() == 8);
  CHECK(CookKey("flow", 1).add("ab").name() == CookKey("flow", 1).add("ab").name());
  CHECK(CookKey("flow", 1).add(0.0f).name() == CookKey("flow", 1).add(-0.0f).name());
}

TEST_CASE("cook store: gives back what was written, and nothing that isn't whole") {
  const Folder folder;
  const CookStore store(folder.path);
  const CookKey key = CookKey("test", 1).add("input");
  CHECK_FALSE(store.read(key));
  const std::string data(100000, 'x');
  CHECK(store.write(key, bytes(data)));
  CHECK(store.write(key, bytes(data))); // again does no harm
  const auto back = store.read(key);
  REQUIRE(back);
  CHECK(std::string_view(reinterpret_cast<const char *>(back->data()), back->size()) == data);
  CHECK_FALSE(store.read(CookKey("test", 2).add("input")));
  const std::filesystem::path file = folder.path / (key.name() + ".cooked");
  REQUIRE(std::filesystem::exists(file));
  CHECK(std::distance(std::filesystem::directory_iterator(folder.path), {}) == 1); // no parts left behind
  {
    std::fstream damage(file, std::ios::in | std::ios::out | std::ios::binary);
    damage.seekp(5000);
    damage.put('y');
  }
  CHECK_FALSE(store.read(key));
  std::filesystem::resize_file(file, 200);
  CHECK_FALSE(store.read(key));
}
