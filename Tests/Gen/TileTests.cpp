// A tile of the generator's own samples and the service that regenerates it (Docs/adr/014-generation-graph.md, section E). The samples are held, bit for bit,
// to the hand-written formulas of spike S3 at the places that break careless code; the service is held to its promises on a pool with no workers, where
// `runQueued()` makes "started and not finished" a state a test can stand in, and then on real workers, where the promise that counts is that every request
// ends in exactly one way: installed, dropped as stale, or cancelled.

#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Preview.hpp"
#include "Gen/Tile.hpp"
#include "Jobs/Budget.hpp"
#include "Jobs/JobSystem.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using gen::TileRequest;
using gen::TileResult;
using gen::TileService;
using gen::TileServiceOptions;

constexpr double notANumber = std::numeric_limits<double>::quiet_NaN();
constexpr double infinity = std::numeric_limits<double>::infinity();

int tileFailures = 0;
void countTileFailure(assertion::Failure const &) { ++tileFailures; }

std::shared_ptr<gen::Generator const> generatorOf(gen::GraphFile const &document) {
  auto result = gen::compileGenerator(document, gen_test::palette());
  REQUIRE_MESSAGE(result.has_value(), (result.has_value() ? std::string() : result.error().text()));
  return std::make_shared<gen::Generator const>(std::move(*result));
}

std::shared_ptr<gen::Generator const> s3Generator() { return generatorOf(gen_test::s3Document()); }

TileRequest tile(double originX, double originY, double spacing, std::uint32_t count, std::uint32_t seed = 1337u) {
  TileRequest request;
  request.originX = originX;
  request.originY = originY;
  request.spacing = spacing;
  request.count = count;
  request.seed = seed;
  return request;
}

/** The surface field at each sample, from the hand-written formulas of spike S3, one point at a time. */
std::vector<float> reference(TileRequest const &request) {
  std::vector<float> heights(static_cast<std::size_t>(request.count) * request.count);
  for (std::uint32_t row = 0; row < request.count; ++row) {
    for (std::uint32_t column = 0; column < request.count; ++column) {
      double const x = request.originX + static_cast<double>(column) * request.spacing;
      double const y = request.originY + static_cast<double>(row) * request.spacing;
      heights[static_cast<std::size_t>(row) * request.count + column] = gen_test::terrainHeight(x, y, request.seed);
    }
  }
  return heights;
}

std::size_t differing(std::vector<float> const &a, std::vector<float> const &b) {
  REQUIRE(a.size() == b.size());
  std::size_t different = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    different += std::bit_cast<std::uint32_t>(a[i]) == std::bit_cast<std::uint32_t>(b[i]) ? 0 : 1;
  }
  return different;
}

std::uint32_t stampOf(std::expected<std::uint64_t, std::string> const &stamp) {
  REQUIRE_MESSAGE(stamp.has_value(), (stamp.has_value() ? std::string() : stamp.error()));
  return static_cast<std::uint32_t>(*stamp);
}

} // namespace

// --- the samples ---

TEST_CASE("a_tile_is_the_hand_written_height_at_every_sample") {
  auto const generator = s3Generator();
  struct Case {
    double x, y, spacing;
    std::uint32_t count, seed;
  };
  // Small and odd sizes, one that crosses the evaluator's tile (257 points a row), negative and far origins, fine and coarse spacings.
  for (Case const &c : {Case{0, 0, 4, 2, 1337u}, Case{-7.5, 3.25, 1, 3, 0u}, Case{-1024, -1024, 8, 17, 1337u}, Case{1.0e9, -1.0e9, 4, 33, 0xFFFFFFF0u},
                        Case{0, 0, 4, 257, 1337u}, Case{-50000, 70000, 0.001, 40, 5u}, Case{0, 0, 1000, 64, 1337u}, Case{123456.789, 0, 0.5, 130, 9u}}) {
    TileRequest const request = tile(c.x, c.y, c.spacing, c.count, c.seed);
    CAPTURE(c.x);
    CAPTURE(c.y);
    CAPTURE(c.spacing);
    CAPTURE(c.count);
    gen::TileSamples const samples = gen::sampleTile(*generator, request);
    CHECK(samples.request == request);
    CHECK(differing(samples.heights, reference(request)) == 0);
  }
}

