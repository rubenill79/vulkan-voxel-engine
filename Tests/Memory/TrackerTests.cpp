#include <algorithm>
#include <atomic>
#include <cstdint>
#include <format>
#include <latch>
#include <memory>
#include <memory_resource>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Memory/Tracker.hpp"

using memory::Category;
using memory::CategoryOptions;
using memory::Tracker;

namespace {

int reportedFailures = 0;
void countFailure(assertion::Failure const &) { ++reportedFailures; }

/** What the channel `memory` wrote at a level, in order. */
std::vector<std::string> memoryLines(logging::MemorySink const &sink, logging::Level level) {
  std::vector<std::string> lines;
  for (logging::MemorySink::Entry const &entry : sink.entries()) {
    if (entry.channel == "memory" && entry.level == level) {
      lines.push_back(entry.message);
    }
  }
  return lines;
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

} // namespace

TEST_CASE("asking_for_a_category_twice_gives_the_same_one_at_the_same_address") {
  Tracker tracker;
  Category &first = tracker.category("test.tracker.same");
  for (int i = 0; i < 100; ++i) {
    tracker.category(std::format("test.tracker.other_{}", i)); // more categories must not move the first
  }
  Category &again = tracker.category("test.tracker.same");
  CHECK(&first == &again);
  CHECK(first.name() == "test.tracker.same");
  CHECK(tracker.find("test.tracker.same") == &first);
  CHECK(tracker.find("test.tracker.nothing") == nullptr);
  CHECK(tracker.snapshot().size() == 101);
}

TEST_CASE("a_name_that_cannot_be_a_category_is_refused") {
  for (std::string_view const good : {"a", "world.chunks", "mod.my_mod-2:heap", "A.B.9"}) {
    CHECK_MESSAGE(Tracker::validName(good), good);
  }
  CHECK(Tracker::validName(std::string(Tracker::maxNameBytes, 'a')));
  for (std::string_view const bad : {"", "has space", "slash/name", "tab\tname", "semi;colon", "caf\xC3\xA9", "line\nbreak"}) {
    CHECK_MESSAGE(!Tracker::validName(bad), bad);
  }
  CHECK_FALSE(Tracker::validName(std::string(Tracker::maxNameBytes + 1, 'a')));

  Tracker tracker;
  std::expected<Category *, std::string> const refused = tracker.tryCategory("bad name");
  REQUIRE_FALSE(refused.has_value());
  CHECK(contains(refused.error(), "bad name"));
  std::expected<Category *, std::string> const huge = tracker.tryCategory(std::string(5000, 'x'));
  REQUIRE_FALSE(huge.has_value());
  CHECK(huge.error().size() < 400); // the message does not repeat a name of any length
  CHECK(tracker.snapshot().empty());
}

TEST_CASE("a_tracker_holds_a_fixed_number_of_categories_and_says_no_to_one_more") {
  Tracker tracker;
  std::vector<Category *> made;
  for (std::size_t i = 0; i < Tracker::maxCategories; ++i) {
    std::expected<Category *, std::string> category = tracker.tryCategory(std::format("test.tracker.many_{}", i));
    REQUIRE(category.has_value());
    made.push_back(*category);
  }
  std::expected<Category *, std::string> const one_more = tracker.tryCategory("test.tracker.one_more");
  REQUIRE_FALSE(one_more.has_value());
  CHECK(contains(one_more.error(), std::format("{} memory categories", Tracker::maxCategories)));
  CHECK(contains(one_more.error(), "test.tracker.one_more"));
  // The ones that exist can still be asked for, and are the same.
  std::expected<Category *, std::string> const first = tracker.tryCategory("test.tracker.many_0");
  REQUIRE(first.has_value());
  CHECK(*first == made[0]);
  CHECK(tracker.snapshot().size() == Tracker::maxCategories);
}

TEST_CASE("category_stops_the_program_on_a_bad_name_and_hands_back_something_that_works") {
  reportedFailures = 0;
  assertion::ScopedHandler const handler(&countFailure);
  Tracker tracker;
  Category &fallback = tracker.category("bad name");
  CHECK(reportedFailures == 1); // a check, which is there in every build
  void *const pointer = fallback.tryAllocate(10);
  CHECK(pointer != nullptr);
  fallback.deallocate(pointer, 10);
  CHECK(tracker.snapshot().empty()); // and it is not one of the categories
  CHECK(tracker.find("bad name") == nullptr);

  Category &good = tracker.category("test.tracker.fine");
  CHECK(reportedFailures == 1);
  CHECK(&good != &fallback);
}

TEST_CASE("asking_again_with_other_options_keeps_the_first_and_says_so") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Tracker tracker;
  Category &first = tracker.category("test.tracker.options", {.limit = 1000, .budget = 500});
  CHECK(memoryLines(*sink, logging::Level::Warning).empty());

  Category &same = tracker.category("test.tracker.options", {.limit = 1000, .budget = 500});
  CHECK(&same == &first);
  CHECK(memoryLines(*sink, logging::Level::Warning).empty()); // the same options: nothing to say

