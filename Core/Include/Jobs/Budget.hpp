#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

#include "Profiler/Profiler.hpp"

namespace jobs {

/**
 * @brief A time slice for work that has to be applied at one point of the frame (installing finished imports, uploading
 * meshes): a deadline on the profiler's clock, started when the budget is made.
 *
 * A function that applies queued results takes a Budget, does one item at a time and stops when the budget says so. The
 * rule that goes with it is `allowsItem`: **the first item is always allowed**, so a budget that is already spent (or zero)
 * still makes progress and a queue cannot starve behind it.
 *
 * A budget decides *when* a result is applied, never *what* it is, and it is never an input to deterministic code
 * (Docs/adr/007-task-graph-and-budgets.md, decision 4; it reads a clock, like the log does): the simulation does not read
 * one, and a result that changes the simulation is applied at a tick number, not at a time.
 *
 * It is 8 bytes and cheap to copy. `exhausted()` reads the clock (about 24 ns), so it is for work of microseconds per item
 * and up, not for a loop of nanoseconds; an unlimited budget never reads it.
 */
class Budget {
public:
  /** @brief A budget that is never spent. */
  static constexpr Budget unlimited() noexcept { return Budget(never); }

  /** @brief A budget of this many nanoseconds from now; one too large to add to the clock is unlimited. */
  static Budget nanoseconds(std::uint64_t count) noexcept {
    std::uint64_t const start = profiler::now();
    return Budget(count > never - start ? never : start + count);
  }

  /** @brief A budget of this many microseconds from now. */
  static Budget microseconds(std::uint64_t count) noexcept {
    return count > never / 1000 ? unlimited() : nanoseconds(count * 1000);
  }

  /** @brief Whether this is `unlimited()`. */
  constexpr bool isUnlimited() const noexcept { return deadline_ == never; }

  /** @brief Whether the time is up (never for an unlimited budget). Once true it stays true. */
  bool exhausted() const noexcept { return !isUnlimited() && profiler::now() >= deadline_; }

  /** @brief How many nanoseconds are left: zero when spent, the largest number when unlimited. */
  std::uint64_t remainingNanoseconds() const noexcept {
    if (isUnlimited()) {
      return never;
    }
    std::uint64_t const now = profiler::now();
    return now >= deadline_ ? 0 : deadline_ - now;
  }

  /**
   * @brief Whether the loop that applies items may take another one, having done `itemsDone` in this call: always for the
   * first, then as long as the time is not up.
   */
  bool allowsItem(std::size_t itemsDone) const noexcept { return itemsDone == 0 || !exhausted(); }

private:
  static constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();

  explicit constexpr Budget(std::uint64_t deadline) noexcept : deadline_(deadline) {}

  std::uint64_t deadline_;
};

} // namespace jobs
