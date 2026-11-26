#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <vector>

#include "Planet/Mapping.hpp"

/**
 * @file
 * Which tiles stay (Docs/adr/015-far-terrain-on-a-sphere.md, section F): the table of the tiles that hold memory (on the GPU, in the program that uses it), each with its
 * size and the frame it was last wanted in, and the **least-recently-used eviction** that keeps their total under a budget. Pure data, no GPU and no jobs, so that the
 * rule is tested on its own: **a tile used in the current frame is never evicted** (the picture being drawn needs it), nor one the caller says to keep (the base set of the
 * first levels, which are what a hole is covered with); if those alone are over the budget, nothing else can be done and `overBudget` says so.
 */
namespace planet {

class Residency {
public:
  /** @brief Add a tile of `bytes`, used in `frame`; a tile already here has its size and its frame replaced. */
  void insert(TileKey key, std::uint64_t bytes, std::uint64_t frame);

  /** @brief Mark a tile as used in `frame`. False if it is not here. A frame never goes backwards. */
  bool touch(TileKey key, std::uint64_t frame);

  bool contains(TileKey key) const { return entries_.contains(key); }
  /** @brief Forget a tile (its memory is the caller's to free). False if it was not here. */
  bool erase(TileKey key);

  /** @brief The total of the sizes, and how many tiles. */
  std::uint64_t bytes() const noexcept { return bytes_; }
  std::size_t size() const noexcept { return entries_.size(); }

  /** @brief The frame a tile was last used in, 0 if it is not here (frames start at 1). */
  std::uint64_t lastUsed(TileKey key) const;

  /**
   * @brief Drop the least recently used tiles until the total is at most `budgetBytes`, and return the keys dropped, oldest first (equal frames by key, so the same
   * table gives the same answer). A tile last used in `currentFrame` or later, and a tile `keep` says yes to, stays whatever the budget.
   */
  std::vector<TileKey> evict(std::uint64_t budgetBytes, std::uint64_t currentFrame, std::function<bool(TileKey)> const &keep = {});

  /** @brief Whether the total is over `budgetBytes` (after an `evict` that could not get under it). */
  bool overBudget(std::uint64_t budgetBytes) const noexcept { return bytes_ > budgetBytes; }

private:
  struct Entry {
    std::uint64_t bytes = 0;
    std::uint64_t frame = 0;
  };
  std::map<TileKey, Entry> entries_;
  std::uint64_t bytes_ = 0;
};

} // namespace planet
