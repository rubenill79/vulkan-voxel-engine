// What a sphere takes of a star's light (Docs/adr/028-eclipses.md, section A): the overlap of two disks against its limits and against a count over the star's disk, what is visible past spheres
// in the numbers of the Moon and the Earth, the test that says what can shadow a ball (it never misses), the average over a body's lit disk and over a circle around a point.

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <span>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>

#include "Math/Random.hpp"
#include "Stars/Eclipse.hpp"

using stars::Ball;

namespace {

constexpr double pi = std::numbers::pi;

constexpr double sunRadius = 6.957e8;
constexpr double astronomicalUnit = 1.495978707e11;
constexpr double moonRadius = 1.7374e6;

/** The covered fraction counted over the star's disk: rings of the disk, and of each ring the share of its turn that lies in the occluder's disk (exact for each ring). */
double counted(double r, double big, double d, int rings = 20000) {
  double inside = 0.0;
  double total = 0.0;
  for (int i = 0; i < rings; ++i) {
    double const from = r * (i + 0.5) / rings;
    double const product = 2.0 * from * d;
    double share = 0.0;
    if (!(product > 0.0)) {
      share = std::abs(from - d) < big ? 1.0 : 0.0;
    } else {
      double const cosine = (from * from + d * d - big * big) / product;
      share = cosine >= 1.0 ? 0.0 : cosine <= -1.0 ? 1.0 : std::acos(cosine) / pi;
    }
    inside += from * share;
    total += from;
  }
  return inside / total;
}

} // namespace

TEST_CASE("a_disk_covers_nothing_when_it_misses_all_when_it_holds_the_star_and_its_area_when_it_lies_within_it") {
  CHECK(stars::coveredFraction(0.005, 0.004, 0.0091) == 0.0);
  CHECK(stars::coveredFraction(0.005, 0.004, 0.005 + 0.004) == 0.0);
  CHECK(stars::coveredFraction(0.005, 0.004, 0.00899999) > 0.0);
  CHECK(stars::coveredFraction(0.005, 0.007, 0.0) == 1.0);
  CHECK(stars::coveredFraction(0.005, 0.007, 0.002) == 1.0);
  CHECK(stars::coveredFraction(0.005, 0.007, 0.0020001) < 1.0);
  CHECK(stars::coveredFraction(0.005, 0.005, 0.0) == 1.0);
  CHECK(stars::coveredFraction(0.005, 0.004, 0.0) == doctest::Approx(0.64).epsilon(1e-12));
  CHECK(stars::coveredFraction(0.005, 0.004, 0.001) == doctest::Approx(0.64).epsilon(1e-12));
  CHECK(stars::coveredFraction(0.005, 0.0, 0.001) == 0.0);
  CHECK(stars::coveredFraction(0.005, 0.0, 0.0) == 0.0);
  // A star of no size is behind the disk or it is not.
  CHECK(stars::coveredFraction(0.0, 0.01, 0.005) == 1.0);
  CHECK(stars::coveredFraction(0.0, 0.01, 0.02) == 0.0);
  // The lens joins the limits: no step at either end.
  CHECK(stars::coveredFraction(0.005, 0.004, 0.009 - 1e-9) < 1e-6);
  CHECK(stars::coveredFraction(0.005, 0.004, 0.001 + 1e-9) == doctest::Approx(0.64).epsilon(1e-6));
  CHECK(stars::coveredFraction(0.005, 0.007, 0.002 + 1e-9) == doctest::Approx(1.0).epsilon(1e-6));
}

