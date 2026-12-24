#pragma once

// Data prepared once and kept: the store of cooked files. A file is named by the hash of all that
// it was made from, its maker's version included, so a wrong key can't bring back a stale result: it
// finds nothing, and the thing is made again. Nothing here is precious. The whole folder may be
// deleted at any time and costs only the time to make it again.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace meridian {

// XXH64 (Yann Collet), 64 bits of `data`.
uint64_t hash64(std::span<const std::byte> data, uint64_t seed = 0);

// Everything a cooked file depends on, added in a fixed order.
class CookKey {
public:
  // `maker`: which step makes it, for people (it begins the file's name). `version`: count it up
  // whenever the step would make something else of the same inputs.
  CookKey(std::string maker, uint32_t version);
  CookKey &add(std::span<const std::byte> data);
  CookKey &add(std::string_view text) { return add(std::as_bytes(std::span(text))); }
  template <typename T>
    requires(std::is_trivially_copyable_v<T> && std::has_unique_object_representations_v<T>)
  CookKey &add(std::span<const T> list) {
    return add(std::as_bytes(list));
  }
  CookKey &add(uint32_t number) { return add(std::span<const uint32_t>(&number, 1)); }
  CookKey &add(float number);
  // "maker-0123456789abcdef0123456789abcdef"
  std::string name() const;

private:
  std::string maker_;
  uint64_t a_, b_;
};

// Lists of plain numbers one after the other, as a cooked file holds them.
class Packed {
public:
  Packed() = default;
  explicit Packed(std::vector<std::byte> bytes) : bytes_(std::move(bytes)) {}
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  Packed &put(std::span<const T> list) {
    const auto data = std::as_bytes(list);
    bytes_.insert(bytes_.end(), data.begin(), data.end());
    return *this;
  }
  // Fills `list` with what comes next; false, and nothing, if there isn't so much.
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  bool take(std::span<T> list) {
    if (bytes_.size() - at_ < list.size_bytes()) {
      return false;
    }
    std::memcpy(list.data(), bytes_.data() + at_, list.size_bytes());
    at_ += list.size_bytes();
    return true;
  }
  bool allTaken() const { return at_ == bytes_.size(); }
  std::span<const std::byte> bytes() const { return bytes_; }

private:
  std::vector<std::byte> bytes_;
  size_t at_ = 0;
};

class CookStore {
public:
  explicit CookStore(std::filesystem::path directory) : directory_(std::move(directory)) {}
  // Nothing if it isn't there, or not whole.
  std::optional<std::vector<std::byte>> read(const CookKey &key) const;
  // False if it can't be written; the caller has what it made and goes on. Any number of
  // programs may write the same key at once.
  bool write(const CookKey &key, std::span<const std::byte> data) const;
  const std::filesystem::path &directory() const { return directory_; }

private:
  std::filesystem::path pathOf(const CookKey &key) const;
  std::filesystem::path directory_;
};

} // namespace meridian
