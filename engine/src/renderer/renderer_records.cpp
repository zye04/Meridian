// What the traced scene holds, written out as text: every record the rays can meet, in an order
// that hangs on neither memory nor timing, with one fingerprint for each kind of thing. Path
// traced pictures don't repeat exactly and this does, so it says whether a change that should
// only have moved code moved anything else (tools/scene-check.sh).
#include "renderer_impl.h"
#include "vulkan_util.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace meridian {
namespace {

constexpr std::array<const char *, 5> kKinds{"hand", "placed", "part", "tile", "stand"};

size_t kindOf(uint32_t index) {
  return index >= kStandBase ? 4 : index >= kLandBase ? 3 : index >= kMovingBase ? 2 : index >= kPlacedBase ? 1 : 0;
}

uint64_t mixed(uint64_t hash, std::string_view text) {
  for (const char byte : text) {
    hash = (hash ^ static_cast<uint8_t>(byte)) * 1099511628211ull;
  }
  return hash;
}

} // namespace

void Renderer::requestRecords(const std::filesystem::path &path) { impl_->recordsPath = path; }

// Right after the scene is built, before another frame writes over the records.
void Renderer::Impl::copyRecords(VkCommandBuffer cmd) {
  if (!recordsPath || tracedRecords == 0) {
    return;
  }
  const VkDeviceSize bytes = VkDeviceSize{tracedRecords} * sizeof(VkAccelerationStructureInstanceKHR);
  recordsReadback = createBuffer(bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT,
                VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
  const VkBufferCopy copy{0, 0, bytes};
  vkCmdCopyBuffer(cmd, tlasRecords.buffer, recordsReadback.buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_HOST_BIT, VK_ACCESS_2_HOST_READ_BIT);
}

// Once the GPU has finished that frame.
void Renderer::Impl::writeRecords() {
  if (!recordsPath) {
    return;
  }
  if (recordsReadback.buffer == VK_NULL_HANDLE) {
    std::fprintf(stderr, "Capture failed: %s: no traced scene was built in this frame\n", recordsPath->c_str());
    recordsPath.reset();
    return;
  }
  check(vmaInvalidateAllocation(allocator, recordsReadback.allocation, 0, VK_WHOLE_SIZE), "vmaInvalidateAllocation");
  const auto *records = static_cast<const VkAccelerationStructureInstanceKHR *>(recordsReadback.mapped);
  // A tile's number is whichever was free, so its size and its triangles stand for it.
  const std::map<uint32_t, LandTileName> tiles = landTileNames();
  std::array<std::vector<std::string>, kKinds.size()> lines;
  for (uint32_t i = 0; i < tracedRecords; ++i) {
    const VkAccelerationStructureInstanceKHR &record = records[i];
    if (record.accelerationStructureReference == 0) {
      continue; // room that wasn't needed
    }
    const uint32_t index = record.instanceCustomIndex;
    const size_t kind = kindOf(index);
    char text[384];
    int at = 0;
    if (kind == 3) {
      const auto tile = tiles.find(index - kLandBase);
      const LandTileName name = tile != tiles.end() ? tile->second : LandTileName{};
      at = std::snprintf(text, sizeof(text), "tile cell %.9g net %016llx", static_cast<double>(name.cell), static_cast<unsigned long long>(name.net));
    } else {
      at = std::snprintf(text, sizeof(text), "%s %u", kKinds[kind], index);
    }
    at += std::snprintf(text + at, sizeof(text) - static_cast<size_t>(at), " mask %02x own %06x flags %02x at", static_cast<unsigned>(record.mask),
                        static_cast<unsigned>(record.instanceShaderBindingTableRecordOffset), static_cast<unsigned>(record.flags));
    for (const auto &row : record.transform.matrix) {
      for (const float value : row) {
        at += std::snprintf(text + at, sizeof(text) - static_cast<size_t>(at), " %.9g", static_cast<double>(value));
      }
    }
    lines[kind].emplace_back(text, static_cast<size_t>(at));
  }
  std::ofstream file(*recordsPath);
  std::string summary;
  for (size_t kind = 0; kind < kKinds.size(); ++kind) {
    std::ranges::sort(lines[kind]);
    uint64_t hash = 14695981039346656037ull;
    for (const std::string &line : lines[kind]) {
      hash = mixed(mixed(hash, line), "\n");
    }
    char text[96];
    std::snprintf(text, sizeof(text), "%-6s %7zu %016llx\n", kKinds[kind], lines[kind].size(), static_cast<unsigned long long>(hash));
    summary += text;
  }
  file << summary;
  for (const std::vector<std::string> &kind : lines) {
    for (const std::string &line : kind) {
      file << line << '\n';
    }
  }
  file.close();
  if (!file) {
    std::fprintf(stderr, "Capture failed: %s\n", recordsPath->c_str());
  }
  destroyBuffer(recordsReadback);
  recordsReadback = {};
  recordsPath.reset();
}

} // namespace meridian