TEST_CASE("the_lens_of_two_disks_is_the_one_counted_over_the_star") {
  struct Case {
    double r;
    double big;
  };
  for (Case const c : {Case{0.00465, 0.00460}, Case{0.00465, 0.00487}, Case{0.00465, 0.00465}, Case{0.00465, 0.0166}, Case{0.00465, 0.1745}, Case{0.00465, 1.22}, Case{0.0436, 0.349},
                       Case{0.01, 0.003}, Case{0.3, 0.5}, Case{0.5, 0.2}}) {
    CAPTURE(c.r);
    CAPTURE(c.big);
    double const low = std::abs(c.big - c.r);
    double const high = c.big + c.r;
    double previous = 2.0;
    for (int j = 1; j < 24; ++j) {
      double const d = low + (high - low) * j / 24.0;
      double const covered = stars::coveredFraction(c.r, c.big, d);
      CAPTURE(d);
      CHECK(covered == doctest::Approx(counted(c.r, c.big, d)).epsilon(1e-9).scale(1.0 + 1e4));
      CHECK(std::abs(covered - counted(c.r, c.big, d)) < 2e-4);
      CHECK(covered < previous);
      previous = covered;
    }
  }
  // Two equal disks whose half angle is just under 0.3, where the segments come from their series: twice the segment, written out, to a part in 10^8.
  double const angle = 0.299;
  CHECK(stars::coveredFraction(1.0, 1.0, 2.0 * std::cos(angle)) == doctest::Approx(2.0 * (angle - std::sin(angle) * std::cos(angle)) / pi).epsilon(1e-8).scale(0.0));
  // Behind a straight edge, to the curvature of a disk a thousand times wider: the edge through the star's middle covers just under half.
  double const edge = stars::coveredFraction(0.001, 1.0, 1.0);
  CHECK(edge < 0.5);
  CHECK(edge > 0.4997);
  // Half a radius inside the edge: the segment of the disk beyond the chord, (theta - sin theta cos theta) / pi with cos theta = -1/2.
  double const inside = stars::coveredFraction(0.001, 1.0, 1.0 - 0.0005);
  CHECK(inside == doctest::Approx((2.0 * pi / 3.0 + std::sin(2.0 * pi / 3.0) * 0.5) / pi).epsilon(1e-3));
}

TEST_CASE("under_the_moon_the_star_is_gone_at_perigee_and_a_ring_at_apogee") {
  Ball const sun{{0.0, 0.0, astronomicalUnit}, sunRadius};
  glm::dvec3 const here(0.0);
  Ball const near{{0.0, 0.0, 3.633e8}, moonRadius};
  Ball const far{{0.0, 0.0, 4.055e8}, moonRadius};
  CHECK(stars::visibleFraction(here, sun, std::array{near}) == 0.0);
  double const r = std::asin(sunRadius / astronomicalUnit);
  double const small = std::asin(moonRadius / 4.055e8);
  CHECK(stars::visibleFraction(here, sun, std::array{far}) == doctest::Approx(1.0 - small * small / (r * r)).epsilon(1e-9));
  CHECK(stars::visibleFraction(here, sun, std::array{far}) == doctest::Approx(0.15).epsilon(0.1));
  // Nothing in the way, and what is behind the star or behind the observer.
  CHECK(stars::visibleFraction(here, sun, std::span<Ball const>()) == 1.0);
  CHECK(stars::visibleFraction(here, sun, std::array{Ball{{0.0, 0.0, 2.0 * astronomicalUnit}, 5.0 * sunRadius}}) == 1.0);
  CHECK(stars::visibleFraction(here, sun, std::array{Ball{{0.0, 0.0, -3.633e8}, moonRadius}}) == 1.0);
  CHECK(stars::visibleFraction(here, sun, std::array{Ball{{3.633e8, 0.0, 0.0}, moonRadius}}) == 1.0);
  // Off the line, the lens: to the side by the sum of the radii is the edge of the penumbra.
  double const nearAngle = std::asin(moonRadius / 3.633e8);
  double const edge = (r + nearAngle) * 3.633e8;
  CHECK(stars::visibleFraction({edge * 1.02, 0.0, 0.0}, sun, std::array{near}) == 1.0);
  CHECK(stars::visibleFraction({edge * 0.9, 0.0, 0.0}, sun, std::array{near}) < 1.0);
  CHECK(stars::visibleFraction({edge * 0.5, 0.0, 0.0}, sun, std::array{near}) == doctest::Approx(1.0 - stars::coveredFraction(r, nearAngle, std::atan(edge * 0.5 / 3.633e8))).epsilon(1e-3));
  // Two spheres each take their part of what the other left.
  Ball const left{{-4.0e8 * std::tan(0.006), 0.0, 4.0e8}, moonRadius};
  Ball const right{{4.0e8 * std::tan(0.006), 0.0, 4.0e8}, moonRadius};
  double const one = stars::visibleFraction(here, sun, std::array{left});
  double const other = stars::visibleFraction(here, sun, std::array{right});
  REQUIRE(one < 1.0);
  REQUIRE(one > 0.0);
  CHECK(stars::visibleFraction(here, sun, std::array{left, right}) == doctest::Approx(one * other).epsilon(1e-12));
  // From inside a sphere, the star on the outward side is gone: the sphere is half the sky wide.
  CHECK(stars::visibleFraction(here, sun, std::array{Ball{{0.0, 0.0, 1.0}, 10.0}}) == 0.0);
  // A star at the point itself is not covered by anything.
  CHECK(stars::visibleFraction(sun.centre, sun, std::array{near}) == 1.0);
  // Nor is a star by itself, listed among the spheres: only what is nearer than its middle can be in front of it.
  CHECK(stars::visibleFraction(here, sun, std::array{sun}) == 1.0);
}

