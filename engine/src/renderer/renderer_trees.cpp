// The forest's records in the traced scene. Threads work out the cells once, the nearest first; what
// is done goes to the GPU and stays there. Every frame land_trees.comp goes through the cells that the
// eye, a shadow in its view or the light around it can meet.
#include "land_trees.h"
#include "land_stands.h"
#include "pipeline_registry.h"
#include "vulkan_util.h"

#include <meridian/core/log.h>
#include <meridian/math/half.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <span>

namespace meridian {

namespace {

constexpr uint32_t kInPatch = 64; // trees, as many as a group of land_trees.comp has invocations

uint32_t mostPatches(uint32_t trees) { return 2 * (trees / kInPatch) + 1; }

// Halves trees by the way they are spread most, at a whole number of patches, until each half is one patch.
template <typename Done> void intoPatches(std::span<const TreeRecord *> trees, Done &&done) {
  if (trees.size() <= kInPatch) {
    if (!trees.empty()) {
      done(trees);
    }
    return;
  }
  const auto [west, east] = std::ranges::minmax(trees, {}, &TreeRecord::x);
  const auto [north, south] = std::ranges::minmax(trees, {}, &TreeRecord::z);
  const float TreeRecord::*const along = east->x - west->x > south->z - north->z ? &TreeRecord::x : &TreeRecord::z;
  const size_t half = (trees.size() / kInPatch + 1) / 2 * kInPatch;
  std::ranges::nth_element(trees, trees.begin() + static_cast<std::ptrdiff_t>(half), {}, along);
  intoPatches(trees.first(half), done);
  intoPatches(trees.subspan(half), done);
}

} // namespace

LandTrees::LandTrees(Renderer::Impl &renderer, std::shared_ptr<const Forest> forest_, std::vector<std::vector<Look>> looks_) : r(renderer), forest(std::move(forest_)), looks(std::move(looks_)) {
  uint32_t all = 0;
  for (const Forest::Cell cell : forest->cells()) {
    Cell &one = cells.emplace_back();
    one.cell = cell;
    one.first = all;
    one.firstPatch = patchCount;
    one.count = forest->count(cell);
    all += one.count;
    patchCount += mostPatches(one.count);
  }
  missing = static_cast<uint32_t>(cells.size());
  trees = r.createBuffer(std::max<VkDeviceSize>(all, 1) * sizeof(GpuTree), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                         VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, 16);
  patches = r.createBuffer(std::max<VkDeviceSize>(patchCount, 1) * sizeof(GpuTreePatch), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                           VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT, 16);
  std::memset(patches.mapped, 0, std::max<size_t>(patchCount, 1) * sizeof(GpuTreePatch)); // all empty
  check(vmaFlushAllocation(r.allocator, patches.allocation, 0, VK_WHOLE_SIZE), "vmaFlushAllocation");
  found = r.createBuffer(16 + VkDeviceSize{patchCount} * sizeof(uint32_t),
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, 0);
  const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(GpuTreePush)};
  VkPipelineLayoutCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  info.setLayoutCount = 1;
  info.pSetLayouts = &r.materialSetLayout;
  info.pushConstantRangeCount = 1;
  info.pPushConstantRanges = &push;
  check(vkCreatePipelineLayout(r.device.device, &info, nullptr, &layout), "vkCreatePipelineLayout");
  find = createComputePipeline(r.device.device, "land_tree_patches.comp", layout);
  place = createComputePipeline(r.device.device, "land_trees.comp", layout);
  placeParts = createComputePipeline(r.device.device, "land_tree_parts.comp", layout);
  known.resize(all);
}

LandTrees::~LandTrees() {
  for (std::jthread &thread : threads) {
    thread.request_stop();
  }
  threads.clear();
  r.destroyBuffer(trees);
  r.destroyBuffer(patches);
  r.destroyBuffer(found);
  destroyPipeline(r.device.device, find);
  destroyPipeline(r.device.device, place);
  destroyPipeline(r.device.device, placeParts);
  vkDestroyPipelineLayout(r.device.device, layout, nullptr);
}

