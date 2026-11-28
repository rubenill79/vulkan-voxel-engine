#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

#include <doctest/doctest.h>

#include "Math/Random.hpp"
#include "Stars/Catalogue.hpp"
#include "Stars/Photometry.hpp"

// The catalogue's types and order, the directions of a right ascension and a declination, and the photometry (Docs/adr/021-stars-and-the-night-sky.md, sections A and B).

namespace {

using stars::Catalogue;
using stars::Star;

Star star(float magnitude, glm::vec3 direction = {0.0f, 0.0f, 1.0f}, float colour = 0.65f) { return Star{direction, magnitude, colour}; }

double length(glm::vec3 const &v) { return std::sqrt(static_cast<double>(v.x) * v.x + static_cast<double>(v.y) * v.y + static_cast<double>(v.z) * v.z); }

} // namespace

TEST_CASE("stars_a_right_ascension_and_a_declination_are_the_equatorial_axes") {
  glm::vec3 const equinox = stars::directionOfEquatorial(0.0, 0.0);
  CHECK(equinox.x == doctest::Approx(1.0).epsilon(1.0e-7));
  CHECK(equinox.y == doctest::Approx(0.0).epsilon(1.0e-7));
  CHECK(equinox.z == doctest::Approx(0.0).epsilon(1.0e-7));
  glm::vec3 const sixHours = stars::directionOfEquatorial(6.0, 0.0);
  CHECK(sixHours.x == doctest::Approx(0.0).epsilon(1.0e-7));
  CHECK(sixHours.y == doctest::Approx(1.0).epsilon(1.0e-7));
  glm::vec3 const twelveHours = stars::directionOfEquatorial(12.0, 0.0);
  CHECK(twelveHours.x == doctest::Approx(-1.0).epsilon(1.0e-7));
  glm::vec3 const eighteenHours = stars::directionOfEquatorial(18.0, 0.0);
  CHECK(eighteenHours.y == doctest::Approx(-1.0).epsilon(1.0e-7));
  glm::vec3 const pole = stars::directionOfEquatorial(3.0, 90.0);
  CHECK(pole.z == doctest::Approx(1.0).epsilon(1.0e-7));
  CHECK(std::abs(pole.x) < 1.0e-6f);
  glm::vec3 const south = stars::directionOfEquatorial(3.0, -90.0);
  CHECK(south.z == doctest::Approx(-1.0).epsilon(1.0e-7));
  // 45 degrees of declination at 3 hours (45 degrees of right ascension).
  glm::vec3 const diagonal = stars::directionOfEquatorial(3.0, 45.0);
  CHECK(diagonal.x == doctest::Approx(0.5).epsilon(1.0e-6));
  CHECK(diagonal.y == doctest::Approx(0.5).epsilon(1.0e-6));
  CHECK(diagonal.z == doctest::Approx(std::sqrt(0.5)).epsilon(1.0e-6));
}

TEST_CASE("stars_the_radian_form_and_the_hour_and_degree_form_agree_and_every_direction_is_a_unit_vector") {
  math::Stream random(31, 7);
  for (int i = 0; i < 2000; ++i) {
    double const ra = random.nextDouble() * 24.0;
    double const dec = random.nextDouble() * 180.0 - 90.0;
    glm::vec3 const a = stars::directionOfEquatorial(ra, dec);
    glm::vec3 const b = stars::directionOfRadians(ra * (std::numbers::pi / 12.0), dec * (std::numbers::pi / 180.0));
    CHECK(a == b);
    CHECK(length(a) == doctest::Approx(1.0).epsilon(1.0e-6));
  }
}

TEST_CASE("stars_a_catalogue_is_ordered_brightest_first_and_ties_by_direction") {
  Catalogue catalogue;
  catalogue.stars = {star(5.0f), star(-1.0f, {0, 1, 0}), star(2.0f), star(-1.0f, {1, 0, 0}), star(-1.0f, {0, 0, 1}), star(12.5f)};
  CHECK(!stars::isSorted(catalogue));
  stars::sortCatalogue(catalogue);
  CHECK(stars::isSorted(catalogue));
  REQUIRE(catalogue.stars.size() == 6);
  CHECK(catalogue.stars[0].magnitude == -1.0f);
  CHECK(catalogue.stars[5].magnitude == 12.5f);
  // The three of equal magnitude are in the order of their direction's components (x, then y, then z).
  CHECK(catalogue.stars[0].direction == glm::vec3(0, 0, 1));
  CHECK(catalogue.stars[1].direction == glm::vec3(0, 1, 0));
  CHECK(catalogue.stars[2].direction == glm::vec3(1, 0, 0));
}