TEST_CASE("the_test_of_what_can_shadow_a_ball_never_misses_and_says_no_to_what_is_far_off_the_line") {
  math::Stream random(0x8d1e, 1);
  auto const inBall = [&random](double radius) {
    while (true) {
      glm::dvec3 const p(2.0 * random.nextDouble() - 1.0, 2.0 * random.nextDouble() - 1.0, 2.0 * random.nextDouble() - 1.0);
      if (glm::dot(p, p) <= 1.0) {
        return p * radius;
      }
    }
  };
  int shadowed = 0;
  int refused = 0;
  for (int world = 0; world < 4000; ++world) {
    Ball const star{{0.0, 0.0, 1000.0}, 1.0 + 60.0 * random.nextDouble()};
    Ball const target{inBall(200.0), 40.0 * random.nextDouble() * random.nextDouble()};
    // Half of them near the line to the star, where a shadow is likely.
    glm::dvec3 const where = world % 2 == 0 ? target.centre + inBall(900.0) : target.centre + (star.centre - target.centre) * random.nextDouble() + inBall(90.0);
    Ball const occluder{where, 80.0 * random.nextDouble() * random.nextDouble()};
    bool const may = stars::mayEclipse(target, star, occluder);
    refused += may ? 0 : 1;
    for (int i = 0; i < 40; ++i) {
      glm::dvec3 const point = target.centre + inBall(target.radius);
      if (stars::visibleFraction(point, star, std::array{occluder}) < 1.0) {
        ++shadowed;
        CAPTURE(world);
        REQUIRE(may);
      }
    }
  }
  CHECK(shadowed > 500);
  CHECK(refused > 2000);
  // The Moon a quarter turn from the Sun shadows nothing of the Earth; on the line to it, it may.
  Ball const sun{{0.0, 0.0, astronomicalUnit}, sunRadius};
  Ball const earth{{0.0, 0.0, 0.0}, 6.371e6};
  CHECK_FALSE(stars::mayEclipse(earth, sun, Ball{{3.844e8, 0.0, 0.0}, moonRadius}));
  CHECK_FALSE(stars::mayEclipse(earth, sun, Ball{{0.0, 0.0, -3.844e8}, moonRadius}));
  CHECK(stars::mayEclipse(earth, sun, Ball{{0.0, 0.0, 3.844e8}, moonRadius}));
  // At 1.4 degrees off the line the penumbra still reaches the Earth, at 1.8 it does not.
  auto const moonAt = [](double degrees) { return Ball{{3.844e8 * std::sin(degrees * pi / 180.0), 0.0, 3.844e8 * std::cos(degrees * pi / 180.0)}, moonRadius}; };
  CHECK(stars::mayEclipse(earth, sun, moonAt(1.4)));
  CHECK_FALSE(stars::mayEclipse(earth, sun, moonAt(1.8)));
  // Overlapping balls, a ball inside the star's, and a sphere past the star.
  CHECK(stars::mayEclipse(earth, sun, Ball{{0.0, 6.0e6, 0.0}, 1.0}));
  glm::dvec3 const within = sun.centre + glm::dvec3(0.0, 0.0, -sunRadius * 0.5);
  CHECK(stars::mayEclipse(Ball{within, 1.0}, sun, Ball{within + glm::dvec3(0.0, 0.0, -1.0e8), moonRadius}));
  CHECK_FALSE(stars::mayEclipse(earth, sun, Ball{{0.0, 0.0, 2.0 * astronomicalUnit}, sunRadius * 3.0}));
  // A sphere farther from the ball's middle than the star is, but nearer than the star from one side of the ball, where it covers it.
  Ball const wide{{0.0, 0.0, 0.0}, 100.0};
  Ball const small{{0.0, 0.0, 1000.0}, 1.0};
  Ball const aside{{300.0, 0.0, 960.0}, 300.0};
  CHECK(stars::visibleFraction({100.0, 0.0, 0.0}, small, std::array{aside}) == 0.0);
  CHECK(stars::mayEclipse(wide, small, aside));
}

