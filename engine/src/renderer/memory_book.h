#pragma once

// Whose the GPU's memory is. Every allocation is counted for the part of the renderer that asked
// for it: `const MemoryOwner owner("clouds");` holds until the end of the scope, on this thread,
// and the innermost one counts.

#include "gpu_types.h"

#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace meridian {

struct MemoryShare;

class MemoryOwner {
public:
  explicit MemoryOwner(const char *name) : before_(current_) { current_ = name; }
  ~MemoryOwner() { current_ = before_; }
  MemoryOwner(const MemoryOwner &) = delete;
  MemoryOwner &operator=(const MemoryOwner &) = delete;
  static const char *current() { return current_; }

private:
  static thread_local const char *current_;
  const char *before_;
};

class MemoryBook {
public:
  void take(VmaAllocator allocator, VmaAllocation allocation);     // just made
  void giveBack(VmaAllocator allocator, VmaAllocation allocation); // about to go
  std::vector<MemoryShare> shares() const;                          // the largest first

private:
  mutable std::mutex lock_;
  std::map<std::string, VkDeviceSize> bytes_; // on the GPU's own heaps
};

} // namespace meridian
