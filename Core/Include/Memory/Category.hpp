#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory_resource>
#include <string>

/**
 * @file
 * Tracked memory: a **category** is a name that a set of big allocations (the chunks' voxels, the meshes, the loaded
 * assets, a mod's heap) is counted under, and the `std::pmr::memory_resource` those allocations are made through.
 * `Tracker.hpp` holds the categories of one program; `Arena.hpp` is the other half of the memory layer, memory that is
 * handed out by the thousand and given back all at once.
 *
 * Nothing here replaces the global `operator new`: what is tracked is what goes through a category, so it is for big blocks
 * (a kilobyte and up), where the counting costs next to nothing. Everything else is the difference between the sum of the
 * categories and what the operating system says the process holds (`platform::processMemory`).
 */
namespace memory {

/** @brief What a category is asked to do. */
struct CategoryOptions {
  /**
   * A hard cap in bytes, 0 for none. An allocation that would take the category over it is refused (`tryAllocate`
   * returns null, `allocate` throws `std::bad_alloc`) and changes nothing. The cap is exact: the live bytes never go
   * over it, whatever the number of threads. This is what a mod's heap gets.
   */
  std::uint64_t limit = 0;
  /**
   * A soft budget in bytes, 0 for none. Going over it is not refused; `Tracker::checkBudgets` says so on the log (once for
   * each time it is crossed) and the `memory` command shows it.
   */
  std::uint64_t budget = 0;
  /** Where the memory comes from. Null: the C++ runtime's `new` and `delete`. It must outlive the category. */
  std::pmr::memory_resource *upstream = nullptr;
};

/** @brief A category's numbers at one moment. */
struct CategoryStats {
  std::string name;
  /** Bytes allocated and not yet given back. */
  std::uint64_t liveBytes = 0;
  /**
   * The most `liveBytes` has been. Exact for a category with a limit; for the others it is the highest value any call
   * to `stats()` has seen, so a rise and fall between two calls is missed (counting every allocation's effect on a sum
   * would put every thread on one cache line).
   */
  std::uint64_t peakBytes = 0;
  /** Blocks allocated and not yet given back. */
  std::uint64_t liveBlocks = 0;
  /** Allocations that succeeded, since the category was made. */
  std::uint64_t allocations = 0;
  /** Allocations that failed: over the limit, or refused by the upstream. */
  std::uint64_t refused = 0;
  std::uint64_t limit = 0;
  std::uint64_t budget = 0;

  bool overBudget() const noexcept { return budget != 0 && liveBytes > budget; }
};

/** @brief `1536` as `1.5 KiB`: bytes in the unit that reads best, for the log and the console. */
std::string formatBytes(std::uint64_t bytes);

/**
 * @brief A named count of allocations, and the memory resource they are made through.
 *
 * Any thread may allocate and free, and a block may be freed by another thread than the one that allocated it. The counts
 * are kept in one set of counters for each of 32 cache lines that threads are spread over, so a thread that allocates does
 * not wait for the others (a single shared counter was measured at 146 ns an update with 16 threads, against 22 ns for a
 * `malloc` and `free`), and are added up when somebody asks. A category with a `limit` also keeps one exact sum, which
 * every allocation reads and changes: it is for the few categories that need a cap, and its cost grows with the number of
 * threads allocating at once.
 *
 * It does not allocate by itself; ask the `Tracker` (or make one for a test).
 */
class Category final : public std::pmr::memory_resource {
public:
  /** @param name What it is called in the log and the console; the `Tracker` checks it, a category made by hand is not. */
  explicit Category(std::string name, CategoryOptions const &options = {});

  Category(Category const &) = delete;
  Category &operator=(Category const &) = delete;

  std::string const &name() const noexcept { return name_; }
  std::uint64_t limit() const noexcept { return limit_; }
  std::uint64_t budget() const noexcept { return budget_; }

  /**
   * @brief `allocate` that says no with a null pointer, for code that cannot throw (a script runtime's allocation hook).
   * Free what it returns with `deallocate(pointer, bytes, alignment)`.
   * @param alignment A power of two.
   */
  void *tryAllocate(std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept;

  /**
   * @brief Count a block that something else allocated and owns: a GPU memory heap, where the driver is the allocator. It is
   * the same count as an allocation (live bytes and blocks, the peak, the budget), without an upstream or a pointer. Only for a
   * category with no `limit`: a limit has to refuse an allocation before it is made, and this one has been made already (a
   * GPU heap is capped where it is allocated, in the allocator's own options).
   * @param bytes The size of the block; give the same size to `unnote` when it goes.
   */
  void note(std::uint64_t bytes) noexcept;

  /** @brief The block counted by `note` is gone. */
  void unnote(std::uint64_t bytes) noexcept;

  /** @brief Bytes allocated and not yet given back (a sum over the threads' counters: a moment's view while others run). */
  std::uint64_t liveBytes() const noexcept;

  /** @brief All the numbers. Updates the peak of a category without a limit (see `CategoryStats::peakBytes`). */
  CategoryStats stats() const;

private:
  void *do_allocate(std::size_t bytes, std::size_t alignment) override;
  void do_deallocate(void *pointer, std::size_t bytes, std::size_t alignment) override;
  bool do_is_equal(std::pmr::memory_resource const &other) const noexcept override;

  /** What a thread that lands on this shard changes: its own cache line. */
  struct alignas(64) Shard {
    std::atomic<std::uint64_t> allocatedBytes{0};
    std::atomic<std::uint64_t> freedBytes{0};
    std::atomic<std::uint64_t> allocations{0};
    std::atomic<std::uint64_t> frees{0};
  };
  static constexpr std::size_t shardCount = 32;

  struct Totals {
    std::uint64_t allocatedBytes = 0;
    std::uint64_t freedBytes = 0;
    std::uint64_t allocations = 0;
    std::uint64_t frees = 0;
  };
  Totals totals() const noexcept;
  bool reserve(std::uint64_t bytes) noexcept;

  std::string const name_;
  std::uint64_t const limit_;
  std::uint64_t const budget_;
  std::pmr::memory_resource *const upstream_;

  std::array<Shard, shardCount> shards_;
  std::atomic<std::uint64_t> refused_{0};
  // Only used when there is a limit: the live bytes as one number, so that the limit can be kept exactly.
  std::atomic<std::uint64_t> exactLive_{0};
  std::atomic<std::uint64_t> exactPeak_{0};
  // Only used when there is none: the highest live value `stats()` has seen.
  mutable std::atomic<std::uint64_t> sampledPeak_{0};
};

} // namespace memory
