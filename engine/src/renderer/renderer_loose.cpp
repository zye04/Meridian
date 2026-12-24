// What has left the land's rule and moves by itself: stones that were pushed. Each has a place of
// its own in the traced scene's list, so that a ray that meets it finds where it was a frame ago:
// without that the denoiser would smear it. It is made of the same mesh, with the same number of
// its own, as what stood there: the moment it comes loose can't be seen.
#include "land_stands.h"
#include "pipeline_registry.h"
#include "vulkan_util.h"

#include "../terrain/placed_noise.h"

#include <meridian/core/log.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace meridian {

namespace {

constexpr uint32_t kLeftSlots = 4 * Renderer::kMostLoose; // a power of two, and never more than a fourth of it full
static_assert((kLeftSlots & (kLeftSlots - 1)) == 0);

using Rows = std::array<std::array<float, 4>, 3>;

// A thing's own space into the world.
Rows rowsOf(const Renderer::LooseThing &thing) {
  const Vec3 x = rotate(thing.turn, {thing.scale, 0, 0}), y = rotate(thing.turn, {0, thing.scale, 0}), z = rotate(thing.turn, {0, 0, thing.scale});
  return {{{x.x, y.x, z.x, thing.at.x}, {x.y, y.y, z.y, thing.at.y}, {x.z, y.z, z.z, thing.at.z}}};
}

// Which rays see a thing so far into its range: seenBy() in stand_place.glsl.
uint32_t seenBy(uint32_t key, float part) {
  if (part >= 1.0f) {
    return 0;
  }
  const uint32_t n = std::min(static_cast<uint32_t>((1.0f - placed::smooth(0.78f, 1.0f, part)) * 4.0f + placed::chance(key, 11)), 4u);
  const uint32_t bits = (1u << n) - 1, by = key & 3u;
  return ((bits << by | bits >> (4u - by)) & 15u) << 4;
}

} // namespace

