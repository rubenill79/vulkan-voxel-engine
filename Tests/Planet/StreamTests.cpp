#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Memory/Arena.hpp"
#include "Planet/Mesh.hpp"
#include "Planet/Sampler.hpp"
#include "Planet/Stream.hpp"
#include "Support/PlanetFixtures.hpp"

// Tiles made on the job system, nearest first (Docs/adr/015-far-terrain-on-a-sphere.md, section F): the same tile as a direct build, the order the jobs start in, the room for
// jobs that are out, cancellation, the table of ranges, a spent budget that still makes progress, and a destructor that does not hang.

namespace {

planet::TileKey keyOf(std::uint32_t n) { return planet::TileKey{static_cast<std::uint8_t>(n % 6), 6, n % 64, (n * 7) % 64}; }

std::shared_ptr<gen::Program const> shared(planet_test::TestPlanet const &planet) { return std::make_shared<gen::Program const>(planet.program); }

std::uint64_t hashOfMesh(planet::TileMeshData const &mesh) {
  math::Hasher64 hasher;
  for (gen::TileVertex const &vertex : mesh.vertices) {
    for (int c = 0; c < 3; ++c) {
      hasher.addFloat(vertex.position[c]);
      hasher.addFloat(vertex.normal[c]);
    }
    hasher.addFloat(vertex.texcoord[0]);
    hasher.addFloat(vertex.texcoord[1]);
  }
  for (std::uint32_t const index : mesh.indices) {
    hasher.add(index);
  }
  hasher.addFloat(static_cast<float>(mesh.centre.x));
  hasher.addFloat(static_cast<float>(mesh.centre.y));
  hasher.addFloat(static_cast<float>(mesh.centre.z));
  return hasher.digest();
}

/** Run every job that is queued (a pool with no workers runs nothing until asked), then take what finished. */
std::vector<planet::TileBuilt> finish(jobs::JobSystem &pool, planet::TileStreamer &streamer) {
  pool.runQueued();
  std::vector<planet::TileBuilt> out;
  streamer.collect(out);
  return out;
}

} // namespace

TEST_CASE("planet_a_streamed_tile_is_the_tile_a_direct_build_makes") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  std::vector<planet::TileKey> const keys = {keyOf(1), keyOf(8), planet::TileKey{3, 0, 0, 0}, planet::TileKey{2, 18, 77777, 131000}};
  auto const [submitted, refused] = streamer.want(keys);
  CHECK(submitted == 4);
  CHECK(refused == 0);
  std::vector<planet::TileBuilt> const built = finish(pool, streamer);
  REQUIRE(built.size() == 4);
  memory::Arena arena;
  for (std::size_t n = 0; n < 4; ++n) {
    CHECK(built[n].key == keys[n]); // in the order of the list
    planet::TileSamples const samples = planet::sampleTile(planet.program, planet.height, planet.shape, keys[n], arena);
    planet::TileMeshData const direct = planet::buildTileMesh(planet.shape, samples);
    REQUIRE(built[n].mesh != nullptr);
    CHECK(hashOfMesh(*built[n].mesh) == hashOfMesh(direct));
    CHECK(built[n].relief.lowest == samples.lowest);
    CHECK(built[n].relief.highest == samples.highest);
    std::optional<planet::Relief> const known = streamer.relief(keys[n]);
    REQUIRE(known.has_value());
    CHECK(known->lowest == samples.lowest);
    CHECK(known->highest == samples.highest);
  }
  CHECK(!streamer.relief(keyOf(2)).has_value());
  planet::StreamStats const stats = streamer.stats();
  CHECK(stats.submitted == 4);
  CHECK(stats.built == 4);
  CHECK(stats.skipped == 0);
  CHECK(stats.inFlight == 0);
  CHECK(stats.knownRelief == 4);
  CHECK(stats.buildMicroseconds > 0.0);
  CHECK(stats.longestBuildMicroseconds > 0.0);
}

