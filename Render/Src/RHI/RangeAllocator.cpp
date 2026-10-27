#include "RHI/RangeAllocator.hpp"

#include <bit>

#include <vk_mem_alloc.h>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace rhi {

namespace {

logging::Channel const rangeChannel{"render.ranges"};

} // namespace

RangeAllocator::RangeAllocator(std::uint64_t capacity) : capacity_(capacity) {
  ENGINE_CHECK(capacity > 0, "a range allocator of no units");
  if (capacity == 0) {
    return;
  }
  VmaVirtualBlockCreateInfo info{};
  info.size = capacity;
  VmaVirtualBlock block = nullptr;
  VkResult const result = vmaCreateVirtualBlock(&info, &block);
  ENGINE_CHECK(result == VK_SUCCESS, "the virtual block could not be made");
  block_ = block;
}

RangeAllocator::~RangeAllocator() {
  if (block_ == nullptr) {
    return;
  }
  // A range still out is a mistake of the owner, said once; the block is cleared first because VMA refuses to be destroyed with any.
  VmaStatistics statistics{};
  vmaGetVirtualBlockStatistics(block_, &statistics);
  if (statistics.allocationCount > 0) {
    logging::warning(rangeChannel, "a range allocator of {} units was destroyed with {} ranges ({} units) not given back", capacity_,
                     statistics.allocationCount, statistics.allocationBytes);
    vmaClearVirtualBlock(block_);
  }
  vmaDestroyVirtualBlock(block_);
}

std::optional<Range> RangeAllocator::allocate(std::uint64_t size, std::uint64_t alignment) {
  bool const valid = block_ != nullptr && size > 0 && size <= capacity_ && std::has_single_bit(alignment);
  ENGINE_CHECK(size > 0, "a range of no units");
  ENGINE_CHECK(std::has_single_bit(alignment), "an alignment that is not a power of two");
  if (!valid) {
    return std::nullopt;
  }
  VmaVirtualAllocationCreateInfo info{};
  info.size = size;
  info.alignment = alignment;
  VmaVirtualAllocation allocation = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
  std::lock_guard lock(mutex_);
  if (vmaVirtualAllocate(block_, &info, &allocation, &offset) != VK_SUCCESS) {
    return std::nullopt;
  }
  return Range{offset, size, reinterpret_cast<std::uint64_t>(allocation)};
}

void RangeAllocator::release(Range const &range) {
  ENGINE_CHECK(range.handle != 0, "a range that was never handed out");
  if (block_ == nullptr || range.handle == 0) {
    return;
  }
  std::lock_guard lock(mutex_);
  vmaVirtualFree(block_, reinterpret_cast<VmaVirtualAllocation>(range.handle));
}

RangeStats RangeAllocator::stats() const {
  RangeStats result;
  result.capacity = capacity_;
  if (block_ == nullptr) {
    return result;
  }
  VmaStatistics statistics{};
  VmaDetailedStatistics detailed{};
  std::lock_guard lock(mutex_);
  vmaGetVirtualBlockStatistics(block_, &statistics);
  vmaCalculateVirtualBlockStatistics(block_, &detailed);
  result.usedBytes = statistics.allocationBytes;
  result.allocations = statistics.allocationCount;
  result.freeRanges = detailed.unusedRangeCount;
  result.largestFree = detailed.unusedRangeCount == 0 ? 0 : detailed.unusedRangeSizeMax;
  return result;
}

} // namespace rhi