TEST_CASE("rows_of_a_tile_in_any_pieces_add_up_to_the_whole_tile") {
  auto const generator = s3Generator();
  TileRequest const request = tile(-300, 200, 4, 100);
  std::vector<float> const whole = gen::sampleTile(*generator, request).heights;
  for (std::size_t const rowsPerPiece : {std::size_t{1}, std::size_t{3}, std::size_t{7}, std::size_t{64}, std::size_t{99}, std::size_t{100}}) {
    CAPTURE(rowsPerPiece);
    std::vector<float> pieced(whole.size());
    // Backwards, so that the order of the pieces cannot matter.
    std::size_t last = request.count;
    while (last > 0) {
      std::size_t const first = last > rowsPerPiece ? last - rowsPerPiece : 0;
      gen::sampleTileRows(*generator, request, first, last, std::span<float>(pieced).subspan(first * request.count, (last - first) * request.count));
      last = first;
    }
    CHECK(differing(pieced, whole) == 0);
  }
}

TEST_CASE("sampling_rows_asks_the_scratch_for_nothing_it_keeps") {
  auto const generator = s3Generator();
  TileRequest const request = tile(0, 0, 4, 64);
  std::vector<float> out(static_cast<std::size_t>(request.count) * 4);
  std::size_t const used = memory::threadScratch().usedBytes();
  gen::sampleTileRows(*generator, request, 10, 14, out);
  CHECK(memory::threadScratch().usedBytes() == used);
  // An empty range does nothing and an out-of-range one is a refused call, not a write.
  gen::sampleTileRows(*generator, request, 5, 5, std::span<float>());
}

TEST_CASE("sampling_rows_outside_the_tile_or_into_the_wrong_size_is_a_failed_assert_and_writes_nothing") {
  tileFailures = 0;
  assertion::ScopedHandler const handler{&countTileFailure};
  auto const generator = s3Generator();
  TileRequest const request = tile(0, 0, 4, 8);
  std::vector<float> out(16, -7.0f);
  gen::sampleTileRows(*generator, request, 0, 3, out); // 3 rows need 24 floats
  for (float const value : out) {
    CHECK(value == -7.0f);
  }
#ifndef NDEBUG
  CHECK(tileFailures >= 1); // ENGINE_ASSERT is a debug build's
#endif
}

TEST_CASE("sampling_a_tile_that_the_check_refuses_is_a_failed_check_and_not_a_silent_tile") {
  tileFailures = 0;
  assertion::ScopedHandler const handler{&countTileFailure};
  auto const generator = s3Generator();
  (void)gen::sampleTile(*generator, tile(0, 0, 4, 1)); // one sample along a side is not a tile
  CHECK(tileFailures >= 1);
  tileFailures = 0;
  (void)gen::sampleTile(*generator, tile(0, 0, 4, 4));
  CHECK(tileFailures == 0);
}

TEST_CASE("every_refusal_of_a_tile_request_says_what_is_wrong") {
  struct Case {
    char const *what;
    TileRequest request;
    char const *fragment;
  };
  TileRequest const good = tile(0, 0, 4, 16);
  auto const with = [&good](auto change) {
    TileRequest request = good;
    change(request);
    return request;
  };
  std::vector<Case> const cases = {
      {"one sample", with([](TileRequest &r) { r.count = 1; }), "1 samples along a side, not from 2 to 2048"},
      {"none", with([](TileRequest &r) { r.count = 0; }), "0 samples"},
      {"too many", with([](TileRequest &r) { r.count = 2049; }), "2049 samples"},
      {"spacing 0", with([](TileRequest &r) { r.spacing = 0; }), "spacing"},
      {"negative spacing", with([](TileRequest &r) { r.spacing = -1; }), "spacing"},
      {"nan spacing", with([](TileRequest &r) { r.spacing = notANumber; }), "spacing"},
      {"infinite spacing", with([](TileRequest &r) { r.spacing = infinity; }), "spacing"},
      {"nan origin", with([](TileRequest &r) { r.originX = notANumber; }), "origin"},
      {"infinite origin", with([](TileRequest &r) { r.originY = -infinity; }), "origin"},
      {"reaches past the largest double", with([](TileRequest &r) { r.originX = 1.7e308; r.spacing = 1.0e306; }), "past the largest"},
  };
  for (Case const &c : cases) {
    CAPTURE(c.what);
    std::optional<std::string> const problem = gen::checkTile(c.request);
    REQUIRE(problem.has_value());
    CHECK(problem->find(c.fragment) != std::string::npos);
  }
  CHECK_FALSE(gen::checkTile(good).has_value());
  // The last sample is (count - 1) steps from the origin, no more and no fewer, on each axis, and the origin is added to it (not taken from it).
  CHECK_FALSE(gen::checkTile(tile(0, 0, 1.0e308, 2)).has_value()); // one step of 1e308
  CHECK(gen::checkTile(tile(0, 0, 1.0e308, 3)).has_value());       // two steps of it are past the largest double
  CHECK(gen::checkTile(tile(1.0e308, 0, 1.0e308, 2)).has_value());
  CHECK(gen::checkTile(tile(0, 1.0e308, 1.0e308, 2)).has_value());
  CHECK_FALSE(gen::checkTile(tile(-1.0e308, 0, 1.0e308, 2)).has_value());
  CHECK_FALSE(gen::checkTile(tile(0, -1.0e308, 1.0e308, 2)).has_value());
  CHECK_FALSE(gen::checkTile(tile(0, 0, 4, 2)).has_value());
  CHECK_FALSE(gen::checkTile(tile(0, 0, 4, gen::maxTileSamples)).has_value());
}

