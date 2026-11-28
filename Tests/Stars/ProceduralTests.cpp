#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include <doctest/doctest.h>

#include "Assert/Assert.hpp"
#include "Math/Hash.hpp"
#include "Serialization/Convert.hpp"
#include "Stars/Procedural.hpp"

// A made sky (Docs/adr/021-stars-and-the-night-sky.md, section A): the same numbers give the same stars, the counts by magnitude follow the slope, a band gathers stars along a great
// circle, and every number outside its range is refused in a sentence that names it.

namespace {

using stars::Catalogue;
using stars::ProceduralSky;

bool says(std::optional<std::string> const &problem, char const *word) { return problem.has_value() && problem->find(word) != std::string::npos; }

std::uint64_t hashOf(Catalogue const &catalogue) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(catalogue.stars.size()));
  for (stars::Star const &star : catalogue.stars) {
    hasher.addFloat(star.direction.x);
    hasher.addFloat(star.direction.y);
    hasher.addFloat(star.direction.z);
    hasher.addFloat(star.magnitude);
    hasher.addFloat(star.colourIndex);
  }
  return hasher.digest();
}

ProceduralSky sky(std::uint32_t count) {
  ProceduralSky made;
  made.count = count;
  return made;
}

int failuresSeen = 0;

} // namespace

TEST_CASE("sky_the_defaults_are_accepted_and_each_number_outside_its_range_is_refused_in_a_sentence_that_names_it") {
  CHECK(!stars::checkProceduralSky(ProceduralSky{}).has_value());
  // The defaults and the format's bound, pinned: a scene file that leaves a number out gets these, and a cooked catalogue is refused over the bound.
  CHECK(ProceduralSky{}.count == 30000);
  CHECK(stars::maxStars == 4'000'000u);
  CHECK(ProceduralSky{} == ProceduralSky{});
  CHECK_FALSE(ProceduralSky{} == sky(5));
  constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  constexpr float inf = std::numeric_limits<float>::infinity();

  ProceduralSky s;
  s.count = stars::maxStars + 1;
  CHECK(says(stars::checkProceduralSky(s), "count"));
  s = {};
  s.count = stars::maxStars;
  CHECK(!stars::checkProceduralSky(s).has_value());
  for (float bad : {nan, inf, -9.0f}) {
    s = {};
    s.brightest = bad;
    CHECK(says(stars::checkProceduralSky(s), "magnitudes"));
  }
  for (float bad : {nan, inf, 25.0f}) {
    s = {};
    s.faintest = bad;
    CHECK(says(stars::checkProceduralSky(s), "magnitudes"));
  }
  // The ends of the range are themselves allowed.
  s = {};
  s.brightest = stars::minMagnitude;
  s.faintest = stars::maxMagnitude;
  CHECK(!stars::checkProceduralSky(s).has_value());
  s = {};
  s.brightest = 3.0f;
  s.faintest = 3.0f;
  CHECK(says(stars::checkProceduralSky(s), "brightest"));
  s.faintest = 2.0f;
  CHECK(says(stars::checkProceduralSky(s), "brightest"));
  for (float bad : {nan, 0.09f, 1.01f, -1.0f}) {
    s = {};
    s.slope = bad;
    CHECK(says(stars::checkProceduralSky(s), "slope"));
  }
  s = {};
  s.slope = 0.1f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  s.slope = 1.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  for (float bad : {nan, -0.01f, 1.01f}) {
    s = {};
    s.band = bad;
    CHECK(says(stars::checkProceduralSky(s), "band is"));
  }
  s = {};
  s.band = 0.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  s.band = 1.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  for (glm::vec3 pole : {glm::vec3(0.0f), glm::vec3(nan, 0.0f, 1.0f), glm::vec3(0.0f, inf, 1.0f), glm::vec3(0.0f, 0.0f, nan)}) {
    s = {};
    s.bandPole = pole;
    CHECK(says(stars::checkProceduralSky(s), "pole"));
  }
  for (float bad : {nan, 0.99f, 60.1f}) {
    s = {};
    s.bandWidth = bad;
    CHECK(says(stars::checkProceduralSky(s), "width"));
  }
  s = {};
  s.bandWidth = 1.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  s.bandWidth = 60.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
  s = {};
  s.colourMean = nan;
  CHECK(says(stars::checkProceduralSky(s), "colours"));
  s = {};
  s.colourSpread = -0.1f;
  CHECK(says(stars::checkProceduralSky(s), "colours"));
  s.colourSpread = 2.1f;
  CHECK(says(stars::checkProceduralSky(s), "colours"));
  s.colourSpread = nan;
  CHECK(says(stars::checkProceduralSky(s), "colours"));
  s = {};
  s.colourSpread = 0.0f;
  CHECK(!stars::checkProceduralSky(s).has_value());
}