TEST_CASE("a_point_of_light_keeps_the_average_of_what_its_lit_disk_sees") {
  Ball const star{{0.0, 0.0, 1.0e11}, 5.0e8};
  Ball const body{{0.0, 0.0, 0.0}, 1.7e6};
  glm::dvec3 const full(0.0, 0.0, 5.0e10);
  CHECK(stars::litDiskVisible(body, full, star, std::span<Ball const>()) == 1.0);
  // A sphere wide enough to take the whole body into its umbra.
  CHECK(stars::litDiskVisible(body, full, star, std::array{Ball{{0.0, 0.0, 1.0e8}, 2.0e7}}) == 0.0);
  // A sphere that shades one half by a nearly straight edge through the body's middle: half the light, by the symmetry of the disk.
  Ball const half{{-1.0e9, 0.0, 1.0e7}, 1.0e9};
  CHECK(stars::litDiskVisible(body, full, star, std::array{half}, 4000) == doctest::Approx(0.5).epsilon(0.05));
  // A small shadow on the body: the average is near 1 and the 256 samples are within a part in a hundred of many.
  Ball const spot{{0.0, 0.0, 3.0e8}, 1.6e6};
  double const many = stars::litDiskVisible(body, full, star, std::array{spot}, 100000);
  CHECK(many < 0.9);
  CHECK(many > 0.2);
  CHECK(std::abs(stars::litDiskVisible(body, full, star, std::array{spot}) - many) < 0.01);
  // Seen from the side only the lit half counts: a shadow on the unlit side changes nothing there, and one seen from behind the body falls back to its middle.
  glm::dvec3 const side(5.0e10, 0.0, 0.0);
  double const fromSide = stars::litDiskVisible(body, side, star, std::array{spot}, 20000);
  CHECK(fromSide > many);
  CHECK(fromSide < 1.0);
  glm::dvec3 const behind(0.0, 0.0, -5.0e10);
  CHECK(stars::litDiskVisible(body, behind, star, std::array{spot}) == stars::visibleFraction(body.centre, star, std::array{spot}));
  CHECK(stars::litDiskVisible(body, body.centre, star, std::array{spot}) == stars::visibleFraction(body.centre, star, std::array{spot}));
  CHECK(stars::litDiskVisible(body, full, star, std::array{spot}, 0) == stars::visibleFraction(body.centre, star, std::array{spot}));
  // The sphere that shades one half shades the half toward -x: seen from +x the lit disk is all in the light, seen from -x all of it in shadow.
  CHECK(stars::litDiskVisible(body, side, star, std::array{half}) > 0.98);
  CHECK(stars::litDiskVisible(body, -side, star, std::array{half}) < 0.02);
  // The same spheres and observer moved together give the same average: only where they are to one another counts.
  glm::dvec3 const shift(1.0e9, -2.0e9, 4.0e10);
  auto const moved = [&shift](Ball ball) {
    ball.centre += shift;
    return ball;
  };
  CHECK(stars::litDiskVisible(moved(body), side + shift, moved(star), std::array{moved(spot)}, 20000) == doctest::Approx(fromSide).epsilon(1e-4));
  // The weights are Lambert's: a shadow on the middle of the disk, where the surface faces the star, takes more than its share of the area.
  Ball const middle{{0.0, 0.0, 1.0e7}, 8.5e5};
  CHECK(1.0 - stars::litDiskVisible(body, full, star, std::array{middle}, 40000) > 0.25 * 1.2);
}