void LandStands::makeLooseFrames() {
  constexpr VkBufferUsageFlags kStorage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
  constexpr VmaAllocationCreateFlags kWrite = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
  for (LooseFrame &frame : looseFrames) {
    frame.things = r.createBuffer(sizeof(GpuLooseHead) + VkDeviceSize{Renderer::kMostLoose} * sizeof(GpuLooseThing), kStorage, kWrite, 16);
    frame.records = r.createBuffer(VkDeviceSize{Renderer::kMostLoose} * sizeof(VkAccelerationStructureInstanceKHR), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, kWrite);
    frame.left = r.createBuffer(sizeof(GpuLeftSquare) * (VkDeviceSize{kLeftSlots} + 1), kStorage, kWrite, 16);
    frame.pressers = r.createBuffer(VkDeviceSize{Renderer::kMostPressers} * sizeof(GpuPresser), kStorage, kWrite, 16);
    std::memset(frame.left.mapped, 0, sizeof(GpuLeftSquare));
    check(vmaFlushAllocation(r.allocator, frame.left.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  }
}

void LandStands::setLoose(std::span<const Renderer::LooseThing> things, std::span<const Renderer::StandSquare> squares) {
  for (const Renderer::LooseThing &thing : things) {
    const auto kind = std::ranges::find(kinds, thing.layer, &GroundStand::layer);
    MERIDIAN_ASSERT(thing.slot < Renderer::kMostLoose, "loose thing %u: there is room for %u", thing.slot, Renderer::kMostLoose);
    if (kind == kinds.end()) { // its model is missing: it was never drawn
      continue;
    }
    if (thing.slot >= loose.size()) {
      loose.resize(thing.slot + 1);
    }
    Loose &its = loose[thing.slot];
    if (!std::exchange(its.there, true)) {
      its.began = thing.at;
      its.beganTurn = thing.turn;
    }
    its.thing = thing;
    its.kind = static_cast<uint32_t>(kind - kinds.begin());
  }
  if (!squares.empty()) {
    left.insert(left.end(), squares.begin(), squares.end());
    ++leftVersion;
  }
}

VkDeviceAddress LandStands::leftSquares(uint32_t frameSlot) {
  if (left.empty()) {
    return 0;
  }
  LooseFrame &frame = looseFrames[frameSlot];
  if (std::exchange(frame.leftVersion, leftVersion) != leftVersion) {
    std::vector<GpuLeftSquare> list(size_t{kLeftSlots} + 1);
    list[0].layer = kLeftSlots - 1; // the head: what to mask a hash with
    for (const Renderer::StandSquare &square : left) {
      const auto layer = static_cast<uint32_t>(square.layer);
      uint32_t at = placed::mixKeys(static_cast<uint32_t>(square.i), static_cast<uint32_t>(square.j), layer) & (kLeftSlots - 1);
      while (list[at + 1].there != 0) {
        at = (at + 1) & (kLeftSlots - 1);
      }
      list[at + 1] = {square.i, square.j, layer, 1};
    }
    std::memcpy(frame.left.mapped, list.data(), list.size() * sizeof(GpuLeftSquare));
    check(vmaFlushAllocation(r.allocator, frame.left.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  }
  return frame.left.address;
}

uint32_t LandStands::recordLoose(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t behind, Vec3 eye) {
  if (loose.empty()) {
    return 0;
  }
  LooseFrame &frame = looseFrames[frameSlot];
  auto *head = static_cast<GpuLooseHead *>(frame.things.mapped);
  auto *things = reinterpret_cast<GpuLooseThing *>(head + 1);
  auto *records = static_cast<VkAccelerationStructureInstanceKHR *>(frame.records.mapped);
  const auto slots = static_cast<uint32_t>(loose.size());
  *head = {behind, slots, {}};
  for (uint32_t slot = 0; slot < slots; ++slot) {
    Loose &its = loose[slot];
    VkAccelerationStructureInstanceKHR record{}; // with no structure: nothing
    if (!its.there) {
      records[slot] = record;
      continue;
    }
    const Renderer::LooseThing &thing = its.thing;
    const GpuStand &kind = table[its.kind];
    const Rows now = rowsOf(thing), before = std::exchange(its.drawn, true) ? its.now : now;
    its.now = now;
    // What is on it from where it lay wears off over a hand's width or two, rolled or slid.
    const float turned = 2.0f * std::acos(std::clamp(std::abs(thing.turn.x * its.beganTurn.x + thing.turn.y * its.beganTurn.y + thing.turn.z * its.beganTurn.z + thing.turn.w * its.beganTurn.w), 0.0f, 1.0f));
    GpuLooseThing to;
    to.soil = 1.0f - placed::smooth(0.02f, 0.35f, length(thing.at - its.began) + 0.5f * thing.scale * kind.extent * turned);
    for (size_t row = 0; row < 3; ++row) {
      const float from = row == 0 ? eye.x : row == 1 ? eye.y : eye.z; // from the eye: it doesn't tremble far from the map's middle
      for (size_t column = 0; column < 4; ++column) {
        to.now[row][column] = now[row][column] - (column == 3 ? from : 0.0f);
        to.before[row][column] = before[row][column] - (column == 3 ? from : 0.0f);
      }
    }
    things[slot] = to;
    const float range = kind.extent * seen() * thing.scale, far = length(thing.at - eye);
    const uint32_t sees = seenBy(thing.key, far / range);
    if (sees != 0) {
      // The simplest level that can't be told from the finest there, as land_stands.comp has it; one
      // for all rays.
      const uint32_t first = kind.firstMesh + thing.shape * kind.levels;
      uint32_t level = 0;
      const float may = 0.25f * r.landView.sidePixel * far / thing.scale * std::exp2(0.4f * (placed::chance(thing.key, 10) - 0.5f) - 0.375f);
      while (level + 1 < kind.levels && shapes[first + level + 1].stray < may) {
        ++level;
      }
      const GpuStandMesh &mesh = shapes[first + level];
      for (size_t row = 0; row < 3; ++row) {
        for (size_t column = 0; column < 4; ++column) {
          record.transform.matrix[row][column] =
              now[row][0] * mesh.rows[0][column] + now[row][1] * mesh.rows[1][column] + now[row][2] * mesh.rows[2][column] + (column == 3 ? now[row][3] : 0.0f);
        }
      }
      constexpr uint32_t kAllSee = 0xF0, kStandMask = 0x02; // stand_place.glsl
      record.instanceCustomIndex = mesh.customIndex & 0xFFFFFF;
      record.mask = sees == kAllSee ? mesh.customIndex >> 24 | kStandMask : sees;
      record.instanceShaderBindingTableRecordOffset = static_cast<uint32_t>(placed::chance(thing.key, 12) * 16777215.0f) & 0xFFFFFF;
      record.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
      record.accelerationStructureReference = mesh.structure;
    }
    records[slot] = record;
  }
  check(vmaFlushAllocation(r.allocator, frame.things.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  check(vmaFlushAllocation(r.allocator, frame.records.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  constexpr VkDeviceSize kRecord = sizeof(VkAccelerationStructureInstanceKHR);
  const VkBufferCopy copy{0, behind * kRecord, slots * kRecord};
  vkCmdCopyBuffer(cmd, frame.records.buffer, r.tlasRecords.buffer, 1, &copy);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, VK_ACCESS_2_SHADER_READ_BIT);
  return slots;
}

void LandStands::beginPress(VkCommandBuffer cmd, Vec3 eye) {
  constexpr float kSeen = 90.0f; // s after which nothing is left to see: land_press.comp
  pressFor = pressers.empty() ? std::max(pressFor - pressSeconds, 0.0f) : kSeen;
  const bool on = pressFor > 0.0f;
  if (!on && !pressing) {
    return;
  }
  const std::array<int32_t, 2> centre{static_cast<int32_t>(std::floor(eye.x / kPressCell)), static_cast<int32_t>(std::floor(eye.z / kPressCell))};
  const std::array<int32_t, 4> head{on ? 1 : 0, 0, centre[0], centre[1]};
  vkCmdUpdateBuffer(cmd, gusts.buffer, kPressHead, sizeof(head), head.data());
}

void LandStands::recordPress(VkCommandBuffer cmd, uint32_t frameSlot, uint32_t turn, Vec3 eye) {
  if (pressFor <= 0.0f) {
    pressing = false;
    return;
  }
  std::ranges::sort(pressers, {}, [&](const Renderer::Presser &p) { return length(p.at - eye); });
  const uint32_t many = std::min(static_cast<uint32_t>(pressers.size()), Renderer::kMostPressers);
  LooseFrame &frame = looseFrames[frameSlot];
  auto *list = static_cast<GpuPresser *>(frame.pressers.mapped);
  for (uint32_t i = 0; i < many; ++i) {
    const Renderer::Presser &p = pressers[i];
    list[i] = {{p.at.x, p.at.y, p.at.z, p.radius}, {p.velocity.x, p.velocity.y, p.velocity.z, 0.0f}};
  }
  check(vmaFlushAllocation(r.allocator, frame.pressers.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  const std::array<int32_t, 2> centre{static_cast<int32_t>(std::floor(eye.x / kPressCell)), static_cast<int32_t>(std::floor(eye.z / kPressCell))};
  // After a pause nothing of before counts.
  const std::array<int32_t, 2> before = std::exchange(pressing, true) ? pressCentre : std::array<int32_t, 2>{centre[0] + 4 * kPressCells, centre[1]};
  pressCentre = centre;
  const GpuPressPush push{gusts.address, frame.pressers.address, {centre[0], centre[1]}, {before[0], before[1]}, many, turn, pressSeconds, 0};
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, press);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, kPressCells / 8, kPressCells / 8, 1);
}

void Renderer::setPressers(std::span<const Presser> pressers, float seconds) {
  if (impl_->stands) {
    impl_->stands->pressers.assign(pressers.begin(), pressers.end());
    impl_->stands->pressSeconds = seconds;
  }
}

void Renderer::setLoose(std::span<const LooseThing> things, std::span<const StandSquare> left) {
  if (impl_->stands) {
    impl_->stands->setLoose(things, left);
  }
}

} // namespace meridian