TEST_CASE("sky_the_same_numbers_give_the_same_stars_and_a_seed_changes_them") {
  Catalogue const a = stars::generateSky(sky(5000));
  Catalogue const b = stars::generateSky(sky(5000));
  CHECK(a.stars == b.stars);
  ProceduralSky other = sky(5000);
  other.seed = 2;
  Catalogue const c = stars::generateSky(other);
  CHECK(c.stars.size() == a.stars.size());
  CHECK(c.stars != a.stars);
  // Another value of any number changes the sky.
  ProceduralSky band = sky(5000);
  band.band = 0.2f;
  CHECK(stars::generateSky(band).stars != a.stars);
}

TEST_CASE("sky_a_made_sky_is_sorted_has_the_count_asked_for_and_every_value_in_range") {
  ProceduralSky const made = sky(20000);
  Catalogue const catalogue = stars::generateSky(made);
  REQUIRE(catalogue.stars.size() == 20000);
  CHECK(stars::isSorted(catalogue));
  for (stars::Star const &star : catalogue.stars) {
    double const length2 = static_cast<double>(star.direction.x) * star.direction.x + static_cast<double>(star.direction.y) * star.direction.y +
                           static_cast<double>(star.direction.z) * star.direction.z;
    CHECK(std::abs(length2 - 1.0) < 1.0e-6);
    CHECK(star.magnitude >= made.brightest);
    CHECK(star.magnitude <= made.faintest);
    CHECK(star.colourIndex >= -0.3f);
    CHECK(star.colourIndex <= 2.0f);
  }
  CHECK(stars::generateSky(sky(0)).stars.empty());
  CHECK(stars::generateSky(sky(1)).stars.size() == 1);
}

TEST_CASE("sky_the_counts_by_magnitude_grow_by_ten_to_the_slope_a_magnitude") {
  ProceduralSky made = sky(300000);
  Catalogue const catalogue = stars::generateSky(made);
  // The cumulative count is proportional to 10^(slope m) - 10^(slope brightest).
  auto const expected = [&](double m) { return std::pow(10.0, made.slope * m) - std::pow(10.0, made.slope * made.brightest); };
  double const total = expected(made.faintest);
  for (double m : {3.0, 5.0, 6.5, 7.5}) {
    double const have = static_cast<double>(stars::countBrighterThan(catalogue, static_cast<float>(m)));
    double const want = static_cast<double>(made.count) * expected(m) / total;
    // A count is a sum of draws: five standard deviations of it, and never under 3%.
    CHECK(have == doctest::Approx(want).epsilon(std::max(0.03, 5.0 / std::sqrt(want))));
  }
  // Another slope: steeper gives a larger share of faint stars.
  made.slope = 0.7f;
  Catalogue const steep = stars::generateSky(made);
  CHECK(stars::countBrighterThan(steep, 3.0f) < stars::countBrighterThan(catalogue, 3.0f));
  double const wantSteep = static_cast<double>(made.count) * (std::pow(10.0, 0.7 * 5.0) - std::pow(10.0, 0.7 * made.brightest)) / (std::pow(10.0, 0.7 * made.faintest) - std::pow(10.0, 0.7 * made.brightest));
  CHECK(static_cast<double>(stars::countBrighterThan(steep, 5.0f)) == doctest::Approx(wantSteep).epsilon(0.03));
}