  Category &other = tracker.category("test.tracker.options", {.limit = 2000, .budget = 500});
  CHECK(&other == &first);
  CHECK(first.limit() == 1000); // the first caller's limit stays
  std::vector<std::string> const warnings = memoryLines(*sink, logging::Level::Warning);
  REQUIRE(warnings.size() == 1);
  CHECK(contains(warnings[0], "test.tracker.options"));
  CHECK(contains(warnings[0], "limit of 2000"));
  CHECK(contains(warnings[0], "exists with 1000"));

  Category &budget = tracker.category("test.tracker.options", {.limit = 1000, .budget = 7});
  CHECK(&budget == &first);
  CHECK(memoryLines(*sink, logging::Level::Warning).size() == 2); // the budget differs: also said
}

TEST_CASE("a_category_made_with_a_limit_by_the_tracker_keeps_it") {
  Tracker tracker;
  Category &category = tracker.category("test.tracker.mod_heap", {.limit = 1000});
  void *const a = category.tryAllocate(800);
  CHECK(a != nullptr);
  CHECK(category.tryAllocate(800) == nullptr);
  CHECK(tracker.snapshot()[0].refused == 1);
  category.deallocate(a, 800);
}

TEST_CASE("a_snapshot_lists_every_category_sorted_by_name_and_the_tracker_sums_their_bytes") {
  Tracker tracker;
  Category &zeta = tracker.category("test.tracker.zeta");
  Category &alpha = tracker.category("test.tracker.alpha");
  Category &mid = tracker.category("test.tracker.mid", {.limit = 5000, .budget = 4000});
  void *const z = zeta.allocate(1000);
  void *const a = alpha.allocate(200);
  void *const m1 = mid.allocate(30);
  void *const m2 = mid.allocate(30);

  std::vector<memory::CategoryStats> const all = tracker.snapshot();
  REQUIRE(all.size() == 3);
  CHECK(all[0].name == "test.tracker.alpha");
  CHECK(all[1].name == "test.tracker.mid");
  CHECK(all[2].name == "test.tracker.zeta");
  CHECK(all[0].liveBytes == 200);
  CHECK(all[1].liveBytes == 60);
  CHECK(all[1].liveBlocks == 2);
  CHECK(all[1].limit == 5000);
  CHECK(all[1].budget == 4000);
  CHECK(all[2].liveBytes == 1000);
  CHECK(tracker.liveBytes() == 1260);

  zeta.deallocate(z, 1000);
  alpha.deallocate(a, 200);
  mid.deallocate(m1, 30);
  mid.deallocate(m2, 30);
  CHECK(tracker.liveBytes() == 0);
}

TEST_CASE("a_category_over_its_budget_is_reported_once_for_each_crossing") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Tracker tracker;
  Category &category = tracker.category("test.tracker.budget", {.budget = 1000});
  auto const warnings = [&] { return memoryLines(*sink, logging::Level::Warning); };
  auto const backUnder = [&] { return memoryLines(*sink, logging::Level::Info); };

  void *const p1 = category.allocate(500);
  tracker.checkBudgets();
  CHECK(warnings().empty());

  void *const p2 = category.allocate(600); // 1,100
  tracker.checkBudgets();
  REQUIRE(warnings().size() == 1);
  CHECK(contains(warnings()[0], "test.tracker.budget"));
  CHECK(contains(warnings()[0], "over its budget"));
  CHECK(contains(warnings()[0], "it holds 1.1 KiB and the budget is 1000 B")); // what it holds, then the budget
  tracker.checkBudgets();
  tracker.checkBudgets();
  CHECK(warnings().size() == 1); // still over, and said once

  category.deallocate(p2, 600); // 500
  tracker.checkBudgets();
  REQUIRE(backUnder().size() == 1);
  CHECK(contains(backUnder()[0], "back under"));
  CHECK(contains(backUnder()[0], "it holds 500 B of 1000 B"));

  void *const p3 = category.allocate(450); // 950: under the budget, so nothing is said
  tracker.checkBudgets();
  CHECK(warnings().size() == 1);
  void *const p4 = category.allocate(100); // 1,050: over again
  tracker.checkBudgets();
  CHECK(warnings().size() == 2);

  category.deallocate(p4, 100); // 950: under the budget but not under 90% of it
  tracker.checkBudgets();
  CHECK(backUnder().size() == 1);
  category.deallocate(p1, 500); // 450
  tracker.checkBudgets();
  CHECK(backUnder().size() == 2);
  category.deallocate(p3, 450);
}