TEST_CASE("stars_the_order_is_strict_and_every_component_of_the_direction_decides_a_tie") {
  Star const a = star(1.0f, {0.5f, 0.5f, 0.5f});
  // Two equal stars: neither is first (a comparator that says yes both ways is not an order).
  CHECK_FALSE(stars::brighterFirst(a, a));
  // The same magnitude and the same other two components: the one that differs decides, for each of the three.
  for (int component = 0; component < 3; ++component) {
    glm::vec3 low(0.25f);
    glm::vec3 high(0.25f);
    high[component] = 0.75f;
    CHECK(stars::brighterFirst(star(1.0f, low), star(1.0f, high)));
    CHECK_FALSE(stars::brighterFirst(star(1.0f, high), star(1.0f, low)));
  }
  // Brightness before direction.
  CHECK(stars::brighterFirst(star(0.5f, {1, 0, 0}), star(1.0f, {0, 0, 1})));
  CHECK_FALSE(stars::brighterFirst(star(1.0f, {0, 0, 1}), star(0.5f, {1, 0, 0})));
}

TEST_CASE("stars_the_order_does_not_depend_on_the_order_the_stars_came_in") {
  math::Stream random(5, 1);
  Catalogue original;
  for (int i = 0; i < 500; ++i) {
    // Magnitudes from a few values so that there are many ties.
    float const magnitude = static_cast<float>(random.below(8u)) - 1.0f;
    original.stars.push_back(star(magnitude, {random.nextFloat() - 0.5f, random.nextFloat() - 0.5f, random.nextFloat() - 0.5f}));
  }
  Catalogue reference = original;
  stars::sortCatalogue(reference);
  CHECK(stars::isSorted(reference));
  std::mt19937 shuffler(1234);
  for (int round = 0; round < 5; ++round) {
    Catalogue shuffled = original;
    std::shuffle(shuffled.stars.begin(), shuffled.stars.end(), shuffler);
    stars::sortCatalogue(shuffled);
    CHECK(shuffled.stars == reference.stars);
  }
  // A sorted catalogue is not changed by sorting again.
  Catalogue again = reference;
  stars::sortCatalogue(again);
  CHECK(again.stars == reference.stars);
}

TEST_CASE("stars_negative_zero_is_ordered_before_zero_and_isSorted_notices_a_wrong_pair") {
  Catalogue catalogue;
  catalogue.stars = {star(1.0f, {0.0f, 0.0f, 1.0f}), star(1.0f, {-0.0f, 0.0f, 1.0f})};
  stars::sortCatalogue(catalogue);
  CHECK(std::signbit(catalogue.stars[0].direction.x));
  CHECK(stars::isSorted(catalogue));
  std::swap(catalogue.stars[0], catalogue.stars[1]);
  CHECK(!stars::isSorted(catalogue));
  Catalogue empty;
  CHECK(stars::isSorted(empty));
  Catalogue one;
  one.stars = {star(3.0f)};
  CHECK(stars::isSorted(one));
}

TEST_CASE("stars_the_stars_brighter_than_a_limit_are_a_prefix") {
  Catalogue catalogue;
  catalogue.stars = {star(-1.5f), star(0.0f), star(0.0f), star(3.0f), star(6.5f), star(6.5f), star(9.0f)};
  stars::sortCatalogue(catalogue);
  CHECK(stars::countBrighterThan(catalogue, -2.0f) == 0);
  CHECK(stars::countBrighterThan(catalogue, -1.5f) == 1);
  CHECK(stars::countBrighterThan(catalogue, 0.0f) == 3);
  CHECK(stars::countBrighterThan(catalogue, 5.0f) == 4);
  CHECK(stars::countBrighterThan(catalogue, 6.5f) == 6);
  CHECK(stars::countBrighterThan(catalogue, 100.0f) == 7);
  CHECK(stars::countBrighterThan(catalogue, std::numeric_limits<float>::quiet_NaN()) == 0);
  CHECK(stars::countBrighterThan(catalogue, std::numeric_limits<float>::infinity()) == 7);
  Catalogue empty;
  CHECK(stars::countBrighterThan(empty, 6.5f) == 0);
}