TEST_CASE("the_shown_height_is_held_to_the_rules_range_and_to_the_sea") {
  auto const generator = s3Generator(); // surface 2 to 124, sea at 36
  CHECK(gen::shownHeight(*generator, 60.5f) == 60.5f);
  CHECK(gen::shownHeight(*generator, 124.0f) == 124.0f);
  CHECK(gen::shownHeight(*generator, 500.0f) == 124.0f);
  CHECK(gen::shownHeight(*generator, 1.0e30f) == 124.0f);
  CHECK(gen::shownHeight(*generator, 20.0f) == 36.0f);
  CHECK(gen::shownHeight(*generator, 36.0f) == 36.0f);
  CHECK(gen::shownHeight(*generator, -1.0e30f) == 36.0f);
  CHECK(gen::shownHeight(*generator, std::numeric_limits<float>::quiet_NaN()) == 36.0f);
  CHECK(gen::shownHeight(*generator, std::numeric_limits<float>::infinity()) == 124.0f);
  CHECK(gen::shownHeight(*generator, -std::numeric_limits<float>::infinity()) == 36.0f);
  // Without a sea the lowest surface is the floor.
  gen::GraphFile document = gen_test::s3Document();
  document.columns->sea.reset();
  auto const dry = generatorOf(document);
  CHECK(gen::shownHeight(*dry, 20.0f) == 20.0f);
  CHECK(gen::shownHeight(*dry, 1.0f) == 2.0f);
  CHECK(gen::shownHeight(*dry, std::numeric_limits<float>::quiet_NaN()) == 2.0f);
  CHECK(gen::shownHeight(*dry, 124.5f) == 124.0f);
}

// --- the service, on a pool with no workers ---

TEST_CASE("the_defaults_of_a_tile_request_are_the_documented_ones_and_make_a_tile") {
  TileRequest const request;
  CHECK(request.originX == 0.0);
  CHECK(request.originY == 0.0);
  CHECK(request.spacing == 4.0);
  CHECK(request.count == 256);
  CHECK(request.seed == 0u);
  CHECK(!gen::checkTile(request).has_value());
}

TEST_CASE("a_request_gives_the_tile_the_reference_gives_and_only_once") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  TileRequest const request = tile(-512, -512, 4, 128);
  std::uint32_t const stamp = stampOf(service.request(generator, request));
  CHECK(stamp == 1);
  CHECK(service.latestStamp() == 1);
  CHECK_FALSE(service.collect().has_value()); // nothing has run: a pool with no workers runs nothing by itself
  CHECK(pool.runQueued() == 32);              // 128 rows, 4 to a piece
  std::optional<TileResult> const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 1);
  REQUIRE(result->samples != nullptr);
  CHECK(result->samples->request == request);
  CHECK(differing(result->samples->heights, reference(request)) == 0);
  CHECK(result->product == nullptr);
  CHECK_FALSE(service.collect().has_value());
  gen::TileServiceStats const stats = service.stats();
  CHECK(stats.requested == 1);
  CHECK(stats.installed == 1);
  CHECK(stats.staleResults == 0);
  CHECK(stats.cancelledRequests == 0);
  CHECK(stats.piecesRun == 32);
  CHECK(stats.piecesSkipped == 0);
  CHECK(stats.inFlight == 0);
}

