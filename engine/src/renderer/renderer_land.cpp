// The land near the eye, made as it is needed (terrain/land_tiles.h, ground_cover.h). Squares
// of rock walls and ground halve toward the eye. Each frame picks the squares it wants, has
// the GPU make the points of a few that are missing, the most needed first, and lays nets of
// triangles over points that have come back, on threads of its own. Nothing here waits for
// anything: until a square is there its parent is shown, and before that the land as it
// looks from afar. What was made is kept while there is room.
#include "pipeline_registry.h"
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
#include <map>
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
double since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

constexpr float kFinest = 0.004f;       // the smallest cell, m
constexpr float kGroundRange = 1e9f;    // the ground is made of tiles as far as there is land
constexpr float kRockRange = 380.0f;    // and rock
constexpr float kLookAgain = 12.0f;     // walls are looked for again after so much of a way, m
constexpr VkDeviceSize kBlockBytes = 24; // 4 x 4 texels: land_tile.comp
constexpr float kStandsIn = 6.0f;      // a square stands in for finer ones up to so many times too coarse
constexpr uint32_t kMostSlots = 128;    // squares on their way at once
constexpr uint32_t kBuildsAtOnce = 64;  // structures in one frame
constexpr uint32_t kLooks = 5;          // along a square's side, to know how far it is
constexpr VkDeviceSize kScratchBytes = VkDeviceSize{kTileTexels + 2} * (kTileTexels + 2) * 8; // the texels and one around them
// Rounded up: what two threads read never shares a piece of cache the device may handle whole.
constexpr VkDeviceSize kCornerBytes = ((VkDeviceSize{kNetCorners} * kNetCorners + 1) * sizeof(float) + 255) / 256 * 256;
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
  // Nothing: no surface there. Thin: so little of it that this size shows none. Refused: too
  // large to be made. Finer ones take the place of the last two.
  enum class State : uint8_t { Missing, Coming, Ready, Nothing, Thin, Refused };
  struct Source {
    std::unique_ptr<TileSource> surface;
    std::optional<RockWall> wall;
    int32_t root = -1;
    uint32_t sheet = ~0u;
    bool gone = false; // too far away: goes once nothing of it is on its way
  };
  struct Node {
    float x = 0, y = 0, cell = 0; // its lower corner on the source's plane
    std::array<float, kLooks * kLooks> depths{};
    uint32_t source = 0;
    std::array<int32_t, 4> children{-1, -1, -1, -1};
    int32_t parent = -1;
    State state = State::Missing;
    bool free = true, behind = false;
    float ratio = 0; // how many times too coarse it is for where the eye is
    uint64_t seen = 0; // the tick it was last of use
    Tile tile;
  };
  struct Request {
    float urgency;
    int32_t node;
  };
  // A square on its way: points on the GPU, corners on the CPU, triangles in staging memory.
  struct Slot {
    int32_t node = -1;
    const TileSource *surface = nullptr;
    uint64_t tick = 0; // when its points were asked for
    Pool::Part staging;
    uint32_t vertices = 0, indices = 0, first = 0, size = 0;
    float base = 0;
    bool worn = false, any = false; // `any`: some of it is there
    bool refused = false;
    GpuLandJob job{};
  };
  struct Later {
    uint64_t tick;
    std::function<void()> act;
  };
  struct Found {
    std::vector<RockWall> all;
    std::vector<std::pair<RockWall, std::unique_ptr<RockSource>>> fresh;
    std::vector<std::vector<uint32_t>> sheets;
  };

  void prepare(std::filesystem::path path);
  void makeGpuData();
  bool ready();
  void step(VkCommandBuffer cmd, uint64_t completed, uint32_t frameSlot);

  // The parts of a step.
  void sendCorners(uint64_t completed);
  void netWorker(const std::stop_token &stop);
  void compare(const Slot &slot, std::span<const float> depths);
  void buildArrived(VkCommandBuffer cmd);
  void compact(VkCommandBuffer cmd, uint64_t completed);
  void lookForWalls(VkCommandBuffer cmd);
  void choose();
  bool visit(int32_t node);
  void askFor(VkCommandBuffer cmd);
  void makeRoom();
  void dropTile(Tile &tile);
  void dropNode(int32_t node);
  bool anyComing(int32_t node) const;
  bool idle(const std::array<int32_t, 4> &children) const;
  int32_t newNode(uint32_t source, float x, float y, float cell, int32_t parent);
  void writeRecords(uint32_t frameSlot);
  void defer(std::function<void()> act) { later.push_back({tick, std::move(act)}); }
  void upload(VkCommandBuffer cmd, const Buffer &to, VkDeviceSize offset, const void *data, VkDeviceSize bytes);

  Renderer::Impl &r;
  std::future<void> preparing;
  std::shared_ptr<const RockFace> rock;
  std::unique_ptr<GroundCover> cover;
  std::vector<uint32_t> farColours, causes;
  std::vector<std::vector<std::array<uint32_t, 2>>> halves; // the rock's scan, then each layer's
  std::vector<RockTexel> wearTexels;
  bool onGpu = false;

  // Fixed while the land is.
  std::vector<Buffer> owned;
  float sway = 1.0f;
  uint32_t whole = 0; // GpuLandLook
  float seen = 1.0f; // what the far view knows of LandSettings::standsSeen
  Buffer make, look, wear, table, scratch, corners, jobs, buildScratch, sheets, staging;
  std::array<Buffer, kFramesInFlight> records;
  Pool texels, geometry, structures, stagingPool;
  std::mutex stagingLock;
  VkPipelineLayout layout = VK_NULL_HANDLE;
  VkPipeline points = VK_NULL_HANDLE, finish = VK_NULL_HANDLE;
  VkQueryPool sizes = VK_NULL_HANDLE;
  uint32_t slotCount = kMostSlots, sheetCount = 0; // as many as the memory allows
  size_t finest = 0;                               // the level of the scans that is kept
  VkDeviceSize cap = 0;
  uint32_t material = 0;
  VkDeviceSize scratchAlignment = 256;

  std::vector<Source> sources;
  std::map<RockWall, uint32_t> walls;
  std::vector<uint32_t> freeSources, freeSheets, freeTable;
  std::vector<Node> nodes;
  std::vector<int32_t> freeNodes, drawn, open; // `open`: nothing covers them yet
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
  std::future<Found> looking;
  Found found;
  size_t foundNext = 0; // of its fresh walls
  Vec3 lookedAt{1e9f, 0, 0};

  std::vector<std::jthread> workers;
  std::mutex netLock;
  std::condition_variable_any netWork;
  std::deque<uint32_t> toNet;
  std::vector<uint32_t> netted;
  std::atomic<uint32_t> netting = 0;
  std::mutex checkLock;
  std::array<std::vector<float>, 2> apart; // land.check: ground, rock

  uint64_t tick = 0, serials = 0;
  size_t swept = 0;    // how far the search for forgotten squares has come
  bool tight = false;  // something found no room
  Vec3 eye, forward{0, 0, -1};
  float angle = 0.002f, coarser = 1.0f; // a cell's size over its distance; what room makes of it
  float worst = 1.0f;                   // how much too coarse the worst square in view is
  uint32_t bare = 0;                    // how many in view nothing covers yet
  uint32_t perStep = 16, freshNodes = 0, recordCount = 0;
  float msPerTile = 0.25f; // measured as it goes; a careful start for slow GPUs
  std::array<uint32_t, kFramesInFlight> askedIn{};
  Clock::time_point unsettledSince = Clock::now();
  bool settled = false;
  LandStats stats;
};

