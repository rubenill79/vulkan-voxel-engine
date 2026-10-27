#pragma once

#include <cstdint>
#include <mutex>
#include <optional>
#include <vector>

/**
 * @file
 * The slots of the bindless descriptor array (Docs/adr/010-drawing-a-scene.md, section A), without a GPU: which indices are in
 * use, a generation that makes an old handle to a slot recognisable, and the rule that a slot is not given out again until the
 * frames that may still read it have finished.
 */
namespace rhi {

/** @brief A place in a table of descriptors: the index a shader uses, and the generation that tells this use of it from another. */
struct Slot {
  static constexpr std::uint32_t none = ~std::uint32_t{0};

  std::uint32_t index = none;
  std::uint32_t generation = 0;

  bool valid() const noexcept { return index != none; }
  friend bool operator==(Slot const &, Slot const &) = default;
};

/**
 * @brief Hands out the indices `[0, capacity)` one at a time, each with a generation.
 *
 * A slot is **free**, **live** or **releasing**. `acquire` takes a free one and makes it live. `release` makes a live one
 * releasing and bumps its generation at once, so the handle the caller holds is stale from that moment (`isLive` and a second
 * `release` refuse it). A releasing slot is not given out again until `reclaim` says so, which the owner calls when the frame
 * that may still read the descriptor has completed (through the device's `Retirer`): that is the whole of the deferred reuse.
 *
 * The order is deterministic: a reclaimed index is reused before a never-used one, the last reclaimed first. All calls take a
 * small lock, so `reclaim` may come from whichever thread collects the retired things.
 */
class SlotTable {
public:
  struct Counts {
    std::uint32_t live = 0;
    std::uint32_t releasing = 0;
    /** Indices that `acquire` can still give out. */
    std::uint32_t available = 0;
  };

  /** @param capacity How many slots; the index `Slot::none` is never one, so the capacity is at most 2^32 - 1. */
  explicit SlotTable(std::uint32_t capacity);

  std::uint32_t capacity() const noexcept { return capacity_; }

  /** @return A live slot, or nothing when every index is live or releasing. */
  std::optional<Slot> acquire();

  /** @brief True while `slot` is the current use of its index: acquired, not released. */
  bool isLive(Slot slot) const;

  /** @brief Make a live slot releasing. @return False for a slot that is not live (stale, never given out, or `none`). */
  bool release(Slot slot);

  /** @brief Make a releasing index free again. @return False if the index is not releasing (so a double reclaim is refused). */
  bool reclaim(std::uint32_t index);

  Counts counts() const;

private:
  enum class State : std::uint8_t { Free, Live, Releasing };

  struct Entry {
    std::uint32_t generation = 0;
    State state = State::Free;
  };

  std::uint32_t const capacity_;
  mutable std::mutex mutex_;
  /** Entries for the indices handed out so far; grows as `nextFresh_` does. */
  std::vector<Entry> entries_;
  /** Reclaimed indices, the last one first out. */
  std::vector<std::uint32_t> freed_;
  std::uint32_t nextFresh_ = 0;
  std::uint32_t live_ = 0;
  std::uint32_t releasing_ = 0;
};

} // namespace rhi