TEST_CASE("planet_the_jobs_start_in_the_order_of_the_list_and_no_more_than_the_room_allows") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::StreamOptions options;
  options.maxInFlight = 3;
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape, options);
  std::vector<planet::TileKey> keys;
  for (std::uint32_t n = 0; n < 8; ++n) {
    keys.push_back(keyOf(n));
  }
  auto first = streamer.want(keys);
  CHECK(first.first == 3);
  CHECK(streamer.stats().inFlight == 3);
  CHECK(streamer.inFlight(keys[0]));
  CHECK(streamer.inFlight(keys[2]));
  CHECK(!streamer.inFlight(keys[3]));
  // Asked again with nothing collected: no room, nothing new.
  CHECK(streamer.want(keys).first == 0);
  std::vector<planet::TileBuilt> out = finish(pool, streamer);
  REQUIRE(out.size() == 3);
  CHECK(out[0].key == keys[0]);
  CHECK(out[1].key == keys[1]);
  CHECK(out[2].key == keys[2]);
  // The owner now has those three, so the list is the rest: the next three, still in order.
  std::vector<planet::TileKey> const rest(keys.begin() + 3, keys.end());
  CHECK(streamer.want(rest).first == 3);
  out = finish(pool, streamer);
  REQUIRE(out.size() == 3);
  CHECK(out[0].key == keys[3]);
  CHECK(out[2].key == keys[5]);
  CHECK(streamer.want(std::span<planet::TileKey const>(keys).subspan(6)).first == 2);
  out = finish(pool, streamer);
  CHECK(out.size() == 2);
}

TEST_CASE("planet_a_tile_that_is_no_longer_wanted_is_skipped_when_its_turn_comes") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  std::vector<planet::TileKey> const abc = {keyOf(1), keyOf(2), keyOf(3)};
  streamer.want(abc);
  // The camera moved: only the last is wanted, and a new one.
  std::vector<planet::TileKey> const cd = {keyOf(3), keyOf(4)};
  auto const second = streamer.want(cd);
  CHECK(second.first == 1);
  planet::StreamStats const before = streamer.stats();
  CHECK(before.inFlight == 4);
  CHECK(before.cancelledInFlight == 2);
  std::vector<planet::TileBuilt> const out = finish(pool, streamer);
  REQUIRE(out.size() == 2);
  CHECK(out[0].key == keyOf(3));
  CHECK(out[1].key == keyOf(4));
  planet::StreamStats const after = streamer.stats();
  CHECK(after.skipped == 2);
  CHECK(after.built == 2);
  CHECK(after.unwanted == 0); // both were still wanted when they finished
  CHECK(after.inFlight == 0);
  CHECK(after.cancelledInFlight == 0);
  CHECK(!streamer.relief(keyOf(1)).has_value()); // a skipped tile learned nothing
  // A skipped tile can be wanted again.
  CHECK(streamer.want(std::vector<planet::TileKey>{keyOf(1)}).first == 1);
  CHECK(finish(pool, streamer).size() == 1);
}

TEST_CASE("planet_a_tile_that_finishes_after_it_stopped_being_wanted_is_handed_out_and_counted") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  streamer.want(std::vector<planet::TileKey>{keyOf(1)});
  pool.runQueued();                 // it is built...
  streamer.want({});                // ...and then the owner stops wanting it, before it collects
  std::vector<planet::TileBuilt> out;
  CHECK(streamer.collect(out) == 1);
  REQUIRE(out.size() == 1);
  CHECK(out[0].key == keyOf(1));
  CHECK(streamer.stats().unwanted == 1);
  CHECK(streamer.relief(keyOf(1)).has_value());
}

TEST_CASE("planet_tiles_the_planet_cannot_hold_are_refused_and_counted_not_made") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8); // finest level 18
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  std::vector<planet::TileKey> const keys = {planet::TileKey{0, 19, 0, 0}, planet::TileKey{9, 3, 0, 0}, planet::TileKey{1, 3, 8, 0}, keyOf(1)};
  auto const [submitted, refused] = streamer.want(keys);
  CHECK(submitted == 1);
  CHECK(refused == 3);
  CHECK(finish(pool, streamer).size() == 1);
}