TEST_CASE("sky_a_full_band_keeps_the_stars_near_a_great_circle_and_no_band_spreads_them_over_the_sphere") {
  ProceduralSky made = sky(40000);
  made.band = 1.0f;
  made.bandPole = {0.0f, 0.0f, 3.0f}; // not a unit vector: it is normalised
  made.bandWidth = 5.0f;
  Catalogue const banded = stars::generateSky(made);
  double within = 0.0;
  for (stars::Star const &star : banded.stars) {
    // 10 degrees is two standard deviations: |z| = sin(latitude) below 0.1736.
    if (std::abs(star.direction.z) < 0.1737f) {
      within += 1.0;
    }
  }
  CHECK(within / static_cast<double>(banded.stars.size()) == doctest::Approx(0.9545).epsilon(0.01));

  made.band = 0.0f;
  Catalogue const spread = stars::generateSky(made);
  double meanZ = 0.0;
  double meanAbsZ = 0.0;
  double meanX = 0.0;
  for (stars::Star const &star : spread.stars) {
    meanZ += star.direction.z;
    meanAbsZ += std::abs(star.direction.z);
    meanX += star.direction.x;
  }
  double const n = static_cast<double>(spread.stars.size());
  CHECK(std::abs(meanZ / n) < 0.02);
  CHECK(std::abs(meanX / n) < 0.02);
  // The mean of |z| over a sphere is 1/2.
  CHECK(meanAbsZ / n == doctest::Approx(0.5).epsilon(0.02));

  // A half band: about half of the stars are inside the 2-sigma strip, the rest are spread (a strip of 20 degrees holds 17% of a sphere).
  made.band = 0.5f;
  Catalogue const half = stars::generateSky(made);
  double inStrip = 0.0;
  for (stars::Star const &star : half.stars) {
    if (std::abs(star.direction.z) < 0.1737f) {
      inStrip += 1.0;
    }
  }
  double const expected = 0.5 * 0.9545 + 0.5 * 0.1737;
  CHECK(inStrip / static_cast<double>(half.stars.size()) == doctest::Approx(expected).epsilon(0.02));
}