TEST_CASE("the_next_request_cancels_the_queued_pieces_of_the_one_before_and_the_count_is_exact") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  TileRequest const first = tile(0, 0, 4, 128);   // 32 pieces
  TileRequest const second = tile(64, 64, 2, 64); // 16 pieces
  CHECK(stampOf(service.request(generator, first)) == 1);
  CHECK(stampOf(service.request(generator, second)) == 2);
  // The first's 32 pieces are skipped when a thread comes to them (not counted as run) and only the second's 16 run.
  pool.runQueued();
  CHECK(pool.sampleStats().skipped == 32);
  std::optional<TileResult> const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 2);
  CHECK(differing(result->samples->heights, reference(second)) == 0);
  gen::TileServiceStats const stats = service.stats();
  CHECK(stats.requested == 2);
  CHECK(stats.installed == 1);
  CHECK(stats.cancelledRequests == 1);
  CHECK(stats.piecesRun == 16);
  CHECK(stats.piecesSkipped == 32);
  CHECK(stats.staleResults == 0);
  CHECK(stats.inFlight == 0);
}

TEST_CASE("a_result_that_finishes_after_a_newer_request_began_is_dropped_and_counted") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  CHECK(stampOf(service.request(generator, tile(0, 0, 4, 32))) == 1);
  pool.runQueued();                                                  // the first is done and published, not yet collected
  CHECK(stampOf(service.request(generator, tile(10, 10, 4, 32))) == 2); // and now a newer one exists
  CHECK_FALSE(service.collect().has_value());                        // the first is stale; the second has not run
  CHECK(service.stats().staleResults == 1);
  pool.runQueued();
  std::optional<TileResult> const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 2);
  CHECK(service.stats().installed == 1);
  CHECK(service.stats().staleResults == 1);
}

TEST_CASE("when_two_results_are_waiting_only_the_newest_is_installed") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  stampOf(service.request(generator, tile(0, 0, 4, 16)));
  pool.runQueued();
  stampOf(service.request(generator, tile(8, 8, 4, 16)));
  pool.runQueued();
  std::optional<TileResult> const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 2);
  CHECK(service.stats().staleResults == 1);
  CHECK(service.stats().installed == 1);
}

TEST_CASE("a_budget_that_is_spent_still_installs_one_and_frees_one_request_a_call_after_that") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  for (int i = 0; i < 4; ++i) {
    stampOf(service.request(generator, tile(i * 8.0, 0, 4, 8)));
    pool.runQueued(); // each finishes before the next, so none is cancelled and every one waits to be freed
  }
  CHECK(service.stats().inFlight == 4);
  jobs::Budget const spent = jobs::Budget::microseconds(0);
  REQUIRE(spent.exhausted());
  // The install is the call's first item; the freeing waits for the next call.
  std::optional<TileResult> const result = service.collect(spent);
  REQUIRE(result.has_value());
  CHECK(result->stamp == 4);
  CHECK(service.stats().inFlight == 4);
  // Nothing to install now: the first item is the freeing of one request, whatever the budget.
  CHECK_FALSE(service.collect(spent).has_value());
  CHECK(service.stats().inFlight == 3);
  CHECK_FALSE(service.collect(spent).has_value());
  CHECK(service.stats().inFlight == 2);
  // An unlimited budget frees the rest.
  CHECK_FALSE(service.collect().has_value());
  CHECK(service.stats().inFlight == 0);
}

TEST_CASE("a_request_that_still_has_jobs_queued_is_not_freed_by_collect") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  stampOf(service.request(generator, tile(0, 0, 4, 16)));
  CHECK_FALSE(service.collect().has_value());
  CHECK(service.stats().inFlight == 1);
  pool.runQueued();
  CHECK(service.collect().has_value());
  CHECK(service.stats().inFlight == 0);
}

TEST_CASE("the_generator_is_kept_alive_by_the_request_and_let_go_when_it_is_freed") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  std::weak_ptr<gen::Generator const> watcher;
  {
    auto generator = s3Generator();
    watcher = generator;
    stampOf(service.request(std::move(generator), tile(0, 0, 4, 16)));
  }
  CHECK_FALSE(watcher.expired()); // the owner has let go of it; the queued jobs have not
  pool.runQueued();
  auto const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(differing(result->samples->heights, reference(tile(0, 0, 4, 16))) == 0);
  CHECK(watcher.expired()); // freed with the request
}