TEST_CASE("planet_a_spent_budget_still_takes_one_tile_and_loses_none") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  std::vector<planet::TileKey> keys;
  for (std::uint32_t n = 0; n < 5; ++n) {
    keys.push_back(keyOf(n));
  }
  streamer.want(keys);
  pool.runQueued();
  std::vector<planet::TileBuilt> out;
  std::vector<planet::TileKey> seen;
  int calls = 0;
  while (seen.size() < 5 && calls < 20) {
    out.clear();
    std::size_t const taken = streamer.collect(out, jobs::Budget::microseconds(0));
    CHECK(taken == 1); // the budget is spent from the start: one a call
    for (planet::TileBuilt const &tile : out) {
      seen.push_back(tile.key);
    }
    ++calls;
  }
  CHECK(calls == 5);
  REQUIRE(seen.size() == 5);
  CHECK(seen == keys); // in the order they finished, none lost, none twice
  out.clear();
  CHECK(streamer.collect(out) == 0);
  CHECK(streamer.stats().inFlight == 0);
}

TEST_CASE("planet_the_table_of_ranges_is_cleared_when_it_is_full_and_goes_on") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(4);
  jobs::JobSystem pool(0);
  planet::StreamOptions options;
  options.maxReliefEntries = 3;
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape, options);
  std::vector<planet::TileKey> keys;
  for (std::uint32_t n = 0; n < 5; ++n) {
    keys.push_back(keyOf(n));
  }
  streamer.want(keys);
  std::vector<planet::TileBuilt> const out = finish(pool, streamer);
  REQUIRE(out.size() == 5);
  // After three entries the table was cleared before the fourth went in: two are known now, the latest two.
  CHECK(streamer.stats().knownRelief == 2);
  CHECK(streamer.relief(keys[4]).has_value());
  CHECK(streamer.relief(keys[3]).has_value());
  CHECK(!streamer.relief(keys[0]).has_value());
}

TEST_CASE("planet_a_streamer_that_goes_with_jobs_queued_does_not_hang_and_leaves_no_job_behind") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  for (unsigned const workers : {0u, 2u}) {
    jobs::JobSystem pool(workers);
    {
      planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
      std::vector<planet::TileKey> keys;
      for (std::uint32_t n = 0; n < 20; ++n) {
        keys.push_back(keyOf(n));
      }
      streamer.want(keys);
    } // cancelled and waited for
    CHECK(pool.runQueued() == 0);
  }
}

TEST_CASE("planet_streamed_tiles_are_the_same_at_any_number_of_workers") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  std::vector<planet::TileKey> keys;
  for (std::uint32_t n = 0; n < 12; ++n) {
    keys.push_back(keyOf(n * 5 + 1));
  }
  std::map<planet::TileKey, std::uint64_t> reference;
  memory::Arena arena;
  for (planet::TileKey const key : keys) {
    reference[key] = hashOfMesh(planet::buildTileMesh(planet.shape, planet::sampleTile(planet.program, planet.height, planet.shape, key, arena)));
  }
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    jobs::JobSystem pool(workers);
    planet::StreamOptions options;
    options.maxInFlight = 5;
    planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape, options);
    std::map<planet::TileKey, std::uint64_t> got;
    std::vector<planet::TileKey> missing = keys;
    for (int round = 0; round < 40 && got.size() < keys.size(); ++round) {
      streamer.want(missing);
      pool.runQueued();
      streamer.waitIdle();
      std::vector<planet::TileBuilt> out;
      streamer.collect(out);
      for (planet::TileBuilt const &tile : out) {
        got[tile.key] = hashOfMesh(*tile.mesh);
      }
      std::erase_if(missing, [&got](planet::TileKey key) { return got.contains(key); });
    }
    CAPTURE(workers);
    CHECK(got == reference);
  }
}

