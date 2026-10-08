#pragma once

#include <cstdint>
#include <map>

#include "Engine/BinaryIO.hpp"
#include "Props.hpp"

/**
 * @brief What the player carries: how many of each item (the item kinds are models of Props with role = item).
 *
 * It is saved by the item models' ids, like the factory, so that a world still loads when the models folder has changed (the items whose model is gone are left out).
 */
class Inventory {
public:
  /** @brief The most of one item that can be held (here, and in a chest): far more than anyone gathers, so that no count can overflow. */
  static constexpr uint32_t MAX_COUNT = 1'000'000'000;
  /** @brief The version of the format write() makes (the save section's version). */
  static constexpr uint32_t SAVE_VERSION = 1;

  /**
   * @brief Put some of an item in.
   * @return How many went in (less than `count` only when the most that can be held is reached).
   */
  uint32_t add(uint32_t kind, uint32_t count);

  /**
   * @brief Take some of an item out.
   * @return How many came out (less than `count` when there was not that much).
   */
  uint32_t remove(uint32_t kind, uint32_t count);

  /** @brief Whether there is at least this much of every item. */
  bool has(ItemCounts const &needed) const;

  /**
   * @brief Take this much of every item, or, when something is short, nothing.
   * @return Whether it was all there (and is taken).
   */
  bool take(ItemCounts const &needed);

  /** @brief Put this much of every item in. */
  void give(ItemCounts const &given);

  /** @brief How many of an item there are. */
  uint32_t count(uint32_t kind) const;

  /** @brief Everything held: item kind to count (never a count of zero). */
  std::map<uint32_t, uint32_t> const &all() const { return items; }

  /** @brief Drop everything. */
  void clear() { items.clear(); }

  /** @brief Write what is held, the items by their model's id. */
  void write(BinaryWriter &out, Props const &props) const;

  /**
   * @brief Replace what is held by what was written (the items that have no model now are left out).
   * @throws std::runtime_error If the data is cut short or wrong, or the version is not known; nothing has changed then.
   */
  void read(BinaryReader &in, uint32_t version, Props const &props);

private:
  std::map<uint32_t, uint32_t> items;
};
