// The land, made as it is needed (terrain/land_tiles.h, ground_cover.h): one surface in squares
// that halve toward the eye. Each frame picks the squares it wants, has the GPU make the points
// of a few that are missing, the most needed first, and lays nets of triangles over points that
// have come back, on threads of its own. Nothing here waits for anything: until a square is
// there its parent is shown, the same shape and less sharp. What was made is kept while there
// is room.
#include "pipeline_registry.h"
#include "land_stands.h"
#include "land_trees.h"
#include <meridian/forest/forest.h>
#include "renderer_impl.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <tuple>

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace meridian {
namespace {

using Clock = std::chrono::steady_clock;
// FNV-1a.
uint64_t fingerprint(const void *data, size_t bytes, uint64_t hash = 14695981039346656037ull) {
  for (size_t i = 0; i < bytes; ++i) {
    hash = (hash ^ static_cast<const unsigned char *>(data)[i]) * 1099511628211ull;
  }
  return hash;
}
double since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

constexpr float kFinest = 0.004f;       // the smallest cell, m on the slope
constexpr float kMostDrawn = 8.0f;      // no slope is allowed for beyond this
constexpr float kMostOff = 0.6f;        // pixels a tile's surface may be off
constexpr VkDeviceSize kBlockBytes = 32; // 4 x 4 texels: land_tile.comp
constexpr uint32_t kRays = 4;           // kinds of rays beside each other: seenBit in path_tracing.glsl
constexpr uint32_t kTurn = 4;           // frames from one kind's taking a new choice of squares to the next's
constexpr float kAlways = 16.0f;        // squares of such cells, m, stay once they are there: something always covers the land
constexpr uint32_t kMostSlots = 128;    // squares on their way at once
constexpr uint32_t kBuildsAtOnce = 64;  // structures in one frame
constexpr uint32_t kLooks = 5;          // along a square's side, to know how far it is
constexpr VkDeviceSize kKeptBytes = VkDeviceSize{kTileTexels + 2} * (kTileTexels + 2) * 8; // the texels and one around them
constexpr uint32_t kMadeWide = kTileTexels + 2 * (kTexelsPerCell * kNetAround + 2 * kMeanReach); // points along a side, with all around
constexpr VkDeviceSize kScratchBytes = kKeptBytes + (VkDeviceSize{(kMadeWide + 1) / 2} * ((kMadeWide + 1) / 2) + 33 * 33 + 9 * 9 + 1) * 4 / 256 * 256 + 256; // and every other point further out; the highest places
constexpr VkDeviceSize kTexelBytes = VkDeviceSize{(kTileTexels + 3) / 4} * ((kTileTexels + 3) / 4) * kBlockBytes + VkDeviceSize{kTileCells + 1} * (kTileCells + 1) * 12 + (33 * 33 + 9 * 9 + 1) * 4; // the smooth land under every corner; the highest of every 16 texels, 64, and all
// Rounded up: what two threads read never shares a piece of cache the device may handle whole.
constexpr VkDeviceSize kCornerBytes = (VkDeviceSize{kNetCorners} * kNetCorners * sizeof(TileCorner) + 255) / 256 * 256;
constexpr VkDeviceSize kStagingEach = VkDeviceSize{1} << 20; // for a square on its way; most take less
constexpr VkDeviceSize kBuildScratchBytes = VkDeviceSize{32} << 20; // a frame
constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;

// Threads for work beside the frame: half of what the machine has, at least one.
unsigned helpers() { return std::clamp(std::thread::hardware_concurrency(), 4u, 34u) - 2; } // they give way to all else

// The picture comes first: helpers get what the frame's own threads leave.
void stepBack() {
#ifdef __linux__
  setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize to) { return (value + to - 1) / to * to; }

// A large buffer given out in parts.
struct Pool {
  Buffer buffer;
  VmaVirtualBlock block = VK_NULL_HANDLE;
  VkDeviceSize size = 0, used = 0;
  struct Part {
    VmaVirtualAllocation handle = VK_NULL_HANDLE;
    VkDeviceSize offset = 0, size = 0;
  };
  void make(Buffer of, VkDeviceSize bytes) {
    buffer = of;
    size = bytes;
    VmaVirtualBlockCreateInfo info{};
    info.size = bytes;
    check(vmaCreateVirtualBlock(&info, &block), "vmaCreateVirtualBlock");
  }
  std::optional<Part> take(VkDeviceSize bytes, VkDeviceSize alignment) {
    VmaVirtualAllocationCreateInfo info{};
    info.size = bytes;
    info.alignment = alignment;
    Part part;
    part.size = bytes;
    if (vmaVirtualAllocate(block, &info, &part.handle, &part.offset) != VK_SUCCESS) {
      return std::nullopt;
    }
    used += bytes;
    return part;
  }
  void give(Part &part) {
    if (part.handle != VK_NULL_HANDLE) {
      vmaVirtualFree(block, part.handle);
      used -= part.size;
      part = {};
    }
  }
  float filled() const { return static_cast<float>(static_cast<double>(used) / static_cast<double>(size)); }
};

} // namespace

struct LandStream {
  explicit LandStream(Renderer::Impl &renderer) : r(renderer) {}
  ~LandStream();

  // What a square looks like on the GPU.
  struct Tile {
    Pool::Part texels, geometry, structure;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    std::array<float, 3> place{};
    uint32_t triangles = 0, table = ~0u;
    uint64_t serial = 0; // no two tiles have the same
  };
  // Nothing: outside the land. Refused: too large to be made; finer ones take its place.
  enum class State : uint8_t { Missing, Coming, Ready, Nothing, Refused };
  struct Node {
    float x = 0, y = 0, cell = 0; // its south-western corner, m to the east and to the north
    float drawn = 1; // how much longer its texels are on the slope than seen from above: a guess until it is made
    float off = 0;   // how far its surface may be from what it stands for, m; known once it was made
    std::array<float, kLooks * kLooks> heights{};
    std::array<int32_t, 4> children{-1, -1, -1, -1};
    int32_t parent = -1;
    State state = State::Missing;
    bool free = true, behind = false;
    float ratio = 0; // how many times too coarse it is for where the eye is
    uint64_t seen = 0; // the tick it was last of use
    uint64_t noted = 0; // the last writeRecords() that met it, and by which kinds of rays
    uint32_t kinds = 0;
    uint64_t net = 0; // land.check: a fingerprint of its triangles
    Tile tile;
  };
  struct Request {
    float urgency;
    int32_t node;
  };
  // A square on its way: points on the GPU, corners on the CPU, triangles in staging memory.
  struct Slot {
    int32_t node = -1;
    uint64_t tick = 0; // when its points were asked for
    Pool::Part staging;
    uint32_t vertices = 0, indices = 0;
    float base = 0, drawn = 1, off = 0;
    bool refused = false;
    uint64_t net = 0; // as Node::net
    GpuLandJob job{};
  };
  struct Later {
    uint64_t tick;
    std::function<void()> act;
  };
  void prepare();
  void makeGpuData();
  bool ready();
  void step(VkCommandBuffer cmd, uint64_t completed, uint32_t frameSlot);

  // The parts of a step.
  void sendCorners(uint64_t completed);
  void netWorker(const std::stop_token &stop);
  static void measure(Slot &slot, std::span<const TileCorner> corners);
  void compare(const Slot &slot, std::span<const TileCorner> corners);
  void buildArrived(VkCommandBuffer cmd);
  void compact(VkCommandBuffer cmd, uint64_t completed);
  void choose(uint32_t kind);
  void chooseInTurn();
  bool visit(int32_t node);
  void askFor(VkCommandBuffer cmd);
  void makeRoom();
  void dropTile(Tile &tile);
  void dropNode(int32_t node);
  bool idle(const std::array<int32_t, 4> &children) const;
  int32_t newNode(float x, float y, float cell, int32_t parent);
  void writeRecords(uint32_t frameSlot);
  void defer(std::function<void()> act) { later.push_back({tick, std::move(act)}); }
  void upload(VkCommandBuffer cmd, const Buffer &to, VkDeviceSize offset, const void *data, VkDeviceSize bytes);

  Renderer::Impl &r;
  std::future<void> preparing;
  std::shared_ptr<const RockFace> rock;
  const GroundCover *cover = nullptr; // the land's own
  std::unique_ptr<LandShape> shape; // the same as the GPU makes, to check it
  std::vector<uint32_t> farColours, causes, fallen;
  std::vector<std::vector<std::array<uint32_t, 2>>> halves; // the rock's scan, then each layer's
  std::vector<RockTexel> wearTexels;
  bool onGpu = false;

  // Fixed while the land is.
  std::vector<Buffer> owned;
  float sway = 1.0f;
  uint32_t whole = 0, relief = 1; // GpuLandLook
  float leafPixels = 1.0f;
  float seen = 1.0f; // what the far view knows of LandSettings::standsSeen
  Buffer make, look, wear, table, scratch, corners, jobs, buildScratch, staging;
  std::array<Buffer, kFramesInFlight> records;
  Pool texels, geometry, structures, stagingPool;
  std::mutex stagingLock;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline points = VK_NULL_HANDLE, means = VK_NULL_HANDLE, finish = VK_NULL_HANDLE, growth = VK_NULL_HANDLE;
  VkDeviceSize tileBytes = kTexelBytes; // of texels, and how much of every kind stands there
  VkQueryPool sizes = VK_NULL_HANDLE;
  uint32_t slotCount = kMostSlots; // as many as the memory allows
  size_t finest = 0;                               // the level of the scans that is kept
  VkDeviceSize cap = 0;
  uint32_t material = 0;
  VkDeviceSize scratchAlignment = 256;

  std::vector<uint32_t> freeTable;
  int32_t root = -1;
  std::vector<Node> nodes;
  std::vector<int32_t> freeNodes, drawn, open; // `open`: nothing covers them yet
  // What each kind of rays meets. No detail comes at one distance: from one kind to the next it
  // comes a fourth part of a doubling closer, so that on the way to a place there is always a
  // little of the next size in the picture and never a moment it appears. They look in turns: a
  // square that is late comes a quarter of the rays at a time too.
  struct Shown {
    std::vector<int32_t> nodes;
    bool whole = false;
  };
  std::array<Shown, kRays> shown;
  std::vector<int32_t> recorded;
  uint32_t calmFor = 0;
  float finer = 1.0f; // what the kind that looks asks for beyond the others
  std::vector<Request> requests;
  std::array<Slot, kMostSlots> slots;
  std::vector<uint32_t> freeSlots, arrived;
  std::deque<uint32_t> evaluating;
  std::deque<Later> later;
  struct Compaction {
    int32_t node;
    uint32_t query;
    uint64_t tick, serial;
  };
  std::deque<Compaction> compactions;
  std::vector<uint32_t> freeQueries;
  std::vector<std::jthread> workers;
  std::mutex netLock;
  std::condition_variable_any netWork;
  std::deque<uint32_t> toNet;
  std::vector<uint32_t> netted;
  std::atomic<uint32_t> netting = 0;
  std::mutex checkLock;
  std::vector<float> apart; // land.check

  uint64_t tick = 0, serials = 0;
  size_t swept = 0;    // how far the search for forgotten squares has come
  bool tight = false;  // something found no room
  bool loading = false; // before the first picture
  Vec3 eye, forward{0, 0, -1};
  float pixel = 0.001f; // what one covers in the middle of the picture, m at 1 m
  float angle = 0.002f, coarser = 1.0f; // a cell's size over its distance; what room makes of it
  float worst = 1.0f;                   // how much too coarse the worst square in view is
  uint32_t bare = 0;                    // how many in view nothing covers yet
  uint32_t perStep = 16, freshNodes = 0, recordCount = 0;
  float fits = 6.0f; // squares a frame, as measured; a careful start for slow GPUs
  std::array<uint32_t, kFramesInFlight> askedIn{};
  Clock::time_point unsettledSince = Clock::now();
  bool settled = false;
  LandStats stats;
};

LandStream::~LandStream() {
  if (preparing.valid()) {
    preparing.wait();
  }
  for (std::jthread &worker : workers) {
    worker.request_stop();
  }
  netWork.notify_all();
  workers.clear();
  check(vkDeviceWaitIdle(r.device.device), "vkDeviceWaitIdle");
  for (Later &l : later) {
    l.act();
  }
  later.clear();
  for (Node &node : nodes) {
    dropTile(node.tile);
  }
  for (Later &l : later) {
    l.act();
  }
  for (Slot &slot : slots) {
    stagingPool.give(slot.staging);
  }
  for (Pool *pool : {&texels, &geometry, &structures, &stagingPool}) {
    if (pool->block != VK_NULL_HANDLE) {
      vmaDestroyVirtualBlock(pool->block);
    }
  }
  for (Buffer &buffer : owned) {
    r.destroyBuffer(buffer);
  }
  if (!apart.empty()) {
    std::ranges::sort(apart);
    std::printf("Land check: GPU and CPU differ by %.4f mm in the middle, %.3f mm at 99 of 100 places, %.1f mm at most (%zu places)\n", 1e3 * apart[apart.size() / 2], 1e3 * apart[apart.size() * 99 / 100],
                1e3 * apart.back(), apart.size());
  }
  if (layout != VK_NULL_HANDLE) {
    destroyPipeline(r.device.device, points);
    destroyPipeline(r.device.device, means);
    destroyPipeline(r.device.device, finish);
    destroyPipeline(r.device.device, growth);
    vkDestroyPipelineLayout(r.device.device, layout, nullptr);
    vkDestroyQueryPool(r.device.device, sizes, nullptr);
  }
}

// Works out what lies where. Takes some seconds, on a thread of its own while the rest loads.
void LandStream::prepare() {
  // Three eighths of the memory the GPU has, unless less is free or a number is asked for.
  VkPhysicalDeviceMemoryProperties memory{};
  vkGetPhysicalDeviceMemoryProperties(r.device.physical_device, &memory);
  std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
  vmaGetHeapBudgets(r.allocator, budgets.data());
  VkDeviceSize size = 0, open = 0;
  for (uint32_t heap = 0; heap < memory.memoryHeapCount; ++heap) {
    if ((memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0 && memory.memoryHeaps[heap].size > size) {
      size = memory.memoryHeaps[heap].size;
      open = budgets[heap].budget > budgets[heap].usage ? budgets[heap].budget - budgets[heap].usage : 0;
    }
  }
  constexpr VkDeviceSize kLeast = VkDeviceSize{700} << 20;
  cap = r.landSettings.memoryMb > 0 ? VkDeviceSize{r.landSettings.memoryMb} << 20 : std::min(size / 8 * 3, open / 2);
  cap = std::max(cap, kLeast);
  finest = cap < (VkDeviceSize{2200} << 20) ? 1 : 0;
  slotCount = std::clamp(static_cast<uint32_t>(cap >> 25), 32u, kMostSlots);
  std::printf("Land: %.0f of the GPU's %.0f MiB\n", static_cast<double>(cap) / (1 << 20), static_cast<double>(size) / (1 << 20));
  preparing = std::async(std::launch::async, [this] {
    const Clock::time_point start = Clock::now();
    const Land &land = *r.theLand;
    cover = &land.cover();
    const double known = since(start);
    rock = cover->rockFace();
    shape = std::make_unique<LandShape>(*cover, land.levels());
    farColours = cover->farColours(land.cooked());
    causes = cover->causeTexels();
    fallen = cover->fallenTexels();
    if (r.landSettings.check && land.cooked() != nullptr) { // is what the store holds what this program would make?
      GroundCover fresh(land.heights(), land.recipe(), land.rock(), land.assets());
      if (r.theForest) {
        fresh.growUnder(land.heights(), underTrees(land, r.theForest->species(), r.theForest->standing()), nullptr);
      }
      bool same = fresh.causeTexels() == causes && fresh.fallenTexels() == fallen && fresh.plants().texels() == cover->plants().texels() && fresh.farColours() == farColours && fresh.rock().loudTable() == rock->loudTable() && surfaceHalves(fresh.rock().worn()) == surfaceHalves(rock->worn());
      for (size_t l = 0; l < fresh.made().size(); ++l) {
        same = same && surfaceHalves(fresh.made()[l].scan) == surfaceHalves(cover->made()[l].scan);
      }
      if (!same) {
        throw std::runtime_error("the cook store holds another land than this program makes: count the version up where it changed (ground_cover.cpp, rock.cpp), or delete " + land.cooked()->directory().string());
      }
      std::printf("Land check: the cook store holds what this program makes\n");
    }
    halves.push_back(surfaceHalves(rock->worn(), finest));
    for (const GroundCover::Layer &layer : cover->made()) {
      halves.push_back(surfaceHalves(layer.scan, finest));
    }
    wearTexels = surfaceTexels(rock->worn(), finest);
    std::printf("Land: what lies where, known in %.0f ms, ready for the GPU in %.0f ms\n", known, since(start));
  });
}

bool LandStream::ready() {
  if (!onGpu) {
    preparing.get(); // part of loading: the first picture waits for it
    makeGpuData();
    onGpu = true;
  }
  return true;
}

void LandStream::makeGpuData() {
  const MemoryOwner owner("land");
  const auto own = [&](Buffer buffer) {
    owned.push_back(buffer);
    return buffer;
  };
  VkDeviceSize fixed = 0;
  const auto give = [&](const void *data, VkDeviceSize bytes) {
    constexpr VkDeviceSize kStep = VkDeviceSize{64} << 20;
    Buffer from = r.createBuffer(std::min(bytes, kStep), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
    const Buffer to = own(r.createBuffer(bytes, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0));
    for (VkDeviceSize done = 0; done < bytes; done += kStep) {
      const VkDeviceSize part = std::min(kStep, bytes - done);
      std::memcpy(from.mapped, static_cast<const char *>(data) + done, part);
      check(vmaFlushAllocation(r.allocator, from.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
      r.submitNow([&](VkCommandBuffer cmd) {
        const VkBufferCopy copy{0, done, part};
        vkCmdCopyBuffer(cmd, from.buffer, to.buffer, 1, &copy);
        memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
      });
    }
    r.destroyBuffer(from);
    fixed += bytes;
    return to;
  };
  const auto giveAll = [&](const auto &list) { return give(list.data(), list.size() * sizeof(list[0])); };

  // The rock's beds as the far view reads them: colour, and how far out they stand.
  GpuLandMake data;
  GpuLandLook lookData;
  lookData.width = cover->farWidth();
  lookData.height = cover->farHeight();
  lookData.spacing = cover->farSpacing();
  lookData.bandBottom = rock->bottom();
  lookData.bandCount = std::bit_ceil(static_cast<uint32_t>((rock->top() - rock->bottom()) / lookData.bandStep) + 1);
  lookData.dip[0] = rock->dip()[0];
  lookData.dip[1] = rock->dip()[1];
  std::vector<std::array<float, 4>> bands;
  const Vec3 mean = rock->meanColour();
  lookData.rockMean[0] = mean.x;
  lookData.rockMean[1] = mean.y;
  lookData.rockMean[2] = mean.z;
  for (uint32_t count = lookData.bandCount; count > 0; count /= 2) {
    const float step = lookData.bandStep * static_cast<float>(lookData.bandCount / count);
    for (uint32_t i = 0; i < count; ++i) {
      const RockFace::Band band = rock->band(lookData.bandBottom + (static_cast<float>(i) + 0.5f) * step, 0.5f * step);
      bands.push_back({mean.x * band.tint.x, mean.y * band.tint.y, mean.z * band.tint.z, band.back});
    }
  }
  lookData.colours = giveAll(farColours).address;
  if (r.stands) {
    lookData.stands = r.stands->tints.address;
    lookData.shapes = r.stands->meshes.address;
    lookData.fars = r.stands->fars.address;
    lookData.gusts = r.stands->gusts.address;
    lookData.moves = r.stands->trees ? r.stands->trees->moved() : 0;
  }
  wear = giveAll(wearTexels);
  lookData.wear = wear.address;
  lookData.wearSize = rock->worn().size() >> finest;
  lookData.wearMetres = rock->worn().metres();
  if (r.stands) {
    lookData.kinds = r.stands->stands.address;
    lookData.kindCount = static_cast<uint32_t>(r.stands->kinds.size());
  }
  data.causes = lookData.causes = giveAll(causes).address;
  data.fallen = lookData.fallen = giveAll(fallen).address;
  if (const PlantCoverMap &plants = cover->plants()) {
    std::vector<std::array<float, 4>> tints;
    for (const PlantCover &one : plants.covers()) {
      tints.push_back({one.tint[0], one.tint[1], one.tint[2], 0.0f});
    }
    data.cover = lookData.cover = giveAll(plants.texels()).address;
    data.coverTints = lookData.coverTints = giveAll(tints).address;
  }
  lookData.bands = giveAll(bands).address;
  const auto surface = [&](const SurfaceLevels &levels, const std::vector<std::array<uint32_t, 2>> &from) {
    return GpuMadeSurface{giveAll(from).address, levels.size() >> finest, levels.metres()};
  };
  std::vector<GpuMadeSurface> scans;
  for (size_t i = 0; i < cover->made().size(); ++i) {
    scans.push_back(surface(cover->made()[i].scan, halves[i + 1]));
  }
  if (!scans.empty()) {
    const GroundCover::Layer &first = cover->made().front();
    lookData.crumbs = scans.front().texels;
    lookData.crumbSize = scans.front().size;
    lookData.crumbMetres = scans.front().metres;
    lookData.crumbLow = first.low;
    lookData.crumbSpread = first.spread;
    lookData.crumbMean[0] = first.mean.x;
    lookData.crumbMean[1] = first.mean.y;
    lookData.crumbMean[2] = first.mean.z;
  }
  data.worn = surface(rock->worn(), halves[0]);
  lookData.wearHeights = data.worn.texels;
  look = give(&lookData, sizeof(lookData));

  const RockRecipe &recipe = rock->recipe();
  const std::vector<std::array<float, 8>> beds = rock->bedTable();
  data.beds = giveAll(beds).address;
  data.loud = giveAll(rock->loudTable()).address;
  data.heightTexture = r.terrain.heightTexture;
  data.heightLevels = static_cast<uint32_t>(r.theLand->levels().levels().size());
  data.rockMean = rock->meanDepth();
  data.upright = recipe.upright;
  data.bands = lookData.bands;
  data.kinds = lookData.kinds;
  data.kindCount = lookData.kindCount;
  tileBytes = alignUp(kTexelBytes + VkDeviceSize{33 * 33} * ((data.kindCount + 3) / 4 + 2) * 4, 16); // kStandsFrom and standWords(), stand_place.glsl
  data.bedCount = static_cast<uint32_t>(beds.size());
  data.loudSize = RockFace::loudSize();
  data.massiveBed = recipe.massiveBed[0];
  data.lean = recipe.lean;
  data.longCracks = recipe.longCracks;
  data.gullies = recipe.gullies;
  data.gullyDepth = recipe.gullyDepth;
  data.slabs = recipe.slabs;
  data.roughness = recipe.roughness;
  data.weather = recipe.weather;
  data.faceCount = static_cast<uint32_t>(std::min<size_t>(recipe.faces.size(), 4));
  for (uint32_t i = 0; i < data.faceCount; ++i) {
    std::ranges::copy(recipe.faces[i], data.faces + 3 * i);
  }
  std::ranges::copy(recipe.dip, data.dip);
  data.mean[0] = mean.x;
  data.mean[1] = mean.y;
  data.mean[2] = mean.z;
  std::ranges::copy(cover->rockSteepness(), data.rockSteepness);
  data.causesWidth = cover->farWidth();
  data.causesHeight = cover->farHeight();
  data.causesSpacing = cover->farSpacing();
  data.heightsWidth = r.heights().width;
  data.heightsHeight = r.heights().height;
  data.heightsSpacing = r.heights().spacing;
  data.minHeight = r.heights().minHeight;
  data.heightScale = r.heights().heightScale;
  data.bandBottom = lookData.bandBottom;
  data.bandStep = lookData.bandStep;
  data.bandCount = lookData.bandCount;
  data.layerCount = static_cast<uint32_t>(cover->made().size());
  for (uint32_t i = 0; i < data.layerCount; ++i) {
    const GroundCover::Layer &layer = cover->made()[i];
    GpuGroundLayer &to = data.layers[i];
    to.scan = scans[i];
    to.piece = layer.recipe.piece;
    to.relief = layer.recipe.relief;
    to.cushionWide = layer.recipe.cushions[0];
    to.cushionHigh = layer.recipe.cushions[1];
    to.rockColour = layer.recipe.rockColour;
    to.ofBeds = layer.recipe.ofBeds;
    to.damp = layer.recipe.damp;
    to.low = layer.low;
    to.middle = layer.middle;
    to.spread = layer.spread;
    std::ranges::copy(layer.recipe.steepness, to.steepness);
    std::ranges::copy(layer.recipe.debris, to.debris);
    std::ranges::copy(layer.recipe.water, to.water);
    std::ranges::copy(layer.recipe.stream, to.stream);
    std::ranges::copy(layer.recipe.altitude, to.altitude);
    to.covers = PlantCoverMap::packed(layer.covers);
  }
  make = give(&data, sizeof(data));
  farColours = {};
  causes = {};
  fallen = {};
  halves = {};
  wearTexels = {};

  constexpr VmaAllocationCreateFlags kWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  scratch = own(r.createBuffer(kScratchBytes * slotCount, kStorage, 0));
  corners = own(r.createBuffer(kCornerBytes * slotCount, kStorage, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT));
  jobs = own(r.createBuffer(VkDeviceSize{sizeof(GpuLandJob)} * 2 * kMostSlots * kFramesInFlight, kStorage, kWrite));
  table = own(r.createBuffer(sizeof(GpuLandTile) * kMaxLandTiles, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0));
  staging = own(r.createBuffer(kStagingEach * slotCount, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, kWrite));
  stagingPool.make(staging, kStagingEach * slotCount);
  for (Buffer &buffer : records) {
    buffer = own(r.createBuffer(sizeof(VkAccelerationStructureInstanceKHR) * kMaxLandTiles, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, kWrite));
  }
  VkPhysicalDeviceAccelerationStructurePropertiesKHR properties{};
  properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR;
  VkPhysicalDeviceMaintenance3Properties limits{}; // how large one buffer may be
  limits.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_3_PROPERTIES;
  properties.pNext = &limits;
  VkPhysicalDeviceProperties2 properties2{};
  properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
  properties2.pNext = &properties;
  vkGetPhysicalDeviceProperties2(r.device.physical_device, &properties2);
  const VkDeviceSize mostInOne = std::min(limits.maxMemoryAllocationSize, VkDeviceSize{4} << 30);
  scratchAlignment = properties.minAccelerationStructureScratchOffsetAlignment;
  buildScratch = own(r.createBuffer(kBuildScratchBytes * kFramesInFlight, kStorage, 0, scratchAlignment));
  fixed += scratch.size + buildScratch.size;
  const VkDeviceSize room = std::max(cap > fixed ? cap - fixed : 0, VkDeviceSize{256} << 20);
  const auto pool = [&](Pool &to, double share, VkBufferUsageFlags usage) {
    const auto bytes = std::min(static_cast<VkDeviceSize>(static_cast<double>(room) * share), mostInOne - 65536) & ~VkDeviceSize{65535};
    to.make(own(r.createBuffer(bytes, usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, 256)), bytes);
  };
  pool(texels, 0.50, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  pool(geometry, 0.19, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
  pool(structures, 0.31, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
  std::printf("Land: %.0f MiB for what doesn't change, %.0f for tiles\n", static_cast<double>(fixed) / (1 << 20), static_cast<double>(room) / (1 << 20));

  const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuLandPush)};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = 1;
  layoutInfo.pSetLayouts = &r.materialSetLayout; // the terrain's heights are in the bindless table
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &range;
  check(vkCreatePipelineLayout(r.device.device, &layoutInfo, nullptr, &layout), "vkCreatePipelineLayout");
  points = createComputePipeline(r.device.device, "land_tile.comp", layout);
  means = createComputePipeline(r.device.device, "land_corners.comp", layout);
  finish = createComputePipeline(r.device.device, "land_texels.comp", layout);
  growth = createComputePipeline(r.device.device, "land_growth.comp", layout);
  constexpr uint32_t kQueries = 1024;
  VkQueryPoolCreateInfo queryInfo{};
  queryInfo.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
  queryInfo.queryType = VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR;
  queryInfo.queryCount = kQueries;
  check(vkCreateQueryPool(r.device.device, &queryInfo, nullptr, &sizes), "vkCreateQueryPool");
  const auto numbers = [](std::vector<uint32_t> &list, uint32_t count) {
    for (uint32_t i = count; i-- > 0;) {
      list.push_back(i);
    }
  };
  numbers(freeQueries, kQueries);
  numbers(freeTable, kMaxLandTiles);
  numbers(freeSlots, slotCount);

  for (unsigned i = 0; i < helpers(); ++i) {
    workers.emplace_back([this](const std::stop_token &stop) { netWorker(stop); });
  }
}

void LandStream::upload(VkCommandBuffer cmd, const Buffer &to, VkDeviceSize offset, const void *data, VkDeviceSize bytes) {
  constexpr VkDeviceSize kMost = 65536; // of one vkCmdUpdateBuffer
  for (VkDeviceSize done = 0; done < bytes; done += kMost) {
    vkCmdUpdateBuffer(cmd, to.buffer, offset + done, std::min(kMost, bytes - done), static_cast<const char *>(data) + done);
  }
}

// ---------------------------------------------------------------- squares

int32_t LandStream::newNode(float x, float y, float cell, int32_t parent) {
  int32_t index;
  if (freeNodes.empty()) {
    index = static_cast<int32_t>(nodes.size());
    nodes.emplace_back();
  } else {
    index = freeNodes.back();
    freeNodes.pop_back();
  }
  Node &node = nodes[static_cast<size_t>(index)];
  node = {};
  node.free = false;
  node.x = x;
  node.y = y;
  node.cell = cell;
  node.parent = parent;
  node.seen = tick;
  const Heightfield &land = r.heights();
  const float size = cell * kTileCells, halfX = 0.5f * land.spacing * static_cast<float>(land.width - 8), halfY = 0.5f * land.spacing * static_cast<float>(land.height - 8);
  std::array<float, kLooks * kLooks> steep;
  for (uint32_t j = 0; j < kLooks; ++j) {
    for (uint32_t i = 0; i < kLooks; ++i) {
      const float px = x + size * static_cast<float>(i) / (kLooks - 1), py = y + size * static_cast<float>(j) / (kLooks - 1);
      node.heights[j * kLooks + i] = land.heightAt(px, -py);
      steep[j * kLooks + i] = cover->causes(px, -py).steepness;
    }
  }
  // Squares are cut as seen from above: on a slope their texels are drawn out, and have to be
  // that much finer. As most of it asks for.
  std::ranges::nth_element(steep, steep.begin() + kLooks * kLooks * 3 / 4);
  node.drawn = std::min(1.0f / std::cos(steep[kLooks * kLooks * 3 / 4] / 57.29578f), kMostDrawn);
  if (x > halfX || x + size < -halfX || y > halfY || y + size < -halfY) {
    node.state = State::Nothing;
  }
  ++freshNodes;
  return index;
}

bool LandStream::idle(const std::array<int32_t, 4> &children) const {
  return std::ranges::all_of(children, [&](int32_t index) {
    const Node &node = nodes[static_cast<size_t>(index)];
    return node.seen + 1200 < tick && node.state != State::Coming && node.state != State::Ready && (node.children[0] < 0 || idle(node.children));
  });
}

void LandStream::dropTile(Tile &tile) {
  if (tile.table == ~0u && tile.handle == VK_NULL_HANDLE) {
    return;
  }
  defer([this, tile]() mutable {
    if (tile.handle != VK_NULL_HANDLE) {
      r.dispatch.destroyAccelerationStructureKHR(tile.handle, nullptr);
    }
    texels.give(tile.texels);
    geometry.give(tile.geometry);
    structures.give(tile.structure);
    freeTable.push_back(tile.table);
  });
  tile = {};
}

void LandStream::dropNode(int32_t index) {
  Node &node = nodes[static_cast<size_t>(index)];
  for (int32_t &child : node.children) {
    if (child >= 0) {
      dropNode(child);
      child = -1;
    }
  }
  dropTile(node.tile);
  node.free = true;
  node.state = State::Missing;
  freeNodes.push_back(index);
}

// Picks what to draw under a square, and asks for what is missing. True: all of its ground
// is covered.
bool LandStream::visit(int32_t index) {
  Node *node = &nodes[static_cast<size_t>(index)];
  if (node->state == State::Nothing) {
    return true;
  }
  const float ex = eye.x, ey = -eye.z, ez = eye.y, size = node->cell * kTileCells;
  // The nearest of the places looked at, and of the one right under the eye.
  float nearest = 1e18f;
  const float step = size / (kLooks - 1);
  for (uint32_t j = 0; j < kLooks; ++j) {
    const float dy = node->y + static_cast<float>(j) * step - ey;
    for (uint32_t i = 0; i < kLooks; ++i) {
      const float dx = node->x + static_cast<float>(i) * step - ex, dz = node->heights[j * kLooks + i] - ez;
      nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
    }
  }
  {
    const float x = std::clamp(ex, node->x, node->x + size), y = std::clamp(ey, node->y, node->y + size), height = r.heights().heightAt(x, -y);
    nearest = std::min(nearest, (x - ex) * (x - ex) + (y - ey) * (y - ey) + (height - ez) * (height - ez));
  }
  nearest = std::max(std::sqrt(nearest), 0.05f);
  // Behind the back half as fine will do.
  const Vec3 to = Vec3{node->x + 0.5f * size, node->heights[kLooks * kLooks / 2], -node->y - 0.5f * size} - eye;
  const float away = length(to), ahead = dot(to, forward);
  const bool behind = ahead < -0.7f * size && ahead < -0.25f * away;
  const float seen = behind ? 1.8f : 1.0f;
  // Too coarse for its texels, or for its shape: cliffs and ridges ask for smaller triangles
  // than the open ground around them.
  const float ratio = finer * std::max(node->cell * node->drawn / (1.4f * angle), node->off / (kMostOff * pixel)) / (coarser * r.landSettings.coarser * seen * nearest);
  node->ratio = ratio / finer;
  node->behind = behind;
  // One that was never made is about as urgent as what stands in for it is bad: what is to mend
  // a cliff mustn't wait behind all else.
  const float worse = node->state == State::Missing && node->parent >= 0 ? 0.5f * finer * nodes[static_cast<size_t>(node->parent)].ratio : 0.0f;
  const float urgency = std::max(ratio, worse) * (behind ? 0.25f : 1.0f);
  const size_t mark = drawn.size(), openMark = open.size();
  const auto childrenCover = [&] {
    bool all = true;
    for (size_t c = 0; c < 4; ++c) {
      const int32_t child = nodes[static_cast<size_t>(index)].children[c];
      all = (child >= 0 && visit(child)) && all;
    }
    return all;
  };
  const bool finest = node->cell * node->drawn <= 1.5f * kFinest;
  if ((ratio > 1.0f || node->state == State::Refused) && !finest) {
    if (node->children[0] < 0 && freshNodes < 600) {
      const float half = 0.5f * size, x = node->x, y = node->y, cell = 0.5f * node->cell;
      for (int c = 0; c < 4; ++c) {
        const int32_t child = newNode(x + (c & 1 ? half : 0.0f), y + (c & 2 ? half : 0.0f), cell, index);
        nodes[static_cast<size_t>(index)].children[static_cast<size_t>(c)] = child;
      }
      node = &nodes[static_cast<size_t>(index)];
    }
    if (node->children[0] >= 0 && childrenCover()) {
      node = &nodes[static_cast<size_t>(index)];
      if (node->cell >= kAlways && node->state == State::Missing) {
        requests.push_back({0.5f, index});
      }
      return true; // it may go, when room is short
    }
    node = &nodes[static_cast<size_t>(index)];
    node->seen = tick;
    if (node->state == State::Missing) { // it stands in for them until they are there
      requests.push_back({urgency * 2.0f, index});
    }
    if (node->state == State::Ready) {
      drawn.resize(mark);
      open.resize(openMark);
      drawn.push_back(index);
      return true;
    }
    return false;
  }
  node->seen = tick;
  if (node->state == State::Ready) {
    drawn.push_back(index);
    return true;
  }
  if (node->state == State::Missing) {
    requests.push_back({urgency, index});
  }
  // Finer ones from before may still be there.
  if (node->children[0] >= 0 && childrenCover()) {
    return true;
  }
  open.resize(openMark);
  open.push_back(index);
  return false;
}

void LandStream::choose(uint32_t kind) {
  finer = std::exp2((static_cast<float>(kind) - 0.5f * (kRays - 1)) / kRays);
  drawn.clear();
  open.clear();
  if (root < 0) {
    const float widest = r.heights().spacing * static_cast<float>(std::max(r.heights().width, r.heights().height));
    float cell = kFinest;
    while (cell * kTileCells < 0.999f * widest) {
      cell *= 2.0f;
    }
    const float half = 0.5f * cell * kTileCells;
    root = newNode(-half, -half, cell, -1);
  }
  visit(root);
  for (const int32_t index : drawn) {
    const Node &node = nodes[static_cast<size_t>(index)];
    worst = node.behind ? worst : std::max(worst, node.ratio);
  }
  bare = std::max(bare, static_cast<uint32_t>(std::ranges::count_if(open, [&](int32_t index) { return !nodes[static_cast<size_t>(index)].behind; })));
}

void LandStream::chooseInTurn() {
  requests.clear();
  freshNodes = 0;
  worst = 1.0f;
  bare = 0;
  const auto take = [&](uint32_t kind) {
    shown[kind].nodes = drawn;
    shown[kind].whole = open.empty() && !drawn.empty();
  };
  if (r.landSettings.wait || loading || !shown[0].whole) { // for pictures, and before there is anything to change from
    for (uint32_t kind = 0; kind < kRays; ++kind) {
      choose(kind);
      take(kind);
    }
    return;
  }
  const uint32_t kind = static_cast<uint32_t>(tick / kTurn % kRays);
  choose(kind);
  if (tick % kTurn == 0) {
    take(kind);
  }
}

// Throws out what hasn't been of use for longest when the pools run full; if all of it is
// needed, everything gets a little coarser.
void LandStream::makeRoom() {
  const float filled = std::max({texels.filled(), geometry.filled(), structures.filled(), 1.0f - static_cast<float>(freeTable.size()) / kMaxLandTiles});
  // Squares nobody has looked at for a while and that hold nothing are forgotten.
  for (size_t n = 0; n < std::min<size_t>(nodes.size(), 400); ++n) {
    swept = (swept + 1) % nodes.size();
    if (!nodes[swept].free && nodes[swept].children[0] >= 0 && idle(nodes[swept].children)) {
      for (int32_t &child : nodes[swept].children) {
        dropNode(child);
        child = -1;
      }
    }
  }
  // How full the pools would be with only what is of use now, and what else there is.
  std::vector<std::pair<uint64_t, int32_t>> old;
  std::array<VkDeviceSize, 3> needed{};
  for (size_t i = 0; i < nodes.size(); ++i) {
    const Node &node = nodes[i];
    if (node.free || node.state != State::Ready) {
      continue;
    }
    if (node.seen + kRays * kTurn + 4 < tick && node.cell < kAlways) {
      old.push_back({node.seen, static_cast<int32_t>(i)});
    } else {
      needed[0] += node.tile.texels.size;
      needed[1] += node.tile.geometry.size;
      needed[2] += node.tile.structure.size;
    }
  }
  const auto share = [](VkDeviceSize part, const Pool &of) { return static_cast<float>(static_cast<double>(part) / static_cast<double>(of.size)); };
  const float need = std::max({share(needed[0], texels), share(needed[1], geometry), share(needed[2], structures)});
  // Only what is needed makes the picture coarser; and it comes back as slowly as it went.
  if (need > 0.90f || (tight && old.empty())) {
    coarser = std::min(coarser * 1.005f, 4.0f);
  } else if (need < 0.82f) {
    coarser = std::max(coarser * 0.995f, 1.0f);
  }
  const bool full = filled > 0.90f || tight;
  tight = false;
  if (!full || old.empty()) {
    return;
  }
  const size_t count = std::min<size_t>(old.size(), 96);
  std::ranges::partial_sort(old, old.begin() + static_cast<ptrdiff_t>(count));
  for (size_t i = 0; i < count; ++i) {
    Node &node = nodes[static_cast<size_t>(old[i].second)];
    dropTile(node.tile);
    node.state = State::Missing;
  }
}

// ---------------------------------------------------------------- making

void LandStream::askFor(VkCommandBuffer cmd) {
  const uint32_t frame = static_cast<uint32_t>(tick % kFramesInFlight);
  std::ranges::sort(requests, [](const Request &a, const Request &b) { return a.node != b.node ? a.node < b.node : a.urgency > b.urgency; }); // two kinds may ask for the same
  requests.erase(std::ranges::unique(requests, {}, &Request::node).begin(), requests.end());
  const size_t count = std::min({requests.size(), static_cast<size_t>(perStep), freeSlots.size()});
  askedIn[frame] = static_cast<uint32_t>(count);
  if (count == 0) {
    return;
  }
  std::ranges::partial_sort(requests, requests.begin() + static_cast<ptrdiff_t>(count), std::ranges::greater{}, &Request::urgency);
  auto *list = static_cast<GpuLandJob *>(jobs.mapped) + VkDeviceSize{frame} * 2 * kMostSlots;
  for (size_t i = 0; i < count; ++i) {
    Node &node = nodes[static_cast<size_t>(requests[i].node)];
    const uint32_t index = freeSlots.back();
    freeSlots.pop_back();
    Slot &slot = slots[index];
    slot = {};
    slot.node = requests[i].node;
    slot.tick = tick;
    GpuLandJob &job = slot.job;
    job.scratch = scratch.address + index * kScratchBytes;
    job.heights = job.scratch + kKeptBytes;
    job.corners = corners.address + index * kCornerBytes;
    job.x = node.x;
    job.y = node.y;
    job.cell = node.cell;
    list[i] = job;
    node.state = State::Coming;
    evaluating.push_back(index);
  }
  check(vmaFlushAllocation(r.allocator, jobs.allocation, VkDeviceSize{frame} * 2 * kMostSlots * sizeof(GpuLandJob), count * sizeof(GpuLandJob)), "vmaFlushAllocation");
  const GpuLandPush push{make.address, jobs.address + VkDeviceSize{frame} * 2 * kMostSlots * sizeof(GpuLandJob)};
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, points);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  constexpr uint32_t kGroups = (kMadeWide + 7) / 8, kCornerGroups = (kNetCorners + 7) / 8;
  vkCmdDispatch(cmd, kGroups, kGroups, static_cast<uint32_t>(count));
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, means);
  vkCmdDispatch(cmd, kCornerGroups, kCornerGroups, static_cast<uint32_t>(count));
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_HOST_BIT,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_HOST_READ_BIT);
}

void LandStream::sendCorners(uint64_t completed) {
  uint32_t sent = 0;
  while (!evaluating.empty() && slots[evaluating.front()].tick <= completed) {
    const uint32_t index = evaluating.front();
    evaluating.pop_front();
    check(vmaInvalidateAllocation(r.allocator, corners.allocation, index * kCornerBytes, kCornerBytes), "vmaInvalidateAllocation");
    ++netting;
    const std::scoped_lock lock(netLock);
    toNet.push_back(index);
    ++sent;
  }
  if (sent > 0) {
    netWork.notify_all();
  }
}

void LandStream::netWorker(const std::stop_token &stop) {
  stepBack();
  TileNet net;
  std::vector<TileCorner> grid(static_cast<size_t>(kNetCorners) * kNetCorners);
  for (;;) {
    uint32_t index;
    {
      std::unique_lock lock(netLock);
      if (!netWork.wait(lock, stop, [&] { return !toNet.empty(); })) {
        return;
      }
      index = toNet.front();
      toNet.pop_front();
    }
    Slot &slot = slots[index];
    std::memcpy(grid.data(), static_cast<const char *>(corners.mapped) + index * kCornerBytes, grid.size() * sizeof(TileCorner));
    if (r.landSettings.check) {
      compare(slot, grid);
    }
    slot.vertices = slot.indices = 0;
    slot.base = grid[grid.size() / 2].land;
    measure(slot, grid);
    {
      slot.refused = !net.make(grid, slot.base, slot.job.cell);
      if (!slot.refused) {
        const Heightfield &land = r.heights();
        const float halfX = 0.5f * land.spacing * static_cast<float>(land.width - 8), halfY = 0.5f * land.spacing * static_cast<float>(land.height - 8);
        net.endAt(-halfX - slot.job.x, halfX - slot.job.x, -halfY - slot.job.y, halfY - slot.job.y, slot.job.cell);
      }
      const VkDeviceSize vertexBytes = net.vertices.size() * sizeof(TileNet::Vertex), indexBytes = net.indices.size() * sizeof(uint32_t);
      slot.refused = slot.refused || vertexBytes + indexBytes > stagingPool.size / 8;
      if (r.landSettings.check) {
        slot.net = fingerprint(net.indices.data(), indexBytes, fingerprint(net.vertices.data(), vertexBytes));
      }
      while (!slot.refused && !net.indices.empty()) {
        {
          const std::scoped_lock lock(stagingLock);
          if (const std::optional<Pool::Part> part = stagingPool.take(vertexBytes + indexBytes, 256)) {
            slot.staging = *part;
          }
        }
        if (slot.staging.handle != VK_NULL_HANDLE) {
          char *to = static_cast<char *>(staging.mapped) + slot.staging.offset;
          std::memcpy(to, net.vertices.data(), vertexBytes);
          std::memcpy(to + vertexBytes, net.indices.data(), indexBytes);
          slot.vertices = static_cast<uint32_t>(net.vertices.size());
          slot.indices = static_cast<uint32_t>(net.indices.size());
          break;
        }
        if (stop.stop_requested()) {
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); // others are about to be used up
      }
    }
    const std::scoped_lock lock(netLock);
    netted.push_back(index);
  }
}

// How far the smooth land under a tile is off, and how much it draws the tile's texels out: from
// its corners. (What stands out of the land has edges, and an edge stays one at any size.)
void LandStream::measure(Slot &slot, std::span<const TileCorner> grid) {
  thread_local std::vector<Vec3> places;
  thread_local std::vector<float> off;
  thread_local std::vector<std::pair<float, float>> drawn; // how much, and on how much of the surface
  const float cell = slot.job.cell;
  places.resize(grid.size());
  for (size_t k = 0; k < grid.size(); ++k) {
    places[k] = Vec3{static_cast<float>(k % kNetCorners) * cell, grid[k].land - slot.base, -static_cast<float>(k / kNetCorners) * cell};
  }
  off.clear();
  drawn.clear();
  float surface = 0.0f;
  for (int j = kNetAround; j < kNetAround + kTileCells; ++j) {
    for (int i = kNetAround; i < kNetAround + kTileCells; ++i) {
      const size_t k = static_cast<size_t>(j) * kNetCorners + static_cast<size_t>(i);
      const Vec3 here = places[k], west = places[k - 1], east = places[k + 1], south = places[k - kNetCorners], north = places[k + kNetCorners];
      const Vec3 across = cross(east - west, north - south);
      const float size = length(across);
      const Vec3 n = across * (1.0f / std::max(size, 1e-12f));
      // Each corner against its neighbours' middle: so far would one twice as coarse be off, and
      // this one half of that.
      off.push_back(0.5f * std::max(std::abs(dot(here - (east + west) * 0.5f, n)), std::abs(dot(here - (north + south) * 0.5f, n))));
      drawn.push_back({std::max(length(east - west), length(north - south)) / (2.0f * cell), size});
      surface += size;
    }
  }
  const auto most = off.begin() + static_cast<ptrdiff_t>(off.size() * 995 / 1000);
  std::ranges::nth_element(off, most);
  slot.off = *most;
  std::ranges::sort(drawn);
  float sum = 0.0f;
  for (const auto &[much, size] : drawn) {
    slot.drawn = much;
    sum += size;
    if (sum > 0.97f * surface) { // the steepest parts are the first where something is lost
      break;
    }
  }
  slot.drawn = std::clamp(slot.drawn, 1.0f, kMostDrawn);
}

// land.check: the GPU's corners against those the CPU makes for the same places.
void LandStream::compare(const Slot &slot, std::span<const TileCorner> grid) {
  RockFace::Memory memory;
  std::vector<float> found;
  for (int j = 4; j <= kTileCells; j += 21) {
    for (int i = 4; i <= kTileCells; i += 21) {
      const TileCorner &gpu = grid[static_cast<size_t>(j + kNetAround) * kNetCorners + static_cast<size_t>(i + kNetAround)];
      const TileCorner cpu = shape->corner(slot.job.x + static_cast<float>(i) * slot.job.cell, -(slot.job.y + static_cast<float>(j) * slot.job.cell), slot.job.cell, memory);
      const Vec3 a = Vec3{0, gpu.land - cpu.land, 0} + unpackRockNormal(gpu.out) * gpu.height - unpackRockNormal(cpu.out) * cpu.height;
      found.push_back(length(a));
    }
  }
  const std::scoped_lock lock(checkLock);
  apart.insert(apart.end(), found.begin(), found.end());
}

// Gives squares whose triangles are laid their place on the GPU, and their structures.
void LandStream::buildArrived(VkCommandBuffer cmd) {
  {
    const std::scoped_lock lock(netLock);
    netting -= static_cast<uint32_t>(netted.size());
    arrived.insert(arrived.end(), netted.begin(), netted.end());
    netted.clear();
  }
  if (arrived.empty()) {
    return;
  }
  const uint32_t frame = static_cast<uint32_t>(tick % kFramesInFlight);
  GpuLandJob *list = static_cast<GpuLandJob *>(jobs.mapped) + VkDeviceSize{frame} * 2 * kMostSlots + kMostSlots;
  std::vector<VkAccelerationStructureGeometryKHR> geometries(kBuildsAtOnce);
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
  std::vector<VkAccelerationStructureBuildRangeInfoKHR> ranges;
  std::vector<VkBufferCopy> copies;
  std::vector<int32_t> built;
  VkDeviceSize scratchUsed = 0;
  std::vector<uint32_t> wait; // no room for them now
  size_t taken = 0;
  for (; taken < arrived.size() && infos.size() < kBuildsAtOnce && wait.size() < 32; ++taken) {
    const uint32_t index = arrived[taken];
    Slot &slot = slots[index];
    Node &node = nodes[static_cast<size_t>(slot.node)];
    const auto release = [&] {
      defer([this, index] {
        {
          const std::scoped_lock lock(stagingLock);
          stagingPool.give(slots[index].staging);
        }
        freeSlots.push_back(index);
      });
    };
    node.drawn = slot.drawn;
    node.off = slot.off;
    node.net = slot.net;
    if (slot.indices == 0) {
      node.state = State::Refused;
      release();
      continue;
    }
    const uint32_t triangles = slot.indices / 3;
    const VkDeviceSize vertexBytes = VkDeviceSize{slot.vertices} * sizeof(TileNet::Vertex);
    VkAccelerationStructureGeometryKHR &shape = geometries[infos.size()];
    shape = {};
    shape.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    shape.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
    shape.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
    auto &t = shape.geometry.triangles;
    t.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
    t.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
    t.vertexStride = sizeof(TileNet::Vertex);
    t.maxVertex = slot.vertices - 1;
    t.indexType = VK_INDEX_TYPE_UINT32;
    VkAccelerationStructureBuildGeometryInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_COMPACTION_BIT_KHR;
    info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    info.geometryCount = 1;
    info.pGeometries = &shape;
    VkAccelerationStructureBuildSizesInfoKHR size{};
    size.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    r.dispatch.getAccelerationStructureBuildSizesKHR(VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &triangles, &size);
    const VkDeviceSize scratchAt = alignUp(scratchUsed, scratchAlignment);
    if (size.buildScratchSize > kBuildScratchBytes || size.accelerationStructureSize > structures.size / 8) { // it never will
      node.state = State::Refused;
      release();
      continue;
    }
    if (scratchAt + size.buildScratchSize > kBuildScratchBytes || freeTable.empty()) {
      wait.push_back(index);
      continue;
    }
    Tile tile;
    const auto placed = [&](Pool &pool, Pool::Part &part, VkDeviceSize bytes, VkDeviceSize alignment) {
      const std::optional<Pool::Part> got = pool.take(bytes, alignment);
      part = got.value_or(Pool::Part{});
      return got.has_value();
    };
    if (!placed(texels, tile.texels, tileBytes, 16) || !placed(geometry, tile.geometry, slot.staging.size, 16) ||
        !placed(structures, tile.structure, size.accelerationStructureSize, 256)) {
      texels.give(tile.texels);
      geometry.give(tile.geometry);
      structures.give(tile.structure);
      tight = true;
      wait.push_back(index);
      continue;
    }
    scratchUsed = scratchAt + size.buildScratchSize;
    copies.push_back({slot.staging.offset, tile.geometry.offset, slot.staging.size});
    VkAccelerationStructureCreateInfoKHR create{};
    create.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    create.buffer = structures.buffer.buffer;
    create.offset = tile.structure.offset;
    create.size = size.accelerationStructureSize;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    check(r.dispatch.createAccelerationStructureKHR(&create, nullptr, &tile.handle), "vkCreateAccelerationStructureKHR");
    t.vertexData.deviceAddress = geometry.buffer.address + tile.geometry.offset;
    t.indexData.deviceAddress = t.vertexData.deviceAddress + vertexBytes;
    info.dstAccelerationStructure = tile.handle;
    info.scratchData.deviceAddress = buildScratch.address + frame * kBuildScratchBytes + scratchAt;
    tile.address = r.structureAddress(tile.handle);
    tile.triangles = triangles;
    tile.serial = ++serials;
    tile.table = freeTable.back();
    freeTable.pop_back();

    tile.place = {node.x, slot.base, -node.y};
    GpuLandTile entry;
    entry.corner[0] = node.x;
    entry.corner[1] = slot.base;
    entry.corner[2] = -node.y;
    entry.step = node.cell / kTexelsPerCell;
    entry.drawn = node.drawn;
    entry.wearMetres = rock->worn().metres();
    entry.wearSize = rock->worn().size() >> finest;
    entry.texels = texels.buffer.address + tile.texels.offset;
    entry.wear = wear.address;
    entry.vertices = t.vertexData.deviceAddress;
    entry.indices = t.indexData.deviceAddress;
    entry.material = material;
    upload(cmd, table, tile.table * sizeof(entry), &entry, sizeof(entry));
    slot.job.texels = entry.texels;
    list[infos.size()] = slot.job;
    infos.push_back(info);
    ranges.push_back({triangles, 0, 0, 0});
    node.tile = tile;
    node.state = State::Ready;
    node.seen = tick;
    built.push_back(slot.node);
    release();
  }
  arrived.erase(arrived.begin(), arrived.begin() + static_cast<ptrdiff_t>(taken));
  arrived.insert(arrived.begin(), wait.begin(), wait.end());
  if (infos.empty()) {
    return;
  }
  const auto count = static_cast<uint32_t>(infos.size());
  stats.made += count;
  check(vmaFlushAllocation(r.allocator, staging.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  check(vmaFlushAllocation(r.allocator, jobs.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  vkCmdCopyBuffer(cmd, staging.buffer, geometry.buffer.buffer, count, copies.data());
  const GpuLandPush push{make.address, jobs.address + (VkDeviceSize{frame} * 2 * kMostSlots + kMostSlots) * sizeof(GpuLandJob)};
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, finish);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  constexpr uint32_t kGroups = (kTileTexels + 7) / 8;
  vkCmdDispatch(cmd, kGroups, kGroups, count);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, growth);
  vkCmdDispatch(cmd, 5, 5, count);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> pointers;
  for (const VkAccelerationStructureBuildRangeInfoKHR &one : ranges) {
    pointers.push_back(&one);
  }
  {
    [[maybe_unused]] DriverLeakScope driverLeak;
    r.dispatch.cmdBuildAccelerationStructuresKHR(cmd, count, infos.data(), pointers.data());
  }
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  for (const int32_t index : built) {
    if (freeQueries.empty()) {
      break; // these keep the size they were built with
    }
    const uint32_t query = freeQueries.back();
    freeQueries.pop_back();
    const Tile &tile = nodes[static_cast<size_t>(index)].tile;
    vkCmdResetQueryPool(cmd, sizes, query, 1);
    r.dispatch.cmdWriteAccelerationStructuresPropertiesKHR(cmd, 1, &tile.handle, VK_QUERY_TYPE_ACCELERATION_STRUCTURE_COMPACTED_SIZE_KHR, sizes, query);
    compactions.push_back({index, query, tick, tile.serial});
  }
}

// Structures shrink to what they need once the GPU has said how much that is.
void LandStream::compact(VkCommandBuffer cmd, uint64_t completed) {
  bool any = false;
  while (!compactions.empty() && compactions.front().tick <= completed) {
    const Compaction c = compactions.front();
    compactions.pop_front();
    VkDeviceSize bytes = 0;
    const VkResult result = vkGetQueryPoolResults(r.device.device, sizes, c.query, 1, sizeof(bytes), &bytes, sizeof(bytes), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
    freeQueries.push_back(c.query);
    Tile &tile = nodes[static_cast<size_t>(c.node)].tile;
    if (result != VK_SUCCESS || tile.serial != c.serial || bytes == 0 || bytes >= tile.structure.size) {
      continue; // gone meanwhile, or small already
    }
    std::optional<Pool::Part> part = structures.take(bytes, 256);
    if (!part) {
      continue;
    }
    VkAccelerationStructureCreateInfoKHR create{};
    create.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    create.buffer = structures.buffer.buffer;
    create.offset = part->offset;
    create.size = bytes;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    check(r.dispatch.createAccelerationStructureKHR(&create, nullptr, &handle), "vkCreateAccelerationStructureKHR");
    VkCopyAccelerationStructureInfoKHR copy{};
    copy.sType = VK_STRUCTURE_TYPE_COPY_ACCELERATION_STRUCTURE_INFO_KHR;
    copy.src = tile.handle;
    copy.dst = handle;
    copy.mode = VK_COPY_ACCELERATION_STRUCTURE_MODE_COMPACT_KHR;
    r.dispatch.cmdCopyAccelerationStructureKHR(cmd, &copy);
    defer([this, old = tile.handle, room = tile.structure]() mutable {
      r.dispatch.destroyAccelerationStructureKHR(old, nullptr);
      structures.give(room);
    });
    tile.handle = handle;
    tile.structure = *part;
    tile.address = r.structureAddress(handle);
    any = true;
  }
  if (any) {
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                  VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR);
  }
}

void LandStream::writeRecords(uint32_t frameSlot) {
  recorded.clear();
  for (uint32_t k = 0; k < kRays; ++k) {
    for (const int32_t index : shown[k].nodes) {
      Node &node = nodes[static_cast<size_t>(index)];
      if (node.noted != tick) {
        node.noted = tick;
        node.kinds = 0;
        recorded.push_back(index);
      }
      node.kinds |= 1u << k;
      node.seen = tick; // some rays still meet it
    }
  }
  auto *list = static_cast<VkAccelerationStructureInstanceKHR *>(records[frameSlot].mapped);
  recordCount = 0;
  stats.triangles = 0;
  for (const int32_t index : recorded) {
    const Node &node = nodes[static_cast<size_t>(index)];
    const Tile &tile = node.tile;
    if (tile.handle == VK_NULL_HANDLE || recordCount == kMaxLandTiles) {
      continue;
    }
    VkAccelerationStructureInstanceKHR record{};
    for (int axis = 0; axis < 3; ++axis) {
      record.transform.matrix[axis][axis] = 1.0f;
      record.transform.matrix[axis][3] = tile.place[static_cast<size_t>(axis)];
    }
    record.instanceCustomIndex = kLandBase + tile.table;
    // Bounced light keeps to what the first kind meets, the coarsest.
    record.mask = node.kinds == (1u << kRays) - 1 ? kShadowCasterMask | kWholeMask : node.kinds << 4 | ((node.kinds & 1u) != 0 ? kWholeMask : 0u);
    record.flags = 0; // it has an underside: landSides() in ray_hit.glsl
    record.accelerationStructureReference = tile.address;
    list[recordCount++] = record;
    stats.triangles += tile.triangles;
  }
  check(vmaFlushAllocation(r.allocator, records[frameSlot].allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
}

// One frame's work. `completed`: the last step whose commands the GPU has finished.
void LandStream::step(VkCommandBuffer cmd, uint64_t completed, uint32_t frameSlot) {
  while (!later.empty() && later.front().tick <= completed) {
    later.front().act();
    later.pop_front();
  }
  // Earlier frames' commands may still read what this one writes over or reads after them.
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR,
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                VK_ACCESS_2_SHADER_STORAGE_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_ACCELERATION_STRUCTURE_READ_BIT_KHR | VK_ACCESS_2_ACCELERATION_STRUCTURE_WRITE_BIT_KHR);
  sendCorners(completed);
  buildArrived(cmd);
  compact(cmd, completed);
  makeRoom();
  chooseInTurn();
  askFor(cmd);
  writeRecords(frameSlot);
  // Calm once everything wanted is there.
  calmFor = requests.empty() ? calmFor + 1 : 0; // of every kind
  const bool calm = calmFor > (r.landSettings.wait || loading ? 0 : kRays * kTurn) && evaluating.empty() && netting == 0 && arrived.empty() && freshNodes == 0;
  if (calm && !settled) {
    stats.settledMs = static_cast<float>(since(unsettledSince));
  } else if (!calm && settled) {
    unsettledSince = Clock::now();
  }
  settled = calm;
  stats.settled = calm;
  stats.tiles = recordCount;
  stats.waiting = static_cast<uint32_t>(requests.size());
  stats.worst = worst;
  stats.bare = bare;
  stats.coarser = coarser;
  for (size_t p = 0; const Pool *pool : {&texels, &geometry, &structures}) {
    stats.filled[p++] = pool->filled();
  }
  stats.usedMb = static_cast<float>(static_cast<double>(texels.used + geometry.used + structures.used) / (1 << 20));
}

// ---------------------------------------------------------------- the renderer's side

void Renderer::Impl::startLand() {
  land = std::make_shared<LandStream>(*this);
  land->prepare();
}

LandStats Renderer::landStats() const {
  LandStats stats = impl_->land ? impl_->land->stats : LandStats{};
  stats.stands = impl_->stands ? impl_->stands->count : 0;
  stats.seen = impl_->landSettings.standsSeen * (impl_->stands ? impl_->stands->fit : 1.0f);
  return stats;
}

VkDeviceAddress Renderer::Impl::landMake() const { return land->make.address; }

VkDeviceAddress Renderer::Impl::structureAddress(VkAccelerationStructureKHR handle) const {
  VkAccelerationStructureDeviceAddressInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
  info.accelerationStructure = handle;
  return dispatch.getAccelerationStructureDeviceAddressKHR(&info);
}

// Before a frame's scene is written: whether the land is drawn, and where it is.
bool Renderer::Impl::beginLand(GpuRadianceCache &scene, uint32_t rockMaterial) {
  const bool before = landOn;
  landOn = land && landSettings.on && land->ready();
  landLeft = before && !landOn;
  if (landOn) {
    land->material = rockMaterial;
    scene.ground = land->table.address;
    scene.land = land->look.address;
    scene.loose = stands && landSettings.stands ? stands->looseThings(static_cast<uint32_t>(frameNumber % kFramesInFlight)) : 0;
  }
  return landOn;
}

void Renderer::Impl::recordLand(VkCommandBuffer cmd, uint32_t frameSlot, const Camera &camera, Vec3 towardsLight) {
  landEye = camera.position;
  landView.look(camera, static_cast<float>(swapchain.extent.width) / static_cast<float>(swapchain.extent.height), static_cast<float>(swapchain.extent.height), towardsLight);
  if (!landOn) {
    return;
  }
  LandStream &l = *land;
  l.eye = camera.position;
  l.forward = camera.forward();
  // Texels are about a pixel of the finished picture, triangles eight. Beside the middle a
  // pixel covers less of an angle, at the edge of a wide view much less: between the two.
  const float tall = std::tan(0.5f * camera.fovY), wide = tall * static_cast<float>(swapchain.extent.width) / static_cast<float>(swapchain.extent.height);
  l.pixel = 2.0f * tall / static_cast<float>(swapchain.extent.height);
  l.angle = 0.64f * static_cast<float>(kTexelsPerCell) * 2.0f * tall / static_cast<float>(swapchain.extent.height) / std::sqrt(1.0f + wide * wide);
  if (landSettings.wait || l.tick == 0) { // for pictures: everything at once, however long it takes; and as the last of loading, for a while
    const double most = landSettings.wait ? 60000.0 : 3000.0;
    check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
    const Clock::time_point start = Clock::now();
    l.perStep = 48;
    l.loading = true;
    uint32_t calm = 0;
    while (calm < 3 && since(start) < most) {
      ++l.tick;
      submitNow([&](VkCommandBuffer now) { l.step(now, l.tick - 1, frameSlot); });
      calm = l.settled ? calm + 1 : 0;
    }
    l.loading = false;
  } else {
    // As many squares as fit the time there is for them, more time the softer the picture is. By
    // what the last ones took: a square of rock costs three times as much as one of meadow, and
    // the first few most of all.
    // As much land a second at any frame rate over 60: the eye moves by the second.
    const float budget = landSettings.budgetMs * std::min(60.0f * cloudFrameSeconds, 1.0f) *
                         (l.bare > 0 ? 3.0f : std::clamp(l.worst / 1.3f, 1.0f, 3.0f)); // the coarsest kind of rays is 1.3 times off by design
    for (uint32_t i = 0; i < passTimeCount; ++i) {
      const uint32_t asked = l.askedIn[(l.tick + 1) % kFramesInFlight];
      if (std::strcmp(passTimes[i].name, "land") == 0 && asked > 0) {
        l.fits = passTimes[i].ms < budget ? std::max(l.fits, std::min(l.fits + 1.0f, static_cast<float>(asked) + 2.0f)) : l.fits * std::max(budget / passTimes[i].ms, 0.7f);
      }
    }
    l.fits = std::clamp(l.fits, 2.0f, 64.0f);
    l.perStep = static_cast<uint32_t>(l.fits);
  }
  ++l.tick;
  const Clock::time_point start = Clock::now();
  l.step(cmd, l.tick > kFramesInFlight ? l.tick - kFramesInFlight : 0, frameSlot);
  l.stats.cpuMs = static_cast<float>(since(start));
  const float seen = landSettings.stands && stands ? stands->seen() : 1e9f; // none: none painted either
  const uint32_t whole = std::ranges::all_of(l.shown, &LandStream::Shown::whole) ? 1 : 0;
  const uint32_t relief = landSettings.relief ? 1 : 0;
  if (l.seen != seen || l.sway != plantsSway() || l.whole != whole || l.relief != relief || l.leafPixels != landSettings.leafPixels) { // the far view paints what isn't there any more
    l.whole = whole;
    l.relief = relief;
    l.leafPixels = landSettings.leafPixels;
    l.seen = seen;
    l.sway = plantsSway();
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, seen), sizeof(float), &l.seen);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, sway), sizeof(float), &l.sway);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, whole), sizeof(uint32_t), &whole);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, relief), sizeof(uint32_t), &relief);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, leafPixels), sizeof(float), &l.leafPixels);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
  }
}

std::map<uint32_t, LandTileName> Renderer::Impl::landTileNames() const {
  std::map<uint32_t, LandTileName> names;
  if (land) {
    for (const int32_t index : land->recorded) {
      const LandStream::Node &node = land->nodes[static_cast<size_t>(index)];
      names[node.tile.table] = {node.cell, node.net};
    }
  }
  return names;
}

uint32_t Renderer::Impl::copyLandRecords(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind) {
  if (!landOn || land->recordCount == 0) {
    return 0;
  }
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  const VkBufferCopy copy{0, behind * kRecord, land->recordCount * kRecord};
  vkCmdCopyBuffer(cmd, land->records[frameSlot].buffer, tlasRecords.buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
  return land->recordCount;
}

} // namespace meridian