// A room of 0 would be a streamer that never makes anything, so it is taken as 1; and a room of 1 is one tile out at a time, not two.
TEST_CASE("planet_a_room_of_none_is_one_and_a_room_of_one_is_one") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  for (std::size_t const asked : {std::size_t{0}, std::size_t{1}}) {
    CAPTURE(asked);
    jobs::JobSystem pool(0);
    planet::StreamOptions options;
    options.maxInFlight = asked;
    planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape, options);
    std::vector<planet::TileKey> const keys = {keyOf(1), keyOf(2), keyOf(3)};
    CHECK(streamer.want(keys).first == 1);
    CHECK(streamer.stats().inFlight == 1);
    CHECK(streamer.inFlight(keys[0]));
    CHECK(!streamer.inFlight(keys[1]));
    std::vector<planet::TileBuilt> const out = finish(pool, streamer);
    REQUIRE(out.size() == 1);
    CHECK(out[0].key == keys[0]);
  }
}

// The time the jobs took to make the tiles that were handed out is counted from the clock the jobs ran on: with no workers they all ran inside `finish`, so the total cannot be more
// than the wall clock around it, the longest one cannot be more than the total, and the total cannot be more than four times the longest (found by the mutation pass: the figure
// was only ever checked for being above zero).
TEST_CASE("planet_the_time_the_jobs_took_is_counted_inside_the_time_the_run_took") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(16);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  streamer.want(std::vector<planet::TileKey>{keyOf(1), keyOf(8), keyOf(9), keyOf(10)});
  auto const begin = std::chrono::steady_clock::now();
  std::vector<planet::TileBuilt> const out = finish(pool, streamer);
  double const wallMicroseconds = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count();
  REQUIRE(out.size() == 4);
  planet::StreamStats const stats = streamer.stats();
  CHECK(stats.buildMicroseconds > 0.0);
  CHECK(stats.buildMicroseconds <= wallMicroseconds);
  CHECK(stats.longestBuildMicroseconds > 0.0);
  CHECK(stats.longestBuildMicroseconds <= stats.buildMicroseconds);
  CHECK(4.0 * stats.longestBuildMicroseconds >= stats.buildMicroseconds);
  CHECK(stats.unwanted == 0); // all four were still wanted when they were collected
}

// At most 32 jobs out by default (the ADR's number: enough to keep the workers busy between two frames).
TEST_CASE("planet_a_streamer_with_the_default_options_keeps_at_most_32_jobs_out") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  std::vector<planet::TileKey> keys;
  for (std::uint32_t n = 0; n < 50; ++n) {
    keys.push_back(keyOf(n));
  }
  CHECK(streamer.want(keys).first == 32);
  CHECK(streamer.stats().inFlight == 32);
  CHECK(finish(pool, streamer).size() == 32);
  // The ones that did not fit are asked for again, and fit now.
  CHECK(streamer.want(std::vector<planet::TileKey>(keys.begin() + 32, keys.end())).first == 18);
}

// Cancelling everything and waiting: the jobs that had not started are skipped when their turn comes (they are not run to be thrown away), and nothing is handed out.
TEST_CASE("planet_cancelling_all_skips_the_queued_tiles_and_hands_none_out") {
  planet_test::TestPlanet const planet = planet_test::makeTestPlanet(8);
  jobs::JobSystem pool(0);
  planet::TileStreamer streamer(pool, shared(planet), planet.height, planet.shape);
  streamer.want(std::vector<planet::TileKey>{keyOf(1), keyOf(2), keyOf(3), keyOf(4), keyOf(5)});
  CHECK(streamer.stats().cancelledInFlight == 0);
  streamer.cancelAllAndWait();
  CHECK(streamer.stats().cancelledInFlight == 5);
  std::vector<planet::TileBuilt> out;
  CHECK(streamer.collect(out) == 0);
  CHECK(out.empty());
  planet::StreamStats const stats = streamer.stats();
  CHECK(stats.skipped == 5);
  CHECK(stats.built == 0);
  CHECK(stats.inFlight == 0);
}
