#include <cmath>
#include <limits>
#include <string>

#include <doctest/doctest.h>

#include "Planet/HandOver.hpp"

// The hand-over between the voxel chunks and the far tiles (Docs/adr/017-streaming-chunks-and-the-hand-over.md, section D): the two functions of the camera's distance that the scene shader
// repeats. The shader and these are held against each other by a picture (Tests/RenderGpu/HandOverGpuTests.cpp).

namespace {

using planet::HandOver;

HandOver const ring{100.0, 140.0, 2.0};

} // namespace

TEST_CASE("planet_hand_over_the_weight_is_0_inside_1_outside_and_the_smooth_cubic_between") {
  CHECK(planet::handOverWeight(ring, 0.0) == 0.0);
  CHECK(planet::handOverWeight(ring, 99.999) == 0.0);
  CHECK(planet::handOverWeight(ring, 100.0) == 0.0);
  CHECK(planet::handOverWeight(ring, 120.0) == 0.5);
  CHECK(planet::handOverWeight(ring, 140.0) == 1.0);
  CHECK(planet::handOverWeight(ring, 1.0e9) == 1.0);
  // A quarter of the way: 3 t^2 - 2 t^3 at 0.25 and at 0.75.
  CHECK(planet::handOverWeight(ring, 110.0) == doctest::Approx(0.15625));
  CHECK(planet::handOverWeight(ring, 130.0) == doctest::Approx(0.84375));
  // Monotone, and flat at both ends: the first step off `inner` changes it by less than the same step in the middle.
  double previous = 0.0;
  for (int step = 0; step <= 400; ++step) {
    double const weight = planet::handOverWeight(ring, 90.0 + 0.125 * step);
    CHECK(weight >= previous);
    previous = weight;
  }
  CHECK(planet::handOverWeight(ring, 100.5) < 0.001);
  CHECK(planet::handOverWeight(ring, 139.5) > 0.999);
}

TEST_CASE("planet_hand_over_a_tile_is_drop_below_inside_the_ring_and_at_its_own_height_beyond_it") {
  CHECK(planet::tileDrop(ring, 0.0) == 2.0);
  CHECK(planet::tileDrop(ring, 100.0) == 2.0);
  CHECK(planet::tileDrop(ring, 120.0) == 1.0);
  CHECK(planet::tileDrop(ring, 140.0) == 0.0);
  CHECK(planet::tileDrop(ring, 5000.0) == 0.0);
  double previous = 2.0;
  for (int step = 0; step <= 400; ++step) {
    double const drop = planet::tileDrop(ring, 90.0 + 0.125 * step);
    CHECK(drop <= previous);
    previous = drop;
  }
  // The drop is the record's own number: a drop of 0 leaves the tile where it is.
  CHECK(planet::tileDrop(HandOver{100.0, 140.0, 0.0}, 50.0) == 0.0);
  CHECK(planet::tileDrop(HandOver{100.0, 140.0, 7.5}, 50.0) == 7.5);
}

TEST_CASE("planet_hand_over_a_chunk_is_kept_with_the_probability_one_less_the_weight_and_the_tile_rises_as_it_goes") {
  for (double const distance : {0.0, 90.0, 100.0, 104.0, 110.0, 120.0, 131.0, 140.0, 200.0}) {
    CAPTURE(distance);
    CHECK(planet::chunkKeep(ring, distance) == 1.0 - planet::handOverWeight(ring, distance));
    // What the tile has risen is what the chunk has lost: the two meet with no gap in the ring.
    CHECK(planet::tileDrop(ring, distance) / ring.drop == doctest::Approx(planet::chunkKeep(ring, distance)));
  }
  CHECK(planet::chunkKeep(ring, 50.0) == 1.0);
  CHECK(planet::chunkKeep(ring, 150.0) == 0.0);
}