TEST_CASE("the_product_is_made_once_by_the_last_piece_from_the_whole_tile_and_not_for_a_cancelled_request") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  int calls = 0;
  std::size_t differentWhenCalled = 1;
  // 49 rows in pieces of 4: the last piece has one row, and the count of pieces (13) is the one that "the last piece to finish" is counted against.
  TileRequest const wanted = tile(100, -100, 4, 49);
  auto const finish = [&](gen::TileSamples const &samples, jobs::JobGroup const &) -> gen::TileProduct {
    ++calls;
    differentWhenCalled = differing(samples.heights, reference(samples.request)); // every piece was in when the last one called us
    return std::make_shared<std::uint32_t const>(0xC0FFEEu);
  };
  stampOf(service.request(generator, tile(0, 0, 4, 48), finish)); // cancelled before any piece runs
  stampOf(service.request(generator, wanted, finish));
  pool.runQueued();
  CHECK(calls == 1);
  CHECK(differentWhenCalled == 0);
  auto const result = service.collect();
  REQUIRE(result.has_value());
  REQUIRE(result->product != nullptr);
  CHECK(*std::static_pointer_cast<std::uint32_t const>(result->product) == 0xC0FFEEu);
  CHECK(service.stats().cancelledRequests == 1);
}

TEST_CASE("a_request_made_while_the_product_of_the_one_before_is_being_made_drops_that_one") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  int firstCalls = 0;
  int secondCalls = 0;
  bool sawCancel = false;
  auto const secondFinish = [&](gen::TileSamples const &, jobs::JobGroup const &) -> gen::TileProduct {
    ++secondCalls;
    return std::make_shared<int const>(2);
  };
  auto const firstFinish = [&](gen::TileSamples const &, jobs::JobGroup const &group) -> gen::TileProduct {
    ++firstCalls;
    // The owner edits the document just now (here: the pool has no workers, so this job runs on the owner thread and may call the service).
    stampOf(service.request(generator, tile(5, 5, 4, 16), secondFinish));
    sawCancel = group.cancelled();
    return std::make_shared<int const>(1);
  };
  stampOf(service.request(generator, tile(0, 0, 4, 16), firstFinish));
  pool.runQueued(); // the first's last piece makes its product, which asks for the second; the second's pieces run in the same call
  CHECK(sawCancel);
  CHECK(firstCalls == 1);
  CHECK(secondCalls == 1);
  auto const result = service.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 2);
  CHECK(*std::static_pointer_cast<int const>(result->product) == 2);
  CHECK(service.stats().cancelledRequests == 1); // the first ran every piece and was still never handed out
  CHECK(service.stats().staleResults == 0);      // it was not even published: its product was dropped at once
}

TEST_CASE("a_refused_request_cancels_nothing_queues_nothing_and_keeps_the_stamp") {
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  stampOf(service.request(generator, tile(0, 0, 4, 16)));
  auto const none = service.request(nullptr, tile(0, 0, 4, 16));
  REQUIRE_FALSE(none.has_value());
  CHECK(none.error().find("no generator") != std::string::npos);
  auto const bad = service.request(generator, tile(0, 0, 4, 1));
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().find("samples along a side") != std::string::npos);
  CHECK(service.latestStamp() == 1);
  CHECK(service.stats().requested == 1);
  // The first request still runs: nothing cancelled it.
  CHECK(pool.runQueued() == 4);
  CHECK(service.collect().has_value());
}

TEST_CASE("destroying_a_service_drops_what_is_queued_and_leaves_the_pool_clean") {
  jobs::JobSystem pool(0);
  {
    TileService service(pool);
    auto const generator = s3Generator();
    stampOf(service.request(generator, tile(0, 0, 4, 64)));
    stampOf(service.request(generator, tile(0, 0, 4, 64)));
  }
  CHECK(pool.runQueued() == 0);
}

