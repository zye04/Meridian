#include <meridian/core/cook_store.h>
#include <meridian/core/log.h>

#include <array>
#include <atomic>
#include <bit>
#include <cstdio>
#include <cstring>
#include <system_error>
#include <unistd.h>

namespace meridian {
namespace {

constexpr uint64_t kPrimes[5] = {0x9E3779B185EBCA87ull, 0xC2B2AE3D27D4EB4Full, 0x165667B19E3779F9ull, 0x85EBCA77C2B2AE63ull, 0x27D4EB2F165667C5ull};

template <typename T> T read(const std::byte *from) {
  T value;
  std::memcpy(&value, from, sizeof(T));
  return value;
}
uint64_t round(uint64_t lane, uint64_t input) { return std::rotl(lane + input * kPrimes[1], 31) * kPrimes[0]; }
uint64_t merge(uint64_t hash, uint64_t lane) { return (hash ^ round(0, lane)) * kPrimes[0] + kPrimes[3]; }

constexpr std::array<char, 8> kMagic{'M', 'C', 'O', 'O', 'K', '1', '\n', '\0'};
struct Header {
  std::array<char, 8> magic = kMagic;
  uint64_t bytes = 0, hash = 0;
};

struct File {
  std::FILE *file;
  explicit File(const std::filesystem::path &path, const char *mode) : file(std::fopen(path.c_str(), mode)) {}
  ~File() {
    if (file != nullptr) {
      std::fclose(file);
    }
  }
  File(const File &) = delete;
  File &operator=(const File &) = delete;
};

} // namespace

uint64_t hash64(std::span<const std::byte> data, uint64_t seed) {
  const std::byte *at = data.data(), *const end = at + data.size();
  uint64_t hash;
  if (data.size() >= 32) {
    std::array<uint64_t, 4> lanes{seed + kPrimes[0] + kPrimes[1], seed + kPrimes[1], seed, seed - kPrimes[0]};
    for (; end - at >= 32; at += 32) {
      for (size_t lane = 0; lane < 4; ++lane) {
        lanes[lane] = round(lanes[lane], read<uint64_t>(at + 8 * lane));
      }
    }
    hash = std::rotl(lanes[0], 1) + std::rotl(lanes[1], 7) + std::rotl(lanes[2], 12) + std::rotl(lanes[3], 18);
    for (const uint64_t lane : lanes) {
      hash = merge(hash, lane);
    }
  } else {
    hash = seed + kPrimes[4];
  }
  hash += data.size();
  for (; end - at >= 8; at += 8) {
    hash = std::rotl(hash ^ round(0, read<uint64_t>(at)), 27) * kPrimes[0] + kPrimes[3];
  }
  if (end - at >= 4) {
    hash = std::rotl(hash ^ read<uint32_t>(at) * kPrimes[0], 23) * kPrimes[1] + kPrimes[2];
    at += 4;
  }
  for (; at < end; ++at) {
    hash = std::rotl(hash ^ static_cast<uint64_t>(*at) * kPrimes[4], 11) * kPrimes[0];
  }
  hash = (hash ^ hash >> 33) * kPrimes[1];
  hash = (hash ^ hash >> 29) * kPrimes[2];
  return hash ^ hash >> 32;
}

CookKey::CookKey(std::string maker, uint32_t version) : maker_(std::move(maker)), a_(0x6d657269), b_(0x6469616e) {
  add(maker_);
  add(version);
}

CookKey &CookKey::add(std::span<const std::byte> data) {
  // Its size goes in with it: two parts never run into one.
  a_ = hash64(data, a_ + data.size());
  b_ = hash64(data, b_ ^ std::rotl(static_cast<uint64_t>(data.size()), 32));
  return *this;
}

CookKey &CookKey::add(float number) { return add(std::bit_cast<uint32_t>(number == 0.0f ? 0.0f : number)); } // no -0

std::string CookKey::name() const {
  char hash[36];
  std::snprintf(hash, sizeof(hash), "-%016llx%016llx", static_cast<unsigned long long>(a_), static_cast<unsigned long long>(b_));
  return maker_ + hash;
}

std::filesystem::path CookStore::pathOf(const CookKey &key) const { return directory_ / (key.name() + ".cooked"); }

std::optional<std::vector<std::byte>> CookStore::read(const CookKey &key) const {
  const File from(pathOf(key), "rb");
  Header header;
  if (from.file == nullptr || std::fread(&header, sizeof(header), 1, from.file) != 1 || header.magic != kMagic || header.bytes > uint64_t{1} << 36) {
    return std::nullopt;
  }
  std::vector<std::byte> data(header.bytes);
  if (std::fread(data.data(), 1, data.size(), from.file) != data.size() || hash64(data) != header.hash) {
    log(LogLevel::Warning, "cook", "%s is damaged; it is made again", key.name().c_str());
    return std::nullopt;
  }
  return data;
}

bool CookStore::write(const CookKey &key, std::span<const std::byte> data) const {
  std::error_code error;
  std::filesystem::create_directories(directory_, error);
  static std::atomic<uint32_t> parts = 0; // two threads may write the same
  const std::filesystem::path path = pathOf(key), part = path.string() + "." + std::to_string(getpid()) + "-" + std::to_string(++parts) + ".part";
  bool whole = false;
  {
    const File to(part, "wb");
    const Header header{.bytes = data.size(), .hash = hash64(data)};
    whole = to.file != nullptr && std::fwrite(&header, sizeof(header), 1, to.file) == 1 && std::fwrite(data.data(), 1, data.size(), to.file) == data.size() && std::fflush(to.file) == 0;
  }
  if (whole) {
    std::filesystem::rename(part, path, error); // whole or not at all
    whole = !error;
  }
  if (!whole) {
    std::filesystem::remove(part, error);
    log(LogLevel::Warning, "cook", "can't keep %s; it is made again next time", path.c_str());
  }
  return whole;
}

} // namespace meridian