TEST_CASE("planet_hand_over_a_fragment_is_kept_when_its_noise_is_under_the_probability_and_the_share_kept_is_the_probability") {
  // Inside the ring every noise in [0, 1) keeps, beyond it none does: the edges of the noise's range are the cases that decide a pixel at the ends.
  CHECK(planet::chunkFragmentKept(ring, 50.0, 0.0));
  CHECK(planet::chunkFragmentKept(ring, 50.0, 0.9999999));
  CHECK(!planet::chunkFragmentKept(ring, 150.0, 0.0));
  CHECK(!planet::chunkFragmentKept(ring, 150.0, 0.9999999));
  // At the middle the probability is a half: the noise 0.25 stays and 0.5 and 0.75 do not.
  CHECK(planet::chunkFragmentKept(ring, 120.0, 0.25));
  CHECK(!planet::chunkFragmentKept(ring, 120.0, 0.5));
  CHECK(!planet::chunkFragmentKept(ring, 120.0, 0.75));
  // Over an even spread of the noise, the share kept is the probability, at any distance.
  for (double const distance : {101.0, 110.0, 120.0, 130.0, 139.0}) {
    int kept = 0;
    constexpr int count = 10000;
    for (int n = 0; n < count; ++n) {
      kept += planet::chunkFragmentKept(ring, distance, (n + 0.5) / count) ? 1 : 0;
    }
    CAPTURE(distance);
    CHECK(static_cast<double>(kept) / count == doctest::Approx(planet::chunkKeep(ring, distance)).epsilon(0.001));
  }
}

TEST_CASE("planet_hand_over_the_ring_for_a_load_radius_is_a_chunks_diagonal_inside_it_and_inner_is_four_fifths_of_outer") {
  HandOver const standard = planet::handOverForLoadRadius(192.0);
  CHECK(standard.outer == 136.0);
  CHECK(standard.inner == doctest::Approx(108.8));
  CHECK(standard.drop == 2.0);
  CHECK(!planet::checkHandOver(standard).has_value());
  // The default is the one for the default load radius.
  HandOver const defaults;
  CHECK(defaults.outer == standard.outer);
  CHECK(defaults.inner == doctest::Approx(standard.inner));
  CHECK(defaults.drop == standard.drop);
  // A small radius keeps at least half of itself.
  HandOver const small = planet::handOverForLoadRadius(100.0, 3.0);
  CHECK(small.outer == 50.0);
  CHECK(small.inner == 40.0);
  CHECK(small.drop == 3.0);
  CHECK(planet::handOverForLoadRadius(56.0).outer == 28.0);
  CHECK(planet::handOverForLoadRadius(112.0).outer == 56.0);
  CHECK(planet::handOverForLoadRadius(120.0).outer == 64.0);
  CHECK(!planet::checkHandOver(planet::handOverForLoadRadius(1.0)).has_value());
  CHECK(!planet::checkHandOver(planet::handOverForLoadRadius(1024.0)).has_value());
}

TEST_CASE("planet_hand_over_numbers_that_cannot_make_a_ring_are_refused_in_a_sentence") {
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  constexpr double inf = std::numeric_limits<double>::infinity();
  auto const refused = [](HandOver const &handOver) { return planet::checkHandOver(handOver).value_or(""); };
  CHECK(refused(HandOver{10.0, 20.0, 2.0}).empty());
  CHECK(refused(HandOver{0.0, 1.0, 0.0}).empty());
  CHECK(refused(HandOver{10.0, 20.0, 64.0}).empty());
  CHECK(refused(HandOver{-0.5, 20.0, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{20.0, 20.0, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{30.0, 20.0, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{nan, 20.0, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{10.0, nan, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{10.0, inf, 2.0}).find("inner < outer") != std::string::npos);
  CHECK(refused(HandOver{10.0, 20.0, -0.5}).find("drop") != std::string::npos);
  CHECK(refused(HandOver{10.0, 20.0, 64.5}).find("drop") != std::string::npos);
  CHECK(refused(HandOver{10.0, 20.0, nan}).find("drop") != std::string::npos);
  CHECK(refused(HandOver{10.0, 20.0, inf}).find("drop") != std::string::npos);
}