TEST_CASE("a_service_belongs_to_the_thread_that_made_it_until_it_is_handed_over") {
  tileFailures = 0;
  assertion::ScopedHandler const handler{&countTileFailure};
  jobs::JobSystem pool(0);
  TileService service(pool);
  auto const generator = s3Generator();
  std::thread other([&] {
    (void)service.collect();
  });
  other.join();
#ifndef NDEBUG
  CHECK(tileFailures == 1); // ENGINE_ASSERT is a debug build's
#endif
  tileFailures = 0;
  std::thread adopting([&] {
    service.adoptCurrentThread();
    stampOf(service.request(generator, tile(0, 0, 4, 8)));
    (void)service.collect();
  });
  adopting.join();
  CHECK(tileFailures == 0);
  service.adoptCurrentThread();
}

// --- the service, on workers ---

TEST_CASE("the_same_tile_comes_out_at_any_number_of_workers_and_any_size_of_piece") {
  auto const generator = s3Generator();
  TileRequest const request = tile(-2048, 1024, 4, 200, 77u);
  std::vector<float> const expected = reference(request);
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    // 0 is not a size of piece, and is taken as 1 (a division by it would stop the program).
    for (std::size_t const rowsPerPiece : {std::size_t{0}, std::size_t{1}, std::size_t{3}, std::size_t{4}, std::size_t{64}, std::size_t{1000}}) {
      CAPTURE(workers);
      CAPTURE(rowsPerPiece);
      jobs::JobSystem pool(workers);
      TileServiceOptions options;
      options.rowsPerPiece = rowsPerPiece;
      TileService service(pool, options);
      stampOf(service.request(generator, request));
      service.waitIdle();
      auto const result = service.collect();
      REQUIRE(result.has_value());
      CHECK(differing(result->samples->heights, expected) == 0);
    }
  }
}

TEST_CASE("every_request_ends_in_exactly_one_way_installed_stale_or_cancelled_whatever_the_workers_do") {
  auto const generator = s3Generator();
  for (unsigned const workers : {0u, 2u, 8u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    TileServiceOptions options;
    options.rowsPerPiece = 2;
    TileService service(pool, options);
    std::uint64_t lastStamp = 0;
    TileRequest lastRequest;
    std::uint64_t seenStamp = 0;
    for (int i = 0; i < 200; ++i) {
      lastRequest = tile(i * 3.0, -i * 5.0, 4, 32 + 16 * static_cast<std::uint32_t>(i % 3));
      lastStamp = static_cast<std::uint64_t>(stampOf(service.request(generator, lastRequest)));
      if (i % 3 == 0) {
        pool.runQueued();
        if (auto const result = service.collect()) {
          CHECK(result->stamp > seenStamp);          // only ever newer than what was installed before
          CHECK(result->stamp <= lastStamp);
          seenStamp = result->stamp;
        }
      }
    }
    service.waitIdle();
    auto const result = service.collect();
    REQUIRE(result.has_value()); // the newest request was never cancelled, so waitIdle finished it
    CHECK(result->stamp == lastStamp);
    CHECK(differing(result->samples->heights, reference(lastRequest)) == 0);
    gen::TileServiceStats const stats = service.stats();
    CHECK(stats.inFlight == 0);
    CHECK(stats.requested == 200);
    CHECK(stats.requested == stats.installed + stats.staleResults + stats.cancelledRequests);
    std::uint64_t pieces = 0;
    for (int i = 0; i < 200; ++i) {
      std::uint32_t const count = 32 + 16 * static_cast<std::uint32_t>(i % 3);
      pieces += (count + 1) / 2;
    }
    CHECK(stats.piecesRun + stats.piecesSkipped == pieces);
  }
}

TEST_CASE("destroying_a_service_waits_for_the_job_that_runs") {
  jobs::JobSystem pool(2);
  auto const generator = s3Generator();
  std::atomic<bool> started{false};
  std::atomic<bool> release{false};
  std::atomic<bool> destroyed{false};
  auto service = std::make_unique<TileService>(pool);
  stampOf(service->request(generator, tile(0, 0, 4, 8), [&](gen::TileSamples const &, jobs::JobGroup const &) -> gen::TileProduct {
    started.store(true);
    while (!release.load()) {
      std::this_thread::yield();
    }
    return nullptr;
  }));
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while (!started.load() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }
  REQUIRE(started.load());
  std::thread destroyer([&] {
    service.reset();
    destroyed.store(true);
  });
  // The product's job is blocked: the destructor must be too. (This can only miss a bug, never report one that is not there.)
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK_FALSE(destroyed.load());
  release.store(true);
  destroyer.join();
  CHECK(destroyed.load());
}