void LandTrees::startLoading(Vec3 eye) {
  const auto far = [&](uint32_t k) {
    const Forest::Cell cell = cells[k].cell;
    return std::hypot((static_cast<float>(cell.i) + 0.5f) * Forest::kCell - eye.x, (static_cast<float>(cell.j) + 0.5f) * Forest::kCell - eye.z);
  };
  order.resize(cells.size());
  for (uint32_t k = 0; k < order.size(); ++k) {
    order[k] = k;
  }
  std::ranges::sort(order, {}, far);
  for (unsigned t = 0; t < std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u); ++t) {
    threads.emplace_back([this](const std::stop_token &stop) {
      for (uint32_t k = next++; k < order.size() && !stop.stop_requested(); k = next++) {
        try {
          std::vector<TreeRecord> here = forest->cell(cells[order[k]].cell);
          const std::lock_guard lock(mutex);
          loaded.emplace_back(order[k], std::move(here));
        } catch (...) {
          const std::lock_guard lock(mutex);
          failure = std::current_exception();
          return;
        }
      }
    });
  }
}

// Sideways and up, times its model's own.
std::pair<float, float> LandTrees::sizeOf(const TreeRecord &tree) const {
  const TreeSpecies &species = forest->species()[tree.species];
  const Look &look = looks[tree.species][tree.shape];
  const float up = 0.01f * static_cast<float>(tree.height) / look.tall;
  return {up * std::clamp(0.01f * static_cast<float>(tree.width) / (look.wide * up), species.stretch[0], species.stretch[1]), up};
}

GpuTree LandTrees::packed(const TreeRecord &tree) const {
  const TreeSpecies &species = forest->species()[tree.species];
  const Look &look = looks[tree.species][tree.shape];
  const auto [aside, up] = sizeOf(tree);
  GpuTree to;
  to.at[0] = tree.x;
  to.at[1] = tree.y - look.low * up - species.sunk;
  to.at[2] = tree.z;
  to.scale = uint32_t{floatToHalf(aside)} | uint32_t{floatToHalf(up)} << 16;
  to.kindTurn = static_cast<uint32_t>(look.kind) | uint32_t{tree.turn} << 16;
  to.key = static_cast<uint32_t>(tree.key * 0x9E3779B97F4A7C15u >> 32); // chance() hashes it again
  return to;
}

// Takes over what the threads have done. `all`: waits for the rest.
void LandTrees::takeLoaded(bool all) {
  if (missing == 0) {
    return;
  }
  if (all) {
    for (std::jthread &thread : threads) {
      thread.join(); // not clear(): that would tell them to stop before they are done
    }
    threads.clear();
  }
  std::vector<std::pair<uint32_t, std::vector<TreeRecord>>> done;
  {
    const std::lock_guard lock(mutex);
    if (failure) {
      std::rethrow_exception(failure);
    }
    done.swap(loaded);
  }
  for (const auto &[k, records] : done) {
    Cell &cell = cells[k];
    auto *const to = static_cast<GpuTree *>(trees.mapped) + cell.first;
    std::vector<const TreeRecord *> drawn;
    for (const TreeRecord &tree : records) {
      const std::vector<Look> &its = looks[tree.species];
      if (tree.shape < its.size() && its[tree.shape].kind >= 0) { // else it has no model yet, or none was found
        drawn.push_back(&tree);
      }
    }
    uint32_t count = 0, patch = 0;
    Vec3 low{INFINITY, INFINITY, INFINITY}, high{-INFINITY, -INFINITY, -INFINITY};
    float reach = 0.0f;
    intoPatches(std::span(drawn), [&](std::span<const TreeRecord *> some) {
      GpuTreePatch of;
      of.first = cell.first + count;
      of.count = static_cast<uint32_t>(some.size());
      Vec3 least{INFINITY, INFINITY, INFINITY}, most{-INFINITY, -INFINITY, -INFINITY};
      for (const TreeRecord *tree : some) {
        // The larger of the two, as land_trees.comp has it: where the two differ on what is near, a tree is a ghost.
        const auto [aside, up] = sizeOf(*tree);
        const Look &look = looks[tree->species][tree->shape];
        known[cell.first + count] = {tree->x, tree->z, std::max(aside, up), look.parts};
        to[count++] = packed(*tree);
        least = {std::min(least.x, tree->x), std::min(least.y, tree->y), std::min(least.z, tree->z)};
        most = {std::max(most.x, tree->x), std::max(most.y, tree->y), std::max(most.z, tree->z)};
        of.tall = std::max(of.tall, std::max(aside, up) * std::max(look.tall, look.wide));
      }
      const Vec3 middle = (least + most) * 0.5f;
      of.x = middle.x;
      of.z = middle.z;
      of.top = most.y;
      of.bottom = least.y - 1.0f; // their models begin a little under their feet
      of.radius = 0.5f * std::hypot(most.x - least.x, most.z - least.z);
      static_cast<GpuTreePatch *>(patches.mapped)[cell.firstPatch + patch++] = of;
      low = {std::min(low.x, least.x), std::min(low.y, least.y), std::min(low.z, least.z)};
      high = {std::max(high.x, most.x), std::max(high.y, most.y), std::max(high.z, most.z)};
      reach = std::max(reach, of.tall);
    });
    MERIDIAN_ASSERT(patch <= mostPatches(cell.count), "more patches of trees than there is room for");
    check(vmaFlushAllocation(r.allocator, patches.allocation, cell.firstPatch * sizeof(GpuTreePatch), patch * sizeof(GpuTreePatch)), "vmaFlushAllocation");
    cell.count = count;
    cell.middle = (low + high) * 0.5f;
    cell.radius = count > 0 ? 0.5f * length(high - low) + reach : 0.0f;
    cell.there = true;
    // No frame has read this part yet: it wasn't there.
    check(vmaFlushAllocation(r.allocator, trees.allocation, cell.first * sizeof(GpuTree), count * sizeof(GpuTree)), "vmaFlushAllocation");
    --missing;
  }
}