TEST_CASE("sky_the_band_follows_its_pole_wherever_it_points") {
  for (glm::vec3 pole : {glm::vec3(1.0f, 0.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(-0.8676f, -0.1984f, 0.4560f), glm::vec3(1.0f, 1.0f, 1.0f), glm::vec3(0.0f, 0.0f, -1.0f)}) {
    ProceduralSky made = sky(20000);
    made.band = 1.0f;
    made.bandPole = pole;
    made.bandWidth = 4.0f;
    Catalogue const catalogue = stars::generateSky(made);
    glm::vec3 const unit = glm::normalize(pole);
    double within = 0.0;
    for (stars::Star const &star : catalogue.stars) {
      if (std::abs(glm::dot(star.direction, unit)) < 0.1393f) { // sin(8 degrees), two sigma
        within += 1.0;
      }
    }
    CHECK(within / static_cast<double>(catalogue.stars.size()) == doctest::Approx(0.9545).epsilon(0.01));
  }
}

TEST_CASE("sky_the_colours_have_the_mean_and_the_spread_asked_for") {
  ProceduralSky made = sky(60000);
  made.colourMean = 0.8f;
  made.colourSpread = 0.2f;
  Catalogue const catalogue = stars::generateSky(made);
  double mean = 0.0;
  for (stars::Star const &star : catalogue.stars) {
    mean += star.colourIndex;
  }
  mean /= static_cast<double>(catalogue.stars.size());
  double variance = 0.0;
  for (stars::Star const &star : catalogue.stars) {
    variance += (star.colourIndex - mean) * (star.colourIndex - mean);
  }
  variance /= static_cast<double>(catalogue.stars.size());
  CHECK(mean == doctest::Approx(0.8).epsilon(0.01));
  CHECK(std::sqrt(variance) == doctest::Approx(0.2).epsilon(0.02));

  // A spread of zero is one colour; a wide spread is cut at the ends of the range.
  made.colourSpread = 0.0f;
  for (stars::Star const &star : stars::generateSky(made).stars) {
    CHECK(star.colourIndex == 0.8f);
  }
  made.colourSpread = 2.0f;
  float lowest = 10.0f;
  float highest = -10.0f;
  for (stars::Star const &star : stars::generateSky(made).stars) {
    lowest = std::min(lowest, star.colourIndex);
    highest = std::max(highest, star.colourIndex);
  }
  CHECK(lowest == -0.3f);
  CHECK(highest == 2.0f);
}

TEST_CASE("sky_a_sky_that_was_not_checked_is_empty_and_the_check_says_so") {
  failuresSeen = 0;
  assertion::ScopedHandler const handler(+[](assertion::Failure const &) { ++failuresSeen; });
  ProceduralSky bad = sky(100);
  bad.slope = 5.0f;
  CHECK(stars::generateSky(bad).stars.empty());
  // The refusal is a failed check, not a silent empty sky: the handler heard of it once.
  CHECK(failuresSeen == 1);
  CHECK(!stars::generateSky(sky(100)).stars.empty());
  CHECK(failuresSeen == 1);
}

TEST_CASE("sky_a_band_is_built_from_the_axis_its_pole_is_least_along_and_the_stars_for_each_are_pinned") {
  // The band's frame takes the world axis the pole lies least along as its helper, so a pole with its smallest component on x, on y and on z each takes another branch: three goldens of this
  // code's own output (the band is a distribution, so the invariants of the other tests hold for any helper axis; only the bits tell which one was taken).
  struct Pole {
    glm::vec3 pole;
    std::uint64_t hash;
  };
  for (Pole const &pinned : {Pole{{0.1f, 0.5f, 0.9f}, 0x97f0148b74ce43c9ull}, Pole{{0.5f, 0.1f, 0.9f}, 0x346e352b7c4ae139ull}, Pole{{0.5f, 0.9f, 0.1f}, 0x8d603e73d4d5649full},
                              // Ties: the helper axis is the first of x, y, z that the pole is least along, so equal components take the earlier one.
                              Pole{{1.0f, 1.0f, 1.0f}, 0x5754690fa7a140b3ull}, Pole{{1.0f, 2.0f, 1.0f}, 0x834bac6c38d0d44cull}, Pole{{0.9f, 0.5f, 0.5f}, 0x9d0974505303efa1ull}}) {
    ProceduralSky made = sky(2000);
    made.bandPole = pinned.pole;
    CHECK(hashOf(stars::generateSky(made)) == pinned.hash);
  }
}

TEST_CASE("sky_a_sky_of_a_range_of_a_few_float_steps_keeps_every_star_inside_it") {
  // exp2 and log2 in float do not give the magnitude back to the last bit: at a slope of 1 and a brightest magnitude of 2.65 the round trip is 2.64999986, a float step under it. A star
  // drawn so near the bright end that its cumulative count is the end's own is that magnitude, unless the clamp holds it; in a range 12 float steps wide about one star in 200 is.
  ProceduralSky narrow = sky(4000);
  narrow.slope = 1.0f;
  narrow.brightest = 2.65f;
  narrow.faintest = 2.65f + 3.0e-6f;
  REQUIRE(narrow.brightest < narrow.faintest);
  Catalogue const catalogue = stars::generateSky(narrow);
  REQUIRE(catalogue.stars.size() == 4000);
  bool atBottom = false;
  for (stars::Star const &star : catalogue.stars) {
    CHECK(star.magnitude >= narrow.brightest);
    CHECK(star.magnitude <= narrow.faintest);
    atBottom = atBottom || star.magnitude == narrow.brightest;
  }
  CHECK(atBottom);
}

TEST_CASE("sky_the_stars_of_the_default_sky_are_pinned") {
  // A golden of this code's own output (not a proof): it changes only with a stated reason. The same on every machine and at every optimisation setting.
  Catalogue const catalogue = stars::generateSky(sky(2000));
  CHECK(hashOf(catalogue) == 0xf69cdeb08822324aull);
  CHECK(catalogue.stars.front().magnitude < 2.0f);
}