TEST_CASE("the_surroundings_of_a_point_are_the_mean_on_a_circle_across_its_vertical") {
  Ball const sun{{0.0, 0.0, astronomicalUnit}, sunRadius};
  Ball const moon{{3.0e4, 0.0, 3.633e8}, moonRadius};
  std::array const occluders{moon};
  glm::dvec3 const here(0.0);
  glm::dvec3 const up(0.0, 0.0, 2.0);
  CHECK(stars::surroundingVisible(here, up, 0.0, sun, occluders) == stars::visibleFraction(here, sun, occluders));
  CHECK(stars::surroundingVisible(here, glm::dvec3(0.0), 2.0e5, sun, occluders) == stars::visibleFraction(here, sun, occluders));
  // The circle lies in the plane across `up`: every one of its points counted by hand, whatever the two axes across it are.
  double sum = 0.0;
  int const many = 720;
  for (int i = 0; i < many; ++i) {
    double const angle = 2.0 * pi * i / many;
    sum += stars::visibleFraction({2.2e5 * std::cos(angle), 2.2e5 * std::sin(angle), 0.0}, sun, occluders);
  }
  double const mean = sum / many;
  CHECK(stars::visibleFraction(here, sun, occluders) == 0.0);
  CHECK(mean > 0.01);
  CHECK(mean < 0.2);
  CHECK(stars::surroundingVisible(here, up, 2.2e5, sun, occluders) == doctest::Approx(mean).epsilon(0.1).scale(0.0));
  // Eight points, an eighth of a turn apart.
  double eight = 0.0;
  for (int i = 0; i < 8; ++i) {
    double const angle = pi * i / 4.0;
    eight += stars::visibleFraction({2.2e5 * std::cos(angle), 2.2e5 * std::sin(angle), 0.0}, sun, occluders);
  }
  CHECK(stars::surroundingVisible(here, up, 2.2e5, sun, occluders) == doctest::Approx(eight / 8.0).epsilon(1e-9).scale(0.0));
  glm::dvec3 const elsewhere(7.0e6, -3.0e6, 1.0e6);
  CHECK(stars::surroundingVisible(elsewhere, up, 2.2e5, Ball{sun.centre + elsewhere, sunRadius}, std::array{Ball{moon.centre + elsewhere, moonRadius}}) ==
        doctest::Approx(stars::surroundingVisible(here, up, 2.2e5, sun, occluders)).epsilon(1e-4));
  // A vertical along x puts the circle in the y-z plane: moving along z barely moves the shadow, so only the points off to y get out of it.
  double const turned = stars::surroundingVisible(here, {1.0, 0.0, 0.0}, 2.2e5, sun, occluders);
  CHECK(turned < mean);
  CHECK(turned > 0.0);
  // A vertical half way between z and x, with the Moon on the line: the circle keeps its radius in the tilted plane, against the same circle made by hand.
  Ball const onLine{{0.0, 0.0, 3.633e8}, moonRadius};
  double const half = std::sqrt(0.5);
  double tilted = 0.0;
  for (int i = 0; i < many; ++i) {
    double const around = 2.0 * pi * i / many;
    glm::dvec3 const at = glm::dvec3(0.0, 2.2e5, 0.0) * std::cos(around) + glm::dvec3(-half, 0.0, half) * (2.2e5 * std::sin(around));
    tilted += stars::visibleFraction(at, sun, std::array{onLine});
  }
  CHECK(stars::surroundingVisible(here, {3.0, 0.0, 3.0}, 2.2e5, sun, std::array{onLine}) == doctest::Approx(tilted / many).epsilon(0.05).scale(0.0));
}