void LandTrees::begin(VkCommandBuffer cmd, Vec3 eye) {
  if (order.empty() && !cells.empty()) {
    startLoading(eye);
  }
  takeLoaded(r.landSettings.wait);
  constexpr std::array<uint32_t, 4> kNone{0, 1, 1, 0};
  vkCmdUpdateBuffer(cmd, found.buffer, 0, sizeof(kNone), kNone.data());
}

void LandTrees::record(VkCommandBuffer cmd, VkDeviceAddress records, uint32_t most, Vec3 eye, VkDeviceAddress horizon) {
  GpuTreePush push;
  push.stands = r.stands->stands.address;
  push.meshes = r.stands->meshes.address;
  push.records = records;
  push.counter = r.stands->counter.address;
  push.pixel = r.landView.sidePixel;
  push.most = most;
  push.eye[0] = eye.x;
  push.eye[1] = eye.y;
  push.eye[2] = eye.z;
  push.pixels = r.landSettings.treesPixels;
  push.near = r.landSettings.treesNear;
  push.horizon = horizon;
  push.bounces = static_cast<uint32_t>(std::max(r.landSettings.treesBounce, 0));
  // Those right before the eye, with all their needles: each a dispatch of its own, some thousand records.
  // Which rays see one that way the shader says (partsSeen()), here only whether any might.
  struct Near {
    float away; // over its size
    uint32_t tree, parts;
  };
  std::vector<Near> near;
  constexpr float kLast = 1.5f; // times `push.near`: over what partsSeen() may add
  constexpr size_t kMostNear = 24;
  for (const Cell &cell : cells) {
    const Vec3 off = cell.middle - eye;
    if (push.near <= 0.0f || !cell.there || cell.count == 0 || std::hypot(off.x, off.z) > cell.radius + push.near * 5.0f) {
      continue;
    }
    for (uint32_t k = cell.first; k < cell.first + cell.count; ++k) {
      const Known &tree = known[k];
      if (const float beside = std::hypot(tree.x - eye.x, tree.z - eye.z); tree.parts > 0 && beside < push.near * tree.larger * kLast) {
        near.push_back({beside / tree.larger, k, tree.parts});
      }
    }
  }
  if (near.size() > kMostNear) {
    // Too many: only so far as there is room for all, for whole trees and parts alike. One that the shader
    // took for near and that isn't drawn here would be missing for some of the rays, like a ghost.
    std::ranges::nth_element(near, near.begin() + kMostNear, {}, &Near::away);
    push.near = std::min(push.near, near[kMostNear].away / kLast);
    near.resize(kMostNear);
  }
  push.trees = trees.address;
  push.patches = patches.address;
  push.found = found.address;
  push.count = patchCount;
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &r.materialSet, 0, nullptr);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, find);
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
  vkCmdDispatch(cmd, (patchCount + 63) / 64, 1, 1);
  memoryBarrier(cmd, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT);
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, place);
  vkCmdDispatchIndirect(cmd, found.buffer, 0);
  if (near.empty()) {
    return;
  }
  bindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, placeParts);
  for (const Near &one : near) {
    push.trees = trees.address + one.tree * sizeof(GpuTree);
    push.count = one.parts;
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
    vkCmdDispatch(cmd, (one.parts + 63) / 64, 1, 1);
  }
}

} // namespace meridian