TEST_CASE("the_budget_is_crossed_above_it_and_left_at_ninety_percent_of_it_exactly") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Tracker tracker;
  Category &category = tracker.category("test.tracker.edges", {.budget = 1000});

  void *const exact = category.allocate(1000); // at the budget is not over it
  tracker.checkBudgets();
  CHECK(memoryLines(*sink, logging::Level::Warning).empty());
  void *const one = category.allocate(1); // 1,001
  tracker.checkBudgets();
  CHECK(memoryLines(*sink, logging::Level::Warning).size() == 1);
  category.deallocate(one, 1);
  category.deallocate(exact, 1000);
  tracker.checkBudgets(); // 0: back under
  CHECK(memoryLines(*sink, logging::Level::Info).size() == 1);

  void *const over = category.allocate(1001);
  tracker.checkBudgets();
  CHECK(memoryLines(*sink, logging::Level::Warning).size() == 2);
  category.deallocate(over, 1001);
  void *const ninety = category.allocate(901);
  tracker.checkBudgets(); // 901 is above 90% of 1000
  CHECK(memoryLines(*sink, logging::Level::Info).size() == 1);
  category.deallocate(ninety, 901);
  void *const edge = category.allocate(900);
  tracker.checkBudgets(); // 900 is 90%: back under
  CHECK(memoryLines(*sink, logging::Level::Info).size() == 2);
  category.deallocate(edge, 900);
}

TEST_CASE("a_category_without_a_budget_is_never_reported_however_much_it_holds") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  Tracker tracker;
  Category &category = tracker.category("test.tracker.no_budget");
  void *const big = category.allocate(std::size_t{64} << 20);
  tracker.checkBudgets();
  CHECK(memoryLines(*sink, logging::Level::Warning).empty());
  category.deallocate(big, std::size_t{64} << 20);
}

TEST_CASE("a_tracker_says_which_categories_still_hold_memory_when_it_goes") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  void *leaked = nullptr;
  {
    Tracker tracker;
    Category &leaky = tracker.category("test.tracker.leaky");
    Category &clean = tracker.category("test.tracker.clean");
    leaked = leaky.allocate(2048);
    void *const fine = clean.allocate(64);
    clean.deallocate(fine, 64);
  }
  std::vector<std::string> const warnings = memoryLines(*sink, logging::Level::Warning);
  REQUIRE(warnings.size() == 1);
  CHECK(contains(warnings[0], "test.tracker.leaky"));
  CHECK(contains(warnings[0], "2.0 KiB"));
  CHECK(contains(warnings[0], "1 blocks"));
  // The category forwarded to the runtime's own resource, so that is where the leaked block goes back.
  std::pmr::new_delete_resource()->deallocate(leaked, 2048);

  sink->clear();
  {
    Tracker tracker;
    Category &category = tracker.category("test.tracker.tidy");
    void *const pointer = category.allocate(10);
    category.deallocate(pointer, 10);
  }
  CHECK(memoryLines(*sink, logging::Level::Warning).empty()); // all given back: nothing to say
}

TEST_CASE("categories_are_made_and_used_from_many_threads_at_once") {
  Tracker tracker;
  constexpr int names = 10;
  constexpr int threads = 8;
  constexpr int rounds = 2000;
  std::latch go(1);
  std::vector<std::thread> pool;
  for (int t = 0; t < threads; ++t) {
    pool.emplace_back([&] {
      go.wait();
      for (int round = 0; round < rounds; ++round) {
        for (int n = 0; n < names; ++n) {
          Category &category = tracker.category(std::format("test.tracker.shared_{}", n));
          void *const pointer = category.allocate(64);
          category.deallocate(pointer, 64);
        }
      }
    });
  }
  go.count_down();
  for (std::thread &thread : pool) {
    thread.join();
  }
  std::vector<memory::CategoryStats> const all = tracker.snapshot();
  REQUIRE(all.size() == names); // each name made once, however many threads asked at the same moment
  for (memory::CategoryStats const &stats : all) {
    CHECK(stats.allocations == threads * rounds);
    CHECK(stats.liveBytes == 0);
  }
}

TEST_CASE("the_first_and_the_last_character_of_every_kind_make_a_good_name_and_the_ones_beside_them_do_not") {
  for (std::string_view const good : {"a.z", "A.Z", "0.9", "_.-", "x:y"}) {
    CHECK_MESSAGE(Tracker::validName(good), good);
  }
  // The characters just outside each range: '/' before '0', '@' before 'A', '[' after 'Z', '`' before 'a', '{' after 'z'.
  for (std::string_view const bad : {"a/b", "a@b", "a[b", "a`b", "a{b", "a\x7F" "b"}) {
    CHECK_MESSAGE(!Tracker::validName(bad), bad);
  }
}

TEST_CASE("a_block_of_no_bytes_that_is_never_given_back_is_still_a_leak") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  void *leaked = nullptr;
  {
    Tracker tracker;
    leaked = tracker.category("test.tracker.zero_leak").allocate(0);
  }
  std::vector<std::string> const warnings = memoryLines(*sink, logging::Level::Warning);
  REQUIRE(warnings.size() == 1);
  CHECK(contains(warnings[0], "test.tracker.zero_leak"));
  CHECK(contains(warnings[0], "1 blocks"));
  std::pmr::new_delete_resource()->deallocate(leaked, 0);
}
