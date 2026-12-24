#include "memory_book.h"

#include <meridian/renderer/renderer.h>

#include <algorithm>

namespace meridian {

thread_local const char *MemoryOwner::current_ = "other";

void MemoryBook::take(VmaAllocator allocator, VmaAllocation allocation) {
  VmaAllocationInfo info{};
  vmaGetAllocationInfo(allocator, allocation, &info);
  VkMemoryPropertyFlags properties = 0;
  vmaGetMemoryTypeProperties(allocator, info.memoryType, &properties);
  if ((properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0) {
    vmaSetAllocationName(allocator, allocation, MemoryOwner::current());
    const std::scoped_lock lock(lock_);
    bytes_[MemoryOwner::current()] += info.size;
  }
}

void MemoryBook::giveBack(VmaAllocator allocator, VmaAllocation allocation) {
  if (allocation == VK_NULL_HANDLE) {
    return;
  }
  VmaAllocationInfo info{};
  vmaGetAllocationInfo(allocator, allocation, &info);
  if (info.pName != nullptr) {
    const std::scoped_lock lock(lock_);
    bytes_[info.pName] -= info.size;
  }
}

std::vector<MemoryShare> MemoryBook::shares() const {
  std::vector<MemoryShare> shares;
  {
    const std::scoped_lock lock(lock_);
    for (const auto &[owner, bytes] : bytes_) {
      if (bytes > 0) {
        shares.push_back({owner, static_cast<double>(bytes) / (1 << 20)});
      }
    }
  }
  std::ranges::sort(shares, std::ranges::greater{}, &MemoryShare::mib);
  return shares;
}

} // namespace meridian
