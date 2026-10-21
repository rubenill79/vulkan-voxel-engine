#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>

#include <doctest/doctest.h>
#include "Jobs/Budget.hpp"

using jobs::Budget;

namespace {

constexpr std::uint64_t never = std::numeric_limits<std::uint64_t>::max();

} // namespace

TEST_CASE("an_unlimited_budget_is_never_spent_and_always_lets_an_item_through") {
  constexpr Budget budget = Budget::unlimited();
  CHECK(budget.isUnlimited());
  CHECK_FALSE(budget.exhausted());
  CHECK(budget.remainingNanoseconds() == never);
  for (std::size_t done : {std::size_t{0}, std::size_t{1}, std::size_t{1000000}}) {
    CHECK(budget.allowsItem(done));
  }
}

TEST_CASE("a_budget_of_nothing_is_spent_every_time_however_little_the_clock_has_moved") {
  // The clock ticks in steps of 100 nanoseconds and a read costs 24, so most of these see the very tick the budget began in.
  int spent = 0;
  for (int i = 0; i < 5000; ++i) {
    spent += Budget::nanoseconds(0).exhausted() ? 1 : 0;
  }
  CHECK(spent == 5000);
}

TEST_CASE("a_budget_of_zero_is_spent_at_once_but_still_lets_the_first_item_through") {
  Budget const budget = Budget::nanoseconds(0);
  CHECK_FALSE(budget.isUnlimited());
  CHECK(budget.exhausted());
  CHECK(budget.remainingNanoseconds() == 0);
  CHECK(budget.allowsItem(0)); // a spent budget must not starve a queue
  CHECK_FALSE(budget.allowsItem(1));
  CHECK_FALSE(budget.allowsItem(50));

  Budget const microseconds = Budget::microseconds(0);
  CHECK(microseconds.exhausted());
  CHECK(microseconds.allowsItem(0));
  CHECK_FALSE(microseconds.allowsItem(1));
}

TEST_CASE("a_budget_of_ten_seconds_is_not_spent_and_counts_down") {
  Budget const budget = Budget::microseconds(10'000'000);
  CHECK_FALSE(budget.isUnlimited());
  CHECK_FALSE(budget.exhausted());
  CHECK(budget.allowsItem(1));
  CHECK(budget.allowsItem(100000));

  std::uint64_t const first = budget.remainingNanoseconds();
  CHECK(first > 0);
  CHECK(first <= 10'000'000'000ull);
  // A test that runs for under 10 s (the CTest limit is 120): most of it is left.
  CHECK(first > 1'000'000'000ull);
  std::uint64_t last = first;
  for (int i = 0; i < 100; ++i) {
    std::uint64_t const now = budget.remainingNanoseconds();
    CHECK(now <= last); // the clock does not run backwards
    last = now;
  }
}

TEST_CASE("microseconds_and_nanoseconds_mean_what_they_say") {
  // 1 ms is a thousand times 1 us: the two budgets, made one after the other, have remainders that differ by about that.
  Budget const millisecond = Budget::microseconds(1000);
  Budget const nanos = Budget::nanoseconds(1'000'000);
  CHECK(millisecond.remainingNanoseconds() <= 1'000'000ull);
  CHECK(nanos.remainingNanoseconds() <= 1'000'000ull);
  // Neither is a thousand times too short or too long (the test can be slow, so the lower edge is loose: either could
  // already be spent on a loaded machine, and then the upper edge is all that is checked).
  Budget const generous = Budget::microseconds(5'000'000);
  CHECK(generous.remainingNanoseconds() > 1'000'000'000ull);
  CHECK(generous.remainingNanoseconds() <= 5'000'000'000ull);
}

TEST_CASE("a_budget_too_large_to_add_to_the_clock_is_unlimited_and_does_not_wrap_into_the_past") {
  CHECK(Budget::nanoseconds(never).isUnlimited());
  CHECK(Budget::nanoseconds(never - 1).isUnlimited()); // the clock is above 1, so the sum does not fit
  CHECK(Budget::microseconds(never).isUnlimited());
  CHECK(Budget::microseconds(never / 1000 + 1).isUnlimited());
  CHECK_FALSE(Budget::nanoseconds(never).exhausted());
  CHECK_FALSE(Budget::microseconds(never / 1000 + 1).exhausted());
}

TEST_CASE("a_short_budget_runs_out_after_its_time_and_stays_spent") {
  Budget const budget = Budget::microseconds(2000);
  auto const giveUp = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!budget.exhausted()) {
    REQUIRE(std::chrono::steady_clock::now() < giveUp); // fail, do not hang
    std::this_thread::yield();
  }
  CHECK(budget.remainingNanoseconds() == 0);
  CHECK(budget.exhausted());
  CHECK(budget.allowsItem(0));
  CHECK_FALSE(budget.allowsItem(1));
}
