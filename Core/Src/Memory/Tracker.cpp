#include "Memory/Tracker.hpp"

#include <format>
#include <utility>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"

namespace memory {

namespace {

logging::Channel const channel{"memory"};

bool validCharacter(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == ':' ||
         c == '-';
}

} // namespace

Tracker::~Tracker() {
  // The log is not called with the lock held: nothing else can reach a tracker that is being destroyed, but the rule is
  // the same everywhere.
  std::vector<CategoryStats> leaks;
  {
    std::lock_guard const lock(mutex_);
    for (auto const &[name, entry] : entries_) {
      CategoryStats const stats = entry.category->stats();
      if (stats.liveBytes != 0 || stats.liveBlocks != 0) {
        leaks.push_back(stats);
      }
    }
  }
  for (CategoryStats const &stats : leaks) {
    logging::warning(channel, "{} still holds {} in {} blocks as its tracker goes: a leak, or something that outlives it", stats.name,
                     formatBytes(stats.liveBytes), stats.liveBlocks);
  }
}

bool Tracker::validName(std::string_view name) noexcept {
  if (name.empty() || name.size() > maxNameBytes) {
    return false;
  }
  for (char const c : name) {
    if (!validCharacter(c)) {
      return false;
    }
  }
  return true;
}

std::expected<Category *, std::string> Tracker::tryCategory(std::string_view name, CategoryOptions const &options) {
  if (!validName(name)) {
    return std::unexpected(std::format("'{}' is not a name for a memory category: 1 to {} letters, digits and _ . : -",
                                       name.substr(0, 40), maxNameBytes));
  }
  Category *made = nullptr;
  std::string mismatch;
  {
    std::lock_guard const lock(mutex_);
    auto const found = entries_.find(name);
    if (found != entries_.end()) {
      made = found->second.category.get();
      if (options.limit != made->limit() || options.budget != made->budget()) {
        mismatch = std::format("{}: asked for with a limit of {} and a budget of {}, but it exists with {} and {}; the existing "
                               "ones stay",
                               name, options.limit, options.budget, made->limit(), made->budget());
      }
    } else if (entries_.size() >= maxCategories) {
      return std::unexpected(std::format("there are {} memory categories already: no room for '{}'", maxCategories, name));
    } else {
      auto const [position, inserted] =
          entries_.emplace(std::string(name), Entry{std::make_unique<Category>(std::string(name), options), false});
      ENGINE_ASSERT(inserted);
      made = position->second.category.get();
    }
  }
  if (!mismatch.empty()) {
    logging::warning(channel, "{}", mismatch);
  }
  return made;
}

Category &Tracker::category(std::string_view name, CategoryOptions const &options) {
  std::expected<Category *, std::string> category = tryCategory(name, options);
  ENGINE_CHECK(category.has_value(), category ? std::string() : category.error());
  if (!category) {
    return invalid_; // only reached when a handler returned from the failed check
  }
  return **category;
}

Category *Tracker::find(std::string_view name) const {
  std::lock_guard const lock(mutex_);
  auto const found = entries_.find(name);
  return found == entries_.end() ? nullptr : found->second.category.get();
}

std::vector<CategoryStats> Tracker::snapshot() const {
  std::vector<Category const *> categories;
  {
    std::lock_guard const lock(mutex_);
    categories.reserve(entries_.size());
    for (auto const &[name, entry] : entries_) {
      categories.push_back(entry.category.get());
    }
  }
  std::vector<CategoryStats> all;
  all.reserve(categories.size());
  for (Category const *category : categories) {
    all.push_back(category->stats());
  }
  return all;
}

std::uint64_t Tracker::liveBytes() const {
  std::vector<Category const *> categories;
  {
    std::lock_guard const lock(mutex_);
    for (auto const &[name, entry] : entries_) {
      categories.push_back(entry.category.get());
    }
  }
  std::uint64_t sum = 0;
  for (Category const *category : categories) {
    sum += category->liveBytes();
  }
  return sum;
}

void Tracker::checkBudgets() {
  struct Watched {
    Entry *entry;
    std::uint64_t live;
  };
  std::vector<Watched> watched;
  {
    std::lock_guard const lock(mutex_);
    for (auto &[name, entry] : entries_) {
      if (entry.category->budget() != 0) {
        watched.push_back({&entry, 0});
      }
    }
  }
  for (Watched &item : watched) {
    item.live = item.entry->category->liveBytes();
  }

  std::vector<std::string> over;
  std::vector<std::string> back;
  {
    std::lock_guard const lock(mutex_);
    for (Watched const &item : watched) {
      Entry &entry = *item.entry;
      std::uint64_t const budget = entry.category->budget();
      if (!entry.overBudget && item.live > budget) {
        entry.overBudget = true;
        over.push_back(std::format("{} is over its budget: it holds {} and the budget is {}", entry.category->name(),
                                   formatBytes(item.live), formatBytes(budget)));
      } else if (entry.overBudget && item.live <= budget - budget / 10) {
        entry.overBudget = false;
        back.push_back(std::format("{} is back under its budget: it holds {} of {}", entry.category->name(),
                                   formatBytes(item.live), formatBytes(budget)));
      }
    }
  }
  for (std::string const &line : over) {
    logging::warning(channel, "{}", line);
  }
  for (std::string const &line : back) {
    logging::info(channel, "{}", line);
  }
}

} // namespace memory
