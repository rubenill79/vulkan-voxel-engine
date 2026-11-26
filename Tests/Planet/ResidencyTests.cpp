#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

#include <doctest/doctest.h>

#include "Math/Random.hpp"
#include "Planet/Residency.hpp"

// The table of resident tiles and its least-recently-used eviction (Docs/adr/015-far-terrain-on-a-sphere.md, section F).

namespace {

planet::TileKey keyOf(std::uint32_t n) { return planet::TileKey{static_cast<std::uint8_t>(n % 6), 4, n, n / 6}; }

} // namespace

TEST_CASE("planet_residency_counts_what_it_holds_and_replaces_a_tile_it_has") {
  planet::Residency table;
  CHECK(table.size() == 0);
  CHECK(table.bytes() == 0);
  table.insert(keyOf(1), 100, 5);
  table.insert(keyOf(2), 250, 6);
  CHECK(table.size() == 2);
  CHECK(table.bytes() == 350);
  CHECK(table.contains(keyOf(1)));
  CHECK(!table.contains(keyOf(3)));
  CHECK(table.lastUsed(keyOf(2)) == 6);
  CHECK(table.lastUsed(keyOf(3)) == 0);
  // The same tile again: its size and frame are replaced, not added.
  table.insert(keyOf(1), 40, 9);
  CHECK(table.size() == 2);
  CHECK(table.bytes() == 290);
  CHECK(table.lastUsed(keyOf(1)) == 9);
  CHECK(table.erase(keyOf(1)));
  CHECK(!table.erase(keyOf(1)));
  CHECK(table.bytes() == 250);
  CHECK(table.size() == 1);
}

TEST_CASE("planet_residency_touch_marks_a_tile_used_and_a_frame_never_goes_back") {
  planet::Residency table;
  table.insert(keyOf(1), 10, 5);
  CHECK(table.touch(keyOf(1), 8));
  CHECK(table.lastUsed(keyOf(1)) == 8);
  CHECK(table.touch(keyOf(1), 3));
  CHECK(table.lastUsed(keyOf(1)) == 8);
  CHECK(!table.touch(keyOf(2), 8));
  CHECK(table.size() == 1);
}

TEST_CASE("planet_residency_drops_the_least_recently_used_first_and_stops_under_the_budget") {
  planet::Residency table;
  for (std::uint32_t n = 0; n < 6; ++n) {
    table.insert(keyOf(n), 100, 10 + n); // tile 0 is the oldest
  }
  CHECK(table.evict(600, 100).empty()); // at the budget: nothing
  CHECK(table.evict(10'000, 100).empty());
  std::vector<planet::TileKey> const dropped = table.evict(350, 100);
  // 600 down to 350 takes three (to 300): the three oldest, oldest first.
  REQUIRE(dropped.size() == 3);
  CHECK(dropped[0] == keyOf(0));
  CHECK(dropped[1] == keyOf(1));
  CHECK(dropped[2] == keyOf(2));
  CHECK(table.bytes() == 300);
  CHECK(!table.contains(keyOf(0)));
  CHECK(table.contains(keyOf(3)));
  // A touch saves one: tile 3 is now the newest, so tile 4 goes first.
  table.touch(keyOf(3), 50);
  std::vector<planet::TileKey> const next = table.evict(250, 100);
  REQUIRE(next.size() == 1);
  CHECK(next[0] == keyOf(4));
}

TEST_CASE("planet_residency_breaks_a_tie_of_frames_by_key_so_the_same_table_gives_the_same_answer") {
  planet::Residency a;
  planet::Residency b;
  std::vector<std::uint32_t> order = {5, 2, 9, 1, 7};
  for (std::uint32_t const n : order) {
    a.insert(keyOf(n), 10, 4);
  }
  std::reverse(order.begin(), order.end());
  for (std::uint32_t const n : order) {
    b.insert(keyOf(n), 10, 4);
  }
  std::vector<planet::TileKey> const first = a.evict(20, 100);
  std::vector<planet::TileKey> const second = b.evict(20, 100);
  CHECK(first == second);
  CHECK(first.size() == 3);
  CHECK(std::is_sorted(first.begin(), first.end()));
}

TEST_CASE("planet_residency_never_drops_a_tile_used_this_frame_nor_one_to_keep") {
  planet::Residency table;
  table.insert(keyOf(0), 100, 1); // the oldest, but kept
  table.insert(keyOf(1), 100, 2);
  table.insert(keyOf(2), 100, 7); // used in the current frame
  table.insert(keyOf(3), 100, 8); // and one that is newer than the current frame
  std::vector<planet::TileKey> const dropped = table.evict(0, 7, [](planet::TileKey key) { return key == keyOf(0); });
  REQUIRE(dropped.size() == 1);
  CHECK(dropped[0] == keyOf(1));
  CHECK(table.contains(keyOf(0)));
  CHECK(table.contains(keyOf(2)));
  CHECK(table.contains(keyOf(3)));
  // The three left are over any budget under 300, and the table says so rather than pretend.
  CHECK(table.overBudget(299));
  CHECK(!table.overBudget(300));
  CHECK(table.evict(0, 7, [](planet::TileKey key) { return key == keyOf(0); }).empty());
}

TEST_CASE("planet_residency_matches_a_plain_model_over_random_runs") {
  math::Stream stream(71);
  for (int run = 0; run < 40; ++run) {
    planet::Residency table;
    std::map<planet::TileKey, std::pair<std::uint64_t, std::uint64_t>> model; // bytes, frame
    std::uint64_t frame = 1;
    for (int step = 0; step < 200; ++step) {
      planet::TileKey const key = keyOf(stream.below(30u));
      switch (stream.below(5u)) {
      case 0:
      case 1: {
        std::uint64_t const bytes = 1 + stream.below(500u);
        table.insert(key, bytes, frame);
        model[key] = {bytes, frame};
        break;
      }
      case 2:
        CHECK(table.touch(key, frame) == model.contains(key));
        if (model.contains(key)) {
          model[key].second = std::max(model[key].second, frame);
        }
        break;
      case 3:
        CHECK(table.erase(key) == (model.erase(key) == 1));
        break;
      default: {
        ++frame;
        std::uint64_t const budget = stream.below(4000u);
        auto const keep = [](planet::TileKey k) { return k.i % 7 == 0; };
        std::vector<planet::TileKey> const dropped = table.evict(budget, frame, keep);
        // The dropped were not used this frame and not kept; they went oldest first.
        std::uint64_t previousFrame = 0;
        for (planet::TileKey const gone : dropped) {
          REQUIRE(model.contains(gone));
          CHECK(model[gone].second < frame);
          CHECK(!keep(gone));
          CHECK(model[gone].second >= previousFrame);
          previousFrame = model[gone].second;
          model.erase(gone);
        }
        // Either it is under the budget or nothing that could go is left; and nothing that survives is older than something that went.
        std::uint64_t modelBytes = 0;
        bool anyCandidate = false;
        for (auto const &[k, value] : model) {
          modelBytes += value.first;
          if (value.second < frame && !keep(k)) {
            anyCandidate = true;
            if (!dropped.empty()) {
              CHECK(value.second >= previousFrame);
            }
          }
        }
        CHECK((modelBytes <= budget || !anyCandidate));
        break;
      }
      }
      std::uint64_t modelBytes = 0;
      for (auto const &[k, value] : model) {
        modelBytes += value.first;
      }
      CHECK(table.bytes() == modelBytes);
      CHECK(table.size() == model.size());
    }
  }
}
