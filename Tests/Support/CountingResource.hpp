#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <new>

namespace support {

/**
 * A memory resource that hands out what the C++ runtime's does, counts what passes through, and can be told to refuse: the
 * upstream a test puts under a category or an arena to see what reaches it.
 */
class CountingResource final : public std::pmr::memory_resource {
public:
  std::atomic<std::uint64_t> allocations{0};
  std::atomic<std::uint64_t> frees{0};
  std::atomic<std::uint64_t> liveBytes{0};
  std::atomic<std::size_t> lastAlignment{0};
  /** How many more allocations succeed; negative for no limit. At zero every allocation throws `std::bad_alloc`. */
  std::atomic<std::int64_t> allowed{-1};

private:
  void *do_allocate(std::size_t bytes, std::size_t alignment) override {
    std::int64_t left = allowed.load();
    do {
      if (left == 0) {
        throw std::bad_alloc();
      }
    } while (left > 0 && !allowed.compare_exchange_weak(left, left - 1));
    void *const pointer = std::pmr::new_delete_resource()->allocate(bytes, alignment);
    allocations.fetch_add(1);
    liveBytes.fetch_add(bytes);
    lastAlignment.store(alignment);
    return pointer;
  }

  void do_deallocate(void *pointer, std::size_t bytes, std::size_t alignment) override {
    std::pmr::new_delete_resource()->deallocate(pointer, bytes, alignment);
    frees.fetch_add(1);
    liveBytes.fetch_sub(bytes);
  }

  bool do_is_equal(std::pmr::memory_resource const &other) const noexcept override { return this == &other; }
};

} // namespace support