TEST_CASE("stars_a_magnitude_is_a_ratio_of_light_five_steps_for_a_hundred") {
  CHECK(stars::irradianceRatio(stars::sunMagnitude) == doctest::Approx(1.0).epsilon(1.0e-12));
  CHECK(stars::irradianceRatio(stars::sunMagnitude + 5.0) == doctest::Approx(0.01).epsilon(1.0e-12));
  CHECK(stars::irradianceRatio(stars::sunMagnitude + 10.0) == doctest::Approx(1.0e-4).epsilon(1.0e-12));
  // Sirius, -1.46, gives 7.7e-11 of the sun's light (the ADR's figure).
  CHECK(stars::irradianceRatio(-1.46) == doctest::Approx(7.7e-11).epsilon(0.01));
  // The faintest a naked eye sees, 6.5, is 100 times fainter than 1.5.
  CHECK(stars::irradianceRatio(1.5) / stars::irradianceRatio(6.5) == doctest::Approx(100.0).epsilon(1.0e-9));
  // The inverse.
  for (double m : {-26.74, -12.0, -1.46, 0.0, 6.5, 12.0, 24.0}) {
    CHECK(stars::magnitudeOfRatio(stars::irradianceRatio(m)) == doctest::Approx(m).epsilon(1.0e-9));
  }
}

TEST_CASE("stars_the_temperature_of_a_colour_index_is_the_published_fit") {
  // The sun's index, 0.65, is 5,780 K to within the fit's few tens of kelvin; Vega's 0.0 is about 9,600 K; Betelgeuse's 1.85 about 3,300 K.
  CHECK(stars::temperatureOfIndex(0.65) == doctest::Approx(5780.0).epsilon(0.01));
  CHECK(stars::temperatureOfIndex(0.0) == doctest::Approx(9600.0).epsilon(0.06));
  CHECK(stars::temperatureOfIndex(0.0) == doctest::Approx(4600.0 * (1.0 / 1.7 + 1.0 / 0.62)).epsilon(1.0e-12));
  CHECK(stars::temperatureOfIndex(1.85) == doctest::Approx(3300.0).epsilon(0.05));
  // Hotter as the index falls.
  double previous = std::numeric_limits<double>::infinity();
  for (double bv = -0.3; bv <= 2.0; bv += 0.1) {
    double const t = stars::temperatureOfIndex(bv);
    CHECK(t < previous);
    previous = t;
  }
}

TEST_CASE("stars_every_colour_has_a_luminance_of_one_and_goes_from_blue_to_red_with_the_index") {
  double previousRatio = std::numeric_limits<double>::infinity();
  for (float bv = -0.4f; bv <= 2.2f; bv += 0.05f) {
    glm::vec3 const colour = stars::colourOfIndex(bv);
    double const luminance = 0.2126 * colour.r + 0.7152 * colour.g + 0.0722 * colour.b;
    // To a few float steps: the colour is divided by its own luminance, which the matrix's four digits leave 5e-5 from one, so a division left out or turned into a product shows here.
    CHECK(luminance == doctest::Approx(1.0).epsilon(2.0e-6));
    // The fit's range keeps all three components well above zero, so nothing is clipped.
    CHECK(colour.r > 0.2f);
    CHECK(colour.g > 0.2f);
    CHECK(colour.b > 0.2f);
    // Red over blue rises with the index: a cooler star is redder.
    double const ratio = static_cast<double>(colour.r) / std::max(static_cast<double>(colour.b), 1.0e-6);
    if (bv > -0.4f) {
      CHECK(ratio >= previousRatio - 1.0e-9);
    }
    previousRatio = ratio;
  }
  glm::vec3 const blue = stars::colourOfIndex(-0.3f);
  glm::vec3 const sun = stars::colourOfIndex(0.65f);
  glm::vec3 const red = stars::colourOfIndex(1.8f);
  CHECK(blue.b > blue.r);
  CHECK(red.r > red.g);
  CHECK(red.g > red.b);
  CHECK(red.r > 2.0f * red.b);
  // The sun is nearly white.
  CHECK(sun.r == doctest::Approx(1.0).epsilon(0.15));
  CHECK(sun.g == doctest::Approx(1.0).epsilon(0.15));
  CHECK(sun.b == doctest::Approx(1.0).epsilon(0.15));
}

namespace {

/** The colour index whose temperature in the fit is `kelvin` (the fit falls as the index rises, so a bisection finds it). */
double indexOfTemperature(double kelvin) {
  double low = -0.3;
  double high = 2.3;
  for (int i = 0; i < 200; ++i) {
    double const middle = 0.5 * (low + high);
    (stars::temperatureOfIndex(middle) > kelvin ? low : high) = middle;
  }
  return 0.5 * (low + high);
}

} // namespace

