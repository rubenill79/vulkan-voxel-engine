#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

#include <doctest/doctest.h>

#include "Planet/Mapping.hpp"
#include "Planet/Planet.hpp"

// What a planet's numbers must be (Docs/adr/015-far-terrain-on-a-sphere.md, decision 9): `checkShape` refuses every number outside its range in a sentence that names it, and accepts the
// edge of each range; everything else in the planet folder asserts that a shape passed it. Found by the mutation pass: nothing here was tried at the edges.

namespace {

planet::Shape valid() {
  planet::Shape shape;
  shape.radius = 6371000.0;
  shape.seaLevel = 0.0;
  shape.hasSea = true;
  shape.lowestHeight = -9000.0;
  shape.highestHeight = 9000.0;
  shape.steepestSlope = 0.5;
  shape.cells = 64;
  shape.finestLevel = 18;
  return shape;
}

bool says(std::optional<std::string> const &problem, char const *word) { return problem.has_value() && problem->find(word) != std::string::npos; }

} // namespace

TEST_CASE("planet_a_shape_is_accepted_at_the_edge_of_every_number_and_refused_one_step_past_it") {
  double const nan = std::numeric_limits<double>::quiet_NaN();
  double const inf = std::numeric_limits<double>::infinity();
  CHECK(!planet::checkShape(valid()).has_value());

  // The radius: above 0, at most 1e9, finite.
  planet::Shape shape = valid();
  for (double const radius : {0.0, -1.0, 1.0000001e9, nan, inf, -inf}) {
    shape = valid();
    shape.radius = radius;
    CHECK_MESSAGE(says(planet::checkShape(shape), "radius"), "radius ", radius);
  }
  for (double const radius : {1.0e9, 1.0e4, 1.0}) {
    shape = valid();
    shape.radius = radius;
    shape.lowestHeight = -0.5 * radius < -9000.0 ? -9000.0 : -0.5 * radius;
    shape.highestHeight = 9000.0;
    shape.seaLevel = 0.0;
    CHECK_MESSAGE(!planet::checkShape(shape).has_value(), "radius ", radius, ": ", planet::checkShape(shape).value_or(""));
  }
  // A radius of 0 beside a range that is all above it: only the radius check can refuse it (the check that the lowest height stays above the centre cannot, with this range).
  shape = valid();
  shape.radius = 0.0;
  shape.lowestHeight = 10.0;
  shape.highestHeight = 100.0;
  shape.seaLevel = 50.0;
  CHECK(says(planet::checkShape(shape), "radius"));

  // The range: the lowest strictly below the highest, both finite.
  shape = valid();
  shape.lowestHeight = 100.0;
  shape.highestHeight = 100.0;
  shape.seaLevel = 100.0;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape.lowestHeight = 200.0;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape = valid();
  shape.lowestHeight = nan;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape = valid();
  shape.highestHeight = nan;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape = valid();
  shape.highestHeight = inf;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape = valid();
  shape.lowestHeight = -inf;
  CHECK(says(planet::checkShape(shape), "lowest height"));
  shape = valid();
  shape.lowestHeight = 8999.0;
  shape.seaLevel = 8999.5;
  CHECK(!planet::checkShape(shape).has_value()); // a range of one metre is a range

  // The lowest height may not reach the centre.
  shape = valid();
  shape.lowestHeight = -shape.radius;
  shape.seaLevel = 0.0;
  CHECK(says(planet::checkShape(shape), "centre"));
  shape.lowestHeight = -shape.radius + 1.0;
  CHECK(!planet::checkShape(shape).has_value());

  // The sea: inside the range, the edges included, and not looked at when there is none.
  shape = valid();
  shape.seaLevel = shape.lowestHeight;
  CHECK(!planet::checkShape(shape).has_value());
  shape.seaLevel = shape.highestHeight;
  CHECK(!planet::checkShape(shape).has_value());
  shape.seaLevel = shape.lowestHeight - 0.5;
  CHECK(says(planet::checkShape(shape), "sea level"));
  shape.seaLevel = shape.highestHeight + 0.5;
  CHECK(says(planet::checkShape(shape), "sea level"));
  shape.seaLevel = nan;
  CHECK(says(planet::checkShape(shape), "sea level"));
  shape.hasSea = false;
  CHECK(!planet::checkShape(shape).has_value());
  shape.seaLevel = 1.0e30;
  CHECK(!planet::checkShape(shape).has_value());

  // The slope: above 0, at most 100, finite.
  for (double const slope : {0.0, -0.5, 100.0001, nan, inf}) {
    shape = valid();
    shape.steepestSlope = slope;
    CHECK_MESSAGE(says(planet::checkShape(shape), "slope"), "slope ", slope);
  }
  for (double const slope : {100.0, 1.0e-9, 0.15}) {
    shape = valid();
    shape.steepestSlope = slope;
    CHECK_MESSAGE(!planet::checkShape(shape).has_value(), "slope ", slope);
  }

  // The cells: a power of two from the smallest to the largest.
  for (std::uint32_t const cells : {0u, 1u, 3u, 48u, 65u, 2048u, 4096u}) {
    shape = valid();
    shape.cells = cells;
    CHECK_MESSAGE(says(planet::checkShape(shape), "cells"), "cells ", cells);
  }
  for (std::uint32_t cells = planet::minCells; cells <= planet::maxCells; cells *= 2) {
    shape = valid();
    shape.cells = cells;
    CHECK_MESSAGE(!planet::checkShape(shape).has_value(), "cells ", cells);
  }

  // The finest level: up to the deepest a key can have.
  shape = valid();
  shape.finestLevel = planet::maxLevel;
  CHECK(!planet::checkShape(shape).has_value());
  shape.finestLevel = planet::maxLevel + 1;
  CHECK(says(planet::checkShape(shape), "finest level"));
  shape.finestLevel = 0;
  CHECK(!planet::checkShape(shape).has_value());
}

// A range that is one float wide (two doubles that round to the same float) has no ramp: the position is 0, and never the 0 / 0 that a `>=` on the range would let through.
TEST_CASE("planet_the_ramp_position_of_a_range_one_float_wide_is_zero_and_never_not_a_number") {
  planet::Shape shape;
  shape.lowestHeight = 1000.0;
  shape.highestHeight = 1000.0000001;
  REQUIRE(static_cast<float>(shape.lowestHeight) == static_cast<float>(shape.highestHeight));
  CHECK(planet::rampPosition(shape, 1000.0f) == 0.0f);
  CHECK(planet::rampPosition(shape, 5000.0f) == 0.0f);
  // And a range with width is the position of the height in it, clamped to the ends.
  shape.lowestHeight = -100.0;
  shape.highestHeight = 300.0;
  CHECK(planet::rampPosition(shape, -100.0f) == 0.0f);
  CHECK(planet::rampPosition(shape, 100.0f) == 0.5f);
  CHECK(planet::rampPosition(shape, 300.0f) == 1.0f);
  CHECK(planet::rampPosition(shape, -1.0e6f) == 0.0f);
  CHECK(planet::rampPosition(shape, 1.0e6f) == 1.0f);
}

// The defaults a scene entry starts from are the ADR's: a cell of 0.60 m at level 18 on an Earth with 64 cells to a tile.
TEST_CASE("planet_a_shape_starts_with_the_adrs_finest_level_and_cells") {
  planet::Shape const shape;
  CHECK(shape.finestLevel == 18);
  CHECK(shape.cells == 64);
  CHECK(!planet::checkShape(shape).has_value());
}