LandStream::~LandStream() {
  if (preparing.valid()) {
    preparing.wait();
  }
  if (looking.valid()) {
    looking.wait();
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
  for (size_t kind = 0; kind < apart.size(); ++kind) {
    if (std::vector<float> &all = apart[kind]; !all.empty()) {
      std::ranges::sort(all);
      std::printf("Land check, %s: GPU and CPU differ by %.4f mm in the middle, %.3f mm at 99 of 100 places, %.1f mm at most (%zu places)\n", kind == 0 ? "ground" : "rock", 1e3 * all[all.size() / 2],
                  1e3 * all[all.size() * 99 / 100], 1e3 * all.back(), all.size());
    }
  }
  if (layout != VK_NULL_HANDLE) {
    destroyPipeline(r.device.device, points);
    destroyPipeline(r.device.device, finish);
    vkDestroyPipelineLayout(r.device.device, layout, nullptr);
    vkDestroyQueryPool(r.device.device, sizes, nullptr);
  }
}

// Works out what lies where. Takes some seconds, on a thread of its own while the rest loads.
void LandStream::prepare(std::filesystem::path path) {
  // A fifth of the memory the GPU has, unless less is free or a number is asked for.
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
  cap = r.landSettings.memoryMb > 0 ? VkDeviceSize{r.landSettings.memoryMb} << 20 : std::min(size / 7 * 2, open / 2);
  cap = std::max(cap, kLeast);
  finest = cap < (VkDeviceSize{2200} << 20) ? 1 : 0;
  slotCount = std::clamp(static_cast<uint32_t>(cap >> 25), 32u, kMostSlots);
  sheetCount = std::clamp(static_cast<uint32_t>(cap >> 21), 320u, 1536u);
  std::printf("Land: %.0f of the GPU's %.0f MiB\n", static_cast<double>(cap) / (1 << 20), static_cast<double>(size) / (1 << 20));
  preparing = std::async(std::launch::async, [this, path = std::move(path)] {
    const Clock::time_point start = Clock::now();
    const Heightfield &land = r.heightfield;
    cover = std::make_unique<GroundCover>(land, path);
    rock = cover->rockFace();
    farColours = cover->farColours();
    causes = cover->causeTexels();
    halves.push_back(surfaceHalves(rock->worn(), finest));
    for (const GroundCover::Layer &layer : cover->made()) {
      halves.push_back(surfaceHalves(layer.scan, finest));
    }
    wearTexels = surfaceTexels(rock->worn(), finest);
    std::printf("Land: what lies where, worked out in %.0f ms\n", since(start));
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
  for (uint32_t count = lookData.bandCount; count > 0; count /= 2) {
    const float step = lookData.bandStep * static_cast<float>(lookData.bandCount / count);
    for (uint32_t i = 0; i < count; ++i) {
      const RockFace::Band band = rock->band(lookData.bandBottom + (static_cast<float>(i) + 0.5f) * step, 0.5f * step);
      bands.push_back({mean.x * band.tint.x, mean.y * band.tint.y, mean.z * band.tint.z, band.back});
    }
  }
  lookData.colours = giveAll(farColours).address;
  lookData.stands = r.standTints();
  lookData.shapes = r.standShapes();
  wear = giveAll(wearTexels);
  lookData.wear = wear.address;
  lookData.wearSize = rock->worn().size() >> finest;
  lookData.wearMetres = rock->worn().metres();
  std::tie(lookData.kinds, lookData.kindCount) = r.standKinds();
  data.causes = lookData.causes = giveAll(causes).address;
  lookData.bands = giveAll(bands).address;
  look = give(&lookData, sizeof(lookData));

  const auto surface = [&](const SurfaceLevels &levels, const std::vector<std::array<uint32_t, 2>> &from) {
    return GpuMadeSurface{giveAll(from).address, levels.size() >> finest, levels.metres()};
  };
  const RockRecipe &recipe = rock->recipe();
  const std::vector<std::array<float, 8>> beds = rock->bedTable();
  data.beds = giveAll(beds).address;
  data.loud = giveAll(rock->loudTable()).address;
  data.heightTexture = r.terrain.heightTexture;
  data.bands = lookData.bands;
  data.worn = surface(rock->worn(), halves[0]);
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
  data.heightsWidth = r.heightfield.width;
  data.heightsHeight = r.heightfield.height;
  data.heightsSpacing = r.heightfield.spacing;
  data.minHeight = r.heightfield.minHeight;
  data.heightScale = r.heightfield.heightScale;
  data.bandBottom = lookData.bandBottom;
  data.bandStep = lookData.bandStep;
  data.bandCount = lookData.bandCount;
  data.layerCount = static_cast<uint32_t>(cover->made().size());
  for (uint32_t i = 0; i < data.layerCount; ++i) {
    const GroundCover::Layer &layer = cover->made()[i];
    GpuGroundLayer &to = data.layers[i];
    to.scan = surface(layer.scan, halves[i + 1]);
    to.piece = layer.recipe.piece;
    to.relief = layer.recipe.relief;
    to.rockColour = layer.recipe.rockColour;
    to.damp = layer.recipe.damp;
    to.low = layer.low;
    to.spread = layer.spread;
    std::ranges::copy(layer.recipe.steepness, to.steepness);
    std::ranges::copy(layer.recipe.debris, to.debris);
    std::ranges::copy(layer.recipe.water, to.water);
    std::ranges::copy(layer.recipe.stream, to.stream);
    std::ranges::copy(layer.recipe.altitude, to.altitude);
  }
  make = give(&data, sizeof(data));
  farColours = {};
  causes = {};
  halves = {};
  wearTexels = {};

  constexpr VmaAllocationCreateFlags kWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  scratch = own(r.createBuffer(kScratchBytes * slotCount, kStorage, 0));
  corners = own(r.createBuffer(kCornerBytes * slotCount, kStorage, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT));
  jobs = own(r.createBuffer(VkDeviceSize{sizeof(GpuLandJob)} * 2 * kMostSlots * kFramesInFlight, kStorage, kWrite));
  sheets = own(r.createBuffer(VkDeviceSize{RockSheet::texelCount()} * 4 * sheetCount, kStorage | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0));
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
  fixed += scratch.size + sheets.size + buildScratch.size;
  const VkDeviceSize room = std::max(cap > fixed ? cap - fixed : 0, VkDeviceSize{256} << 20);
  const auto pool = [&](Pool &to, double share, VkBufferUsageFlags usage) {
    const auto bytes = std::min(static_cast<VkDeviceSize>(static_cast<double>(room) * share), mostInOne - 65536) & ~VkDeviceSize{65535};
    to.make(own(r.createBuffer(bytes, usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT, 0, 256)), bytes);
  };
  pool(texels, 0.35, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
  pool(geometry, 0.25, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR);
  pool(structures, 0.40, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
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
  finish = createComputePipeline(r.device.device, "land_texels.comp", layout);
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
  numbers(freeSheets, sheetCount);
  numbers(freeTable, kMaxLandTiles);
  numbers(freeSlots, slotCount);

  Source ground;
  ground.surface = std::make_unique<GroundSource>(*cover, r.heightfield, kGroundRange);
  sources.push_back(std::move(ground));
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

int32_t LandStream::newNode(uint32_t source, float x, float y, float cell, int32_t parent) {
  int32_t index;
  if (freeNodes.empty()) {
    index = static_cast<int32_t>(nodes.size());
    nodes.emplace_back();
  } else {
    index = freeNodes.back();
    freeNodes.pop_back();
  }
  Node &node = nodes[static_cast<size_t>(index)];
  node = Node{};
  node.x = x;
  node.y = y;
  node.cell = cell;
  node.source = source;
  node.parent = parent;
  node.free = false;
  node.seen = tick;
  const TileSource &surface = *sources[source].surface;
  const float size = cell * kTileCells;
  float bare = 0.0f;
  for (uint32_t j = 0; j < kLooks; ++j) {
    for (uint32_t i = 0; i < kLooks; ++i) {
      const TileSource::Look p = surface.look(x + size * static_cast<float>(i) / (kLooks - 1), y + size * static_cast<float>(j) / (kLooks - 1));
      node.depths[j * kLooks + i] = p.depth;
      bare = std::max(bare, p.bare);
    }
  }
  const bool outside = x > 0.5f * surface.width || x + size < -0.5f * surface.width || y > 0.5f * surface.height || y + size < -0.5f * surface.height;
  // Looked at every half metre or closer, what is there can't be missed.
  if (outside || (size < 0.5f * (kLooks - 1) && bare < 0.01f)) {
    node.state = State::Nothing;
  }
  ++freshNodes;
  return index;
}

bool LandStream::anyComing(int32_t index) const {
  const Node &node = nodes[static_cast<size_t>(index)];
  bool any = node.state == State::Coming;
  for (const int32_t child : node.children) {
    any = any || (child >= 0 && anyComing(child));
  }
  return any;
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
  const TileSource &surface = *sources[node->source].surface;
  const Vec3 from = eye - surface.middle;
  const float ex = dot(from, surface.along), ey = dot(from, surface.up), ez = dot(from, surface.out), size = node->cell * kTileCells;
  // The nearest of the places looked at, and of the one right before the eye.
  float nearest = 1e18f;
  const float step = size / (kLooks - 1);
  for (uint32_t j = 0; j < kLooks; ++j) {
    const float dy = node->y + static_cast<float>(j) * step - ey;
    for (uint32_t i = 0; i < kLooks; ++i) {
      const float dx = node->x + static_cast<float>(i) * step - ex, dz = node->depths[j * kLooks + i] - ez;
      nearest = std::min(nearest, dx * dx + dy * dy + dz * dz);
    }
  }
  {
    const float x = std::clamp(ex, node->x, node->x + size), y = std::clamp(ey, node->y, node->y + size);
    float depth;
    if (size > 4.0f) { // too much lies between the places looked at
      depth = surface.look(x, y).depth;
    } else {
      const float u = std::min((x - node->x) / step, kLooks - 1.001f), v = std::min((y - node->y) / step, kLooks - 1.001f);
      const auto i = static_cast<uint32_t>(u), j = static_cast<uint32_t>(v);
      const float *d = &node->depths[j * kLooks + i], a = u - static_cast<float>(i), b = v - static_cast<float>(j);
      depth = std::lerp(std::lerp(d[0], d[1], a), std::lerp(d[kLooks], d[kLooks + 1], a), b);
    }
    nearest = std::min(nearest, (x - ex) * (x - ex) + (y - ey) * (y - ey) + (depth - ez) * (depth - ez));
  }
  nearest = std::max(std::sqrt(nearest), 0.05f);
  if (nearest > surface.range) {
    return true;
  }
  // Behind the back half as fine will do.
  const float middle = node->depths[kLooks * kLooks / 2];
  const Vec3 to = surface.middle + surface.along * (node->x + 0.5f * size) + surface.up * (node->y + 0.5f * size) + surface.out * middle - eye;
  const float away = length(to), ahead = dot(to, forward);
  const bool behind = ahead < -0.7f * size && ahead < -0.25f * away;
  const float seen = behind ? 1.8f : 1.0f;
  const float ratio = node->cell / (1.4f * angle * coarser * r.landSettings.coarser * seen * nearest);
  node->ratio = ratio;
  node->behind = behind;
  const float urgency = ratio * (behind ? 0.25f : 1.0f);
  const size_t mark = drawn.size(), openMark = open.size();
  const auto childrenCover = [&] {
    bool all = true;
    for (size_t c = 0; c < 4; ++c) {
      const int32_t child = nodes[static_cast<size_t>(index)].children[c];
      all = (child >= 0 && visit(child)) && all;
    }
    return all;
  };
  const bool finest = node->cell <= 1.5f * kFinest;
  if (node->state == State::Thin && (finest || ratio < 0.3f)) {
    return true; // less than a pixel of it
  }
  if ((ratio > 1.0f || node->state == State::Thin || node->state == State::Refused) && !finest) {
    if (node->children[0] < 0 && freshNodes < 600) {
      const float half = 0.5f * size, x = node->x, y = node->y, cell = 0.5f * node->cell;
      const uint32_t source = node->source;
      for (int c = 0; c < 4; ++c) {
        const int32_t child = newNode(source, x + (c & 1 ? half : 0.0f), y + (c & 2 ? half : 0.0f), cell, index);
        nodes[static_cast<size_t>(index)].children[static_cast<size_t>(c)] = child;
      }
      node = &nodes[static_cast<size_t>(index)];
    }
    if (node->children[0] >= 0 && childrenCover()) {
      return true; // it may go, when room is short
    }
    node = &nodes[static_cast<size_t>(index)];
    if (ratio > kStandsIn && node->children[0] >= 0) {
      return true; // far too coarse to stand in for them: what is there stays, the rest is bare for now
    }
    node->seen = tick;
    if (node->state == State::Missing && size < 2.5f * surface.range) { // it stands in for them until they are there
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

void LandStream::choose() {
  drawn.clear();
  open.clear();
  requests.clear();
  freshNodes = 0;
  for (uint32_t s = 0; s < sources.size(); ++s) {
    if (!sources[s].surface || sources[s].gone) {
      continue;
    }
    if (sources[s].root < 0) {
      if (freshNodes > 600) {
        continue;
      }
      const TileSource &surface = *sources[s].surface;
      float cell = kFinest;
      while (cell * kTileCells < 0.999f * std::max(surface.width, surface.height)) {
        cell *= 2.0f;
      }
      const float half = 0.5f * cell * kTileCells;
      const int32_t root = newNode(s, -half, -half, cell, -1);
      sources[s].root = root;
    }
    visit(sources[s].root);
  }
  worst = 1.0f;
  for (const int32_t index : drawn) {
    const Node &node = nodes[static_cast<size_t>(index)];
    worst = node.behind ? worst : std::max(worst, node.ratio);
  }
  bare = static_cast<uint32_t>(std::ranges::count_if(open, [&](int32_t index) { return !nodes[static_cast<size_t>(index)].behind; }));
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
  if (filled < 0.90f && !tight) {
    if (filled < 0.70f && coarser > 1.0f) {
      coarser = std::max(coarser * 0.998f, 1.0f);
    }
    return;
  }
  std::vector<std::pair<uint64_t, int32_t>> old;
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (!nodes[i].free && nodes[i].state == State::Ready && nodes[i].seen + 20 < tick) {
      old.push_back({nodes[i].seen, static_cast<int32_t>(i)});
    }
  }
  tight = false;
  if (old.empty()) {
    coarser = std::min(coarser * 1.01f, 4.0f);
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

// ---------------------------------------------------------------- walls

void LandStream::lookForWalls(VkCommandBuffer cmd) {
  if (looking.valid() && looking.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    found = looking.get();
    foundNext = 0;
  // The list is in order; a wall that isn't on it is out of reach.
    for (auto it = walls.begin(); it != walls.end();) {
      if (std::ranges::binary_search(found.all, it->first)) {
        ++it;
      } else {
        sources[it->second].gone = true;
        it = walls.erase(it);
      }
    }
  }
  constexpr size_t kAtOnce = 48; // their shapes are copied to the GPU in this frame
  for (size_t n = 0; n < kAtOnce && foundNext < found.fresh.size() && !freeSheets.empty(); ++n, ++foundNext) {
    uint32_t s;
    if (freeSources.empty()) {
      s = static_cast<uint32_t>(sources.size());
      sources.emplace_back();
    } else {
      s = freeSources.back();
      freeSources.pop_back();
    }
    Source source;
    source.wall = found.fresh[foundNext].first;
    source.surface = std::move(found.fresh[foundNext].second);
    source.sheet = freeSheets.back();
    freeSheets.pop_back();
    const VkDeviceSize bytes = found.sheets[foundNext].size() * sizeof(uint32_t);
    upload(cmd, sheets, source.sheet * bytes, found.sheets[foundNext].data(), bytes);
    walls[*source.wall] = s;
    sources[s] = std::move(source);
  }
  const bool more = foundNext < found.fresh.size() && !freeSheets.empty();
  for (uint32_t s = 1; s < sources.size(); ++s) {
    Source &source = sources[s];
    if (source.gone && source.surface && (source.root < 0 || !anyComing(source.root))) {
      if (source.root >= 0) {
        dropNode(source.root);
      }
      defer([this, sheet = source.sheet] { freeSheets.push_back(sheet); });
      source = {};
      freeSources.push_back(s);
    }
  }
  if (looking.valid() || more || length(eye - lookedAt) < kLookAgain) {
    return;
  }
  lookedAt = eye;
  std::vector<RockWall> known;
  for (const auto &[wall, source] : walls) {
    known.push_back(wall);
  }
  looking = std::async(std::launch::async, [this, at = eye, known = std::move(known)] {
    stepBack();
    Found result;
    result.all = cover->wallsAround(at.x, at.z, kRockRange + 2.0f * kLookAgain);
    std::vector<RockWall> fresh;
    std::ranges::set_difference(result.all, known, std::back_inserter(fresh));
    // Those nearby first, for when there are too many.
    const auto away = [&](const RockWall &wall) {
      const float turn = 6.2831853f * static_cast<float>(wall.way) / RockWall::kWays;
      const Vec3 out{std::cos(turn), 0.0f, std::sin(turn)}, along{out.z, 0.0f, -out.x};
      const auto middle = [](int block) { return (static_cast<float>(block) + 0.5f) * RockWall::kSize; };
      return length(along * middle(wall.along) + out * middle(wall.out) + Vec3{0.0f, middle(wall.up), 0.0f} - at);
    };
    std::ranges::sort(fresh, {}, away);
    result.fresh.resize(fresh.size());
    result.sheets.resize(fresh.size());
    std::atomic<size_t> next = 0;
    std::vector<std::jthread> threads;
    for (unsigned t = 0; t < helpers(); ++t) {
      threads.emplace_back([&] {
        stepBack();
        for (size_t i = next++; i < fresh.size(); i = next++) {
          auto source = std::make_unique<RockSource>(*rock, r.heightfield, fresh[i], cover->rockSteepness());
          source->range = kRockRange;
          result.sheets[i] = source->sheet().texels();
          result.fresh[i] = {fresh[i], std::move(source)};
        }
      });
    }
    threads.clear();
    return result;
  });
}

// ---------------------------------------------------------------- making

void LandStream::askFor(VkCommandBuffer cmd) {
  const uint32_t frame = static_cast<uint32_t>(tick % kFramesInFlight);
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
    const Source &source = sources[node.source];
    slot.surface = source.surface.get();
    GpuLandJob &job = slot.job;
    job.scratch = scratch.address + index * kScratchBytes;
    job.corners = corners.address + index * kCornerBytes;
    job.x = node.x;
    job.y = node.y;
    job.cell = node.cell;
    if (source.wall) {
      const auto &wall = static_cast<const RockSource &>(*source.surface);
      job.sheet = sheets.address + VkDeviceSize{source.sheet} * RockSheet::texelCount() * 4;
      job.start = wall.start();
      job.middle[0] = wall.middle.x;
      job.middle[1] = wall.middle.y;
      job.middle[2] = wall.middle.z;
      job.along[0] = wall.along.x;
      job.along[1] = wall.along.z;
    }
    list[i] = job;
    node.state = State::Coming;
    evaluating.push_back(index);
  }
  check(vmaFlushAllocation(r.allocator, jobs.allocation, VkDeviceSize{frame} * 2 * kMostSlots * sizeof(GpuLandJob), count * sizeof(GpuLandJob)), "vmaFlushAllocation");
  const GpuLandPush push{make.address, jobs.address + VkDeviceSize{frame} * 2 * kMostSlots * sizeof(GpuLandJob)};
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, points);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  constexpr uint32_t kGroups = (kTileWide + 7) / 8;
  vkCmdDispatch(cmd, kGroups, kGroups, static_cast<uint32_t>(count));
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
  std::vector<float> depths(static_cast<size_t>(kNetCorners) * kNetCorners);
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
    const auto *from = reinterpret_cast<const float *>(static_cast<const char *>(corners.mapped) + index * kCornerBytes);
    std::copy_n(from, depths.size(), depths.begin());
    slot.worn = from[depths.size()] > 0.0f;
    if (r.landSettings.check) {
      compare(slot, depths);
    }
    // The texels that will be asked for: those under corners that have a surface.
    int left = kTileCells, right = -1, low = kTileCells, high = -1;
    float base = 0.0f, count = 0.0f;
    for (int j = 0; j <= kTileCells; ++j) {
      for (int i = 0; i <= kTileCells; ++i) {
        const float d = depths[static_cast<size_t>(j + kNetAround) * kNetCorners + static_cast<size_t>(i + kNetAround)];
        if (d > 0.5f * kNothing) {
          left = std::min(left, i);
          right = std::max(right, i);
          low = std::min(low, j);
          high = std::max(high, j);
          base += d;
          count += 1.0f;
        }
      }
    }
    slot.vertices = slot.indices = 0;
    slot.any = right >= 0;
    if (right > left && high > low) {
      slot.base = base / count;
      slot.first = static_cast<uint32_t>(left * kTexelsPerCell) | static_cast<uint32_t>(low * kTexelsPerCell) << 16;
      slot.size = static_cast<uint32_t>((right - left) * kTexelsPerCell + 1) | static_cast<uint32_t>((high - low) * kTexelsPerCell + 1) << 16;
      slot.refused = !net.make(depths, *slot.surface, slot.job.x, slot.job.y, slot.base, slot.job.cell, slot.worn);
      const VkDeviceSize vertexBytes = net.vertices.size() * sizeof(TileNet::Vertex), indexBytes = net.indices.size() * sizeof(uint32_t);
      slot.refused = slot.refused || vertexBytes + indexBytes > stagingPool.size / 8;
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

// land.check: the GPU's depths against those the CPU makes for the same places.
void LandStream::compare(const Slot &slot, std::span<const float> depths) {
  const std::unique_ptr<TileSource::Reader> reader = slot.surface->reader();
  std::vector<float> found;
  for (int j = 0; j <= kTileCells; j += 9) {
    for (int i = 0; i <= kTileCells; i += 9) {
      const float gpu = depths[static_cast<size_t>(j + kNetAround) * kNetCorners + static_cast<size_t>(i + kNetAround)];
      const TileSource::Sample cpu = reader->at(slot.job.x + static_cast<float>(i) * slot.job.cell, slot.job.y + static_cast<float>(j) * slot.job.cell, slot.job.cell / kTexelsPerCell);
      if (gpu > 0.5f * kNothing && cpu.bare > 0.5f) {
        found.push_back(std::abs(gpu - cpu.depth));
      }
    }
  }
  const std::scoped_lock lock(checkLock);
  std::vector<float> &all = apart[slot.surface->floor ? 0 : 1];
  all.insert(all.end(), found.begin(), found.end());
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
    if (slot.indices == 0) {
      node.state = slot.refused ? State::Refused : slot.any ? State::Thin : State::Nothing;
      release();
      continue;
    }
    const uint32_t columns = slot.size & 0xffffu, rows = slot.size >> 16u, triangles = slot.indices / 3;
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
    if (!placed(texels, tile.texels, VkDeviceSize{(columns + 3) / 4} * ((rows + 3) / 4) * kBlockBytes, 16) || !placed(geometry, tile.geometry, slot.staging.size, 16) ||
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

    const TileSource &surface = *sources[node.source].surface;
    const Vec3 place = surface.middle + surface.along * node.x + surface.up * node.y + surface.out * slot.base;
    tile.place = {place.x, place.y, place.z};
    GpuLandTile entry;
    entry.corner[0] = node.x;
    entry.corner[1] = node.y;
    entry.corner[2] = slot.base;
    entry.step = node.cell / kTexelsPerCell;
    entry.along[0] = surface.floor ? 2.0f : surface.along.x;
    entry.along[1] = surface.floor ? 0.0f : surface.along.z;
    entry.wearMetres = surface.sides().metres();
    entry.wearSize = surface.sides().size() >> finest;
    entry.texels = texels.buffer.address + tile.texels.offset;
    entry.wear = wear.address;
    entry.vertices = t.vertexData.deviceAddress;
    entry.indices = t.indexData.deviceAddress;
    entry.first = slot.first;
    entry.size = slot.size;
    entry.material = material;
    upload(cmd, table, tile.table * sizeof(entry), &entry, sizeof(entry));
    slot.job.texels = entry.texels;
    slot.job.first = slot.first;
    slot.job.size = slot.size;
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
  auto *list = static_cast<VkAccelerationStructureInstanceKHR *>(records[frameSlot].mapped);
  recordCount = 0;
  stats.triangles = 0;
  for (const int32_t index : drawn) {
    const Tile &tile = nodes[static_cast<size_t>(index)].tile;
    VkAccelerationStructureInstanceKHR record{};
    for (int axis = 0; axis < 3; ++axis) {
      record.transform.matrix[axis][axis] = 1.0f;
      record.transform.matrix[axis][3] = tile.place[static_cast<size_t>(axis)];
    }
    record.instanceCustomIndex = kLandBase + tile.table;
    record.mask = kShadowCasterMask | kWholeMask;
    record.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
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
  lookForWalls(cmd);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  buildArrived(cmd);
  compact(cmd, completed);
  makeRoom();
  choose();
  askFor(cmd);
  writeRecords(frameSlot);
  // Calm once everything wanted is there, and no wall is being looked for.
  const bool calm = requests.empty() && evaluating.empty() && netting == 0 && arrived.empty() && !looking.valid() && foundNext >= found.fresh.size() && freshNodes == 0;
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

void Renderer::setGroundCover(const std::filesystem::path &path) {
  impl_->land.reset();
  impl_->land = std::make_shared<LandStream>(*impl_);
  impl_->land->prepare(path);
}

LandStats Renderer::landStats() const {
  LandStats stats = impl_->land ? impl_->land->stats : LandStats{};
  stats.stands = impl_->standCount;
  stats.seen = impl_->standsSeen();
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
  }
  return landOn;
}

void Renderer::Impl::recordLand(VkCommandBuffer cmd, uint32_t frameSlot, const Camera &camera) {
  landEye = camera.position;
  if (!landOn) {
    return;
  }
  LandStream &l = *land;
  l.eye = camera.position;
  l.forward = camera.forward();
  // Texels are about a pixel of the finished picture, triangles eight. Beside the middle a
  // pixel covers less of an angle, at the edge of a wide view much less: between the two.
  const float tall = std::tan(0.5f * camera.fovY), wide = tall * static_cast<float>(swapchain.extent.width) / static_cast<float>(swapchain.extent.height);
  l.angle = 0.64f * static_cast<float>(kTexelsPerCell) * 2.0f * tall / static_cast<float>(swapchain.extent.height) / std::sqrt(1.0f + wide * wide);
  if (landSettings.wait) { // for pictures: everything at once, however long it takes
    check(vkDeviceWaitIdle(device.device), "vkDeviceWaitIdle");
    const Clock::time_point start = Clock::now();
    l.perStep = 48;
    uint32_t calm = 0;
    while (calm < 3 && since(start) < 60000.0) {
      ++l.tick;
      submitNow([&](VkCommandBuffer now) { l.step(now, l.tick - 1, frameSlot); });
      calm = l.settled ? calm + 1 : 0;
    }
  } else {
    // As many squares as fit the time there is for them; more while much is missing.
    for (uint32_t i = 0; i < passTimeCount; ++i) {
      const uint32_t asked = l.askedIn[(l.tick + 1) % kFramesInFlight];
      if (std::strcmp(passTimes[i].name, "land") == 0 && asked >= 4) {
        l.msPerTile = std::lerp(l.msPerTile, std::clamp(passTimes[i].ms / static_cast<float>(asked), 0.005f, 1.0f), 0.1f);
      }
    }
    const float budget = l.worst > 3.0f || l.bare > 8 ? landSettings.budgetMs * 3.0f : landSettings.budgetMs;
    l.perStep = std::clamp(static_cast<uint32_t>(budget / l.msPerTile), 2u, 64u);
  }
  ++l.tick;
  const Clock::time_point start = Clock::now();
  l.step(cmd, l.tick > kFramesInFlight ? l.tick - kFramesInFlight : 0, frameSlot);
  l.stats.cpuMs = static_cast<float>(since(start));
  const float seen = landSettings.stands ? standsSeen() : 1e9f; // none: none painted either
  const uint32_t whole = l.open.empty() && l.recordCount > 0 ? 1 : 0;
  if (l.seen != seen || l.sway != plantsSway() || l.whole != whole) { // the far view paints what isn't there any more
    l.whole = whole;
    l.seen = seen;
    l.sway = plantsSway();
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, seen), sizeof(float), &l.seen);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, sway), sizeof(float), &l.sway);
    vkCmdUpdateBuffer(cmd, l.look.buffer, offsetof(GpuLandLook, whole), sizeof(uint32_t), &whole);
    memoryBarrier(cmd, VK_PIPELINE_STAGE_2_CLEAR_BIT | VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, VK_ACCESS_2_MEMORY_READ_BIT);
  }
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