TEST_CASE("stars_a_6504_kelvin_star_has_the_colour_of_the_published_blackbody_and_the_fit_does_not_jump_where_it_changes_range") {
  // CIE's Planckian locus at 6,504 K is at x = 0.3135, y = 0.3237 (D65's temperature, a little below its own white point). With Y = 1 that is X = 0.9685 and Z = 1.1217, and the sRGB matrix
  // gives (1.042, 0.984, 1.0355): worked by hand from the published chromaticity, not from the code, so a wrong sign in the matrix or in the fit shows against it.
  glm::vec3 const d65 = stars::colourOfIndex(static_cast<float>(indexOfTemperature(6504.0)));
  CHECK(d65.r == doctest::Approx(1.042).epsilon(3.0e-3));
  CHECK(d65.g == doctest::Approx(0.984).epsilon(3.0e-3));
  CHECK(d65.b == doctest::Approx(1.0355).epsilon(3.0e-3));

  // Kim et al.'s two ranges meet at 4,000 K with a step of 7e-5 in x: a colour on either side of it differs by well under a thousandth, and by a lot if a term of either range has the wrong sign.
  double const edge = indexOfTemperature(4000.0);
  glm::vec3 const hot = stars::colourOfIndex(static_cast<float>(edge - 1.0e-4));
  glm::vec3 const cool = stars::colourOfIndex(static_cast<float>(edge + 1.0e-4));
  for (int c = 0; c < 3; ++c) {
    CHECK(std::abs(hot[c] - cool[c]) < 2.0e-3);
  }
  // Away from it the colour moves smoothly: no component steps by more than 0.03 (its slope is at most 0.5 an index) in a hundredth of an index anywhere in the range.
  glm::vec3 previous = stars::colourOfIndex(-0.35f);
  for (int i = 1; i <= 275; ++i) {
    glm::vec3 const colour = stars::colourOfIndex(static_cast<float>(-0.35 + 0.01 * i));
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(colour[c] - previous[c]) < 0.03f);
    }
    previous = colour;
  }

  // The values of this code at five indices, pinned (the anchors above are the independent ones).
  struct Pinned {
    float bv;
    glm::vec3 colour;
  };
  for (Pinned const &pinned : {Pinned{-0.35f, {0.75468f, 0.99032f, 1.81828f}}, Pinned{0.0f, {0.86898f, 0.99450f, 1.44026f}}, Pinned{1.2f, {1.34029f, 0.93835f, 0.60866f}},
                               Pinned{1.8f, {1.60190f, 0.88402f, 0.37651f}}, Pinned{2.4f, {1.86873f, 0.82046f, 0.22039f}}}) {
    glm::vec3 const colour = stars::colourOfIndex(pinned.bv);
    for (int c = 0; c < 3; ++c) {
      CHECK(std::abs(colour[c] - pinned.colour[c]) < 2.0e-5f);
    }
  }
}

TEST_CASE("stars_a_colour_index_that_is_not_a_number_or_far_out_of_range_is_still_a_colour") {
  glm::vec3 const nan = stars::colourOfIndex(std::numeric_limits<float>::quiet_NaN());
  CHECK(nan == glm::vec3(1.0f));
  for (float bv : {-100.0f, -0.67f, -1.85f, 100.0f, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
    glm::vec3 const colour = stars::colourOfIndex(bv);
    CHECK(std::isfinite(colour.r));
    CHECK(std::isfinite(colour.g));
    CHECK(std::isfinite(colour.b));
    double const luminance = 0.2126 * colour.r + 0.7152 * colour.g + 0.0722 * colour.b;
    CHECK(luminance == doctest::Approx(1.0).epsilon(1.0e-4));
  }
  // Outside -0.35 to 2.4 the colour is the one at the edge.
  CHECK(stars::colourOfIndex(-5.0f) == stars::colourOfIndex(-9.0f));
  CHECK(stars::colourOfIndex(9.0f) == stars::colourOfIndex(50.0f));
  CHECK(stars::colourOfIndex(-5.0f).b == doctest::Approx(stars::colourOfIndex(-0.35f).b).epsilon(1.0e-5));
  CHECK(stars::colourOfIndex(9.0f).r == doctest::Approx(stars::colourOfIndex(2.4f).r).epsilon(1.0e-5));
}
