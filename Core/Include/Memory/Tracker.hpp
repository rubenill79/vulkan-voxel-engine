#pragma once

#include <cstddef>
#include <expected>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "Memory/Category.hpp"

namespace memory {

/**
 * @brief The categories of one program, by name. The application makes one and hands out its categories (or the memory
 * resources they are) to whatever allocates big blocks; there is no global one, so a test has its own.
 *
 * A category is made the first time its name is asked for and lives as long as the tracker, at a stable address. Asking
 * again gives the same one. Any thread may ask, allocate and free; `checkBudgets` is meant for one thread (the
 * application's tick).
 *
 * Everything that allocates through a category must have freed its blocks before the tracker is destroyed. The tracker
 * says on the log channel `memory` which categories still held something, which is a leak or a destruction in the wrong
 * order.
 */
class Tracker {
public:
  /** How many categories there may be (a mod that makes them by name cannot make more). */
  static constexpr std::size_t maxCategories = 256;
  /** The longest name, in bytes. */
  static constexpr std::size_t maxNameBytes = 96;

  Tracker() = default;
  ~Tracker();
  Tracker(Tracker const &) = delete;
  Tracker &operator=(Tracker const &) = delete;

  /**
   * @brief Whether `name` is one a category can have: 1 to `maxNameBytes` characters from letters, digits and `_ . : -`
   * (`world.chunks`, `mod.my_mod.heap`). A name that comes from a mod is checked with this before it is used.
   */
  static bool validName(std::string_view name) noexcept;

  /**
   * @brief The category called `name`, made if there is none yet.
   *
   * `options` are used only when the category is made. Asking for an existing one with other options gives the existing
   * one and says so on the log (the first caller's limit stays).
   * @return The category, or why there cannot be one: the name is not valid, or there are already `maxCategories`.
   */
  std::expected<Category *, std::string> tryCategory(std::string_view name, CategoryOptions const &options = {});

  /** @brief `tryCategory` for the engine's own names, which are written in the code: a refusal is a mistake and stops the program. */
  Category &category(std::string_view name, CategoryOptions const &options = {});

  /** @brief The category called `name`, or null. */
  Category *find(std::string_view name) const;

  /** @brief The numbers of every category, sorted by name. */
  std::vector<CategoryStats> snapshot() const;

  /** @brief The sum of the live bytes of every category. */
  std::uint64_t liveBytes() const;

  /**
   * @brief Say on the log (`memory` channel, a warning) about each category that has gone over its budget since the last
   * call, once for each crossing; a category that has fallen to 90% of its budget or less is armed again, and the log says it
   * is back under. Cheap enough for every frame: a few loads for each category that has a budget.
   */
  void checkBudgets();

private:
  struct Entry {
    std::unique_ptr<Category> category;
    bool overBudget = false;
  };

  mutable std::mutex mutex_;
  std::map<std::string, Entry, std::less<>> entries_;
  // What `category` returns after its check has failed and a handler has let the program go on (a test): a category that
  // is not in the list, so that the caller has something to allocate from and nothing dereferences an empty result.
  Category invalid_{"invalid"};
};

} // namespace memory
