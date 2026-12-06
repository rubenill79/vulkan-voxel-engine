#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <string>

#include <doctest/doctest.h>

#include "Atmosphere/Atmosphere.hpp"
#include "Serialization/Convert.hpp"

// The atmosphere's model (Docs/adr/020-the-atmosphere.md, sections A to C): what its numbers must be, the profiles, the geometry of a ray in a shell, the mappings of the two tables and the
// reference integrators. The tests hold the code to closed forms where one exists (a zenith path through an exponential layer, the ozone tent's area, the phase functions' integrals, the
// tables' round trips) and to the integrator's own convergence everywhere else, and to the physics that does not depend on a number (a sunset is red, a path is the product of its parts).

namespace {

using atmosphere::AtmosphereDesc;
using atmosphere::Shell;

constexpr double earthRadius = 6371000.0;

Shell earthShell(AtmosphereDesc const &desc = {}) { return atmosphere::shellOf(desc, earthRadius); }

bool says(std::optional<std::string> const &problem, char const *word) { return problem.has_value() && problem->find(word) != std::string::npos; }

glm::dvec3 relativeDifference(glm::dvec3 const &a, glm::dvec3 const &b) { return glm::abs(a - b) / glm::max(glm::abs(b), glm::dvec3(1.0e-30)); }

double largest(glm::dvec3 const &v) { return std::max({v.x, v.y, v.z}); }

} // namespace

TEST_CASE("atmosphere_the_earths_description_is_accepted_and_every_number_outside_its_range_is_refused_in_a_sentence_that_names_it") {
  constexpr double nan = std::numeric_limits<double>::quiet_NaN();
  constexpr double inf = std::numeric_limits<double>::infinity();
  CHECK(!atmosphere::checkAtmosphere(atmosphere::earthAtmosphere(), earthRadius).has_value());
  CHECK(!atmosphere::checkAtmosphere(AtmosphereDesc{}, earthRadius).has_value());

  CHECK(says(atmosphere::checkAtmosphere({}, 0.0), "planet"));
  CHECK(says(atmosphere::checkAtmosphere({}, nan), "planet"));
  CHECK(says(atmosphere::checkAtmosphere({}, 2.0e9), "planet"));

  auto const with = [](auto change) {
    AtmosphereDesc desc;
    change(desc);
    return atmosphere::checkAtmosphere(desc, earthRadius);
  };
  // The height: from 1 metre to half the radius.
  CHECK(!with([](AtmosphereDesc &d) { d.height = 1.0; }).has_value());
  CHECK(!with([](AtmosphereDesc &d) { d.height = 0.5 * earthRadius; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.height = 0.99; }), "height"));
  CHECK(says(with([](AtmosphereDesc &d) { d.height = 0.5 * earthRadius + 1.0; }), "height"));
  CHECK(says(with([](AtmosphereDesc &d) { d.height = nan; }), "height"));
  // The scale heights: from 1 metre.
  CHECK(!with([](AtmosphereDesc &d) { d.rayleighScaleHeight = 1.0; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.rayleighScaleHeight = 0.5; }), "Rayleigh scale height"));
  CHECK(says(with([](AtmosphereDesc &d) { d.rayleighScaleHeight = inf; }), "Rayleigh scale height"));
  CHECK(!with([](AtmosphereDesc &d) { d.mieScaleHeight = 1.0; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.mieScaleHeight = 0.0; }), "Mie scale height"));
  // Each coefficient, in each channel: from 0 to 10,000.
  CHECK(!with([](AtmosphereDesc &d) { d.rayleighScattering = glm::dvec3(0.0, 1.0e4, 5.0); }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.rayleighScattering.x = -0.001; }), "Rayleigh scattering"));
  CHECK(says(with([](AtmosphereDesc &d) { d.rayleighScattering.y = 1.0e4 + 1.0; }), "Rayleigh scattering"));
  CHECK(says(with([](AtmosphereDesc &d) { d.rayleighScattering.z = nan; }), "Rayleigh scattering"));
  CHECK(says(with([](AtmosphereDesc &d) { d.mieScattering.z = -1.0; }), "Mie scattering"));
  CHECK(says(with([](AtmosphereDesc &d) { d.mieAbsorption.y = inf; }), "Mie absorption"));
  CHECK(says(with([](AtmosphereDesc &d) { d.ozoneAbsorption.x = -1.0; }), "ozone absorption"));
  // The anisotropy: the open interval's edge is 0.999.
  CHECK(!with([](AtmosphereDesc &d) { d.mieAnisotropy = 0.999; }).has_value());
  CHECK(!with([](AtmosphereDesc &d) { d.mieAnisotropy = -0.999; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.mieAnisotropy = 0.9991; }), "anisotropy"));
  CHECK(says(with([](AtmosphereDesc &d) { d.mieAnisotropy = -1.0; }), "anisotropy"));
  CHECK(says(with([](AtmosphereDesc &d) { d.mieAnisotropy = nan; }), "anisotropy"));
  // The ozone layer.
  CHECK(!with([](AtmosphereDesc &d) { d.ozoneCenter = 0.0; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.ozoneCenter = -1.0; }), "ozone layer is centred"));
  CHECK(!with([](AtmosphereDesc &d) { d.ozoneHalfWidth = 1.0; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.ozoneHalfWidth = 0.0; }), "ozone layer is"));
  // The albedo: 0 to 1 in each channel.
  CHECK(!with([](AtmosphereDesc &d) { d.groundAlbedo = glm::vec3(0.0f, 1.0f, 0.5f); }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.groundAlbedo.x = -0.01f; }), "albedo"));
  CHECK(says(with([](AtmosphereDesc &d) { d.groundAlbedo.y = 1.01f; }), "albedo"));
  CHECK(says(with([](AtmosphereDesc &d) { d.groundAlbedo.z = static_cast<float>(nan); }), "albedo"));
  // The sun: above 0 and at most half a radian.
  CHECK(!with([](AtmosphereDesc &d) { d.sunAngularRadius = 0.5; }).has_value());
  CHECK(says(with([](AtmosphereDesc &d) { d.sunAngularRadius = 0.0; }), "sun"));
  CHECK(says(with([](AtmosphereDesc &d) { d.sunAngularRadius = 0.5001; }), "sun"));
  CHECK(says(with([](AtmosphereDesc &d) { d.sunAngularRadius = nan; }), "sun"));
}

TEST_CASE("atmosphere_a_description_is_written_and_read_back_as_the_same_numbers_and_a_partial_file_keeps_the_defaults") {
  AtmosphereDesc desc;
  desc.height = 80000.0;
  desc.rayleighScattering = glm::dvec3(20.0, 10.0, 5.0);
  desc.mieAnisotropy = -0.25;
  desc.groundAlbedo = glm::vec3(0.1f, 0.2f, 0.4f);
  desc.sunAngularRadius = 0.01;
  auto const text = serialization::dumpJson(desc);
  REQUIRE(text.has_value());
  AtmosphereDesc back;
  auto const report = serialization::loadJson(*text, back);
  REQUIRE(report.has_value());
  CHECK(back.height == desc.height);
  CHECK(back.rayleighScattering == desc.rayleighScattering);
  CHECK(back.mieAnisotropy == desc.mieAnisotropy);
  CHECK(back.groundAlbedo == desc.groundAlbedo);
  CHECK(back.sunAngularRadius == desc.sunAngularRadius);
  CHECK(back.mieScaleHeight == AtmosphereDesc{}.mieScaleHeight);

  AtmosphereDesc partial;
  auto const patched = serialization::loadJson(R"({"height": 100000.0, "mieAnisotropy": 0.5})", partial);
  REQUIRE(patched.has_value());
  CHECK(partial.height == 100000.0);
  CHECK(partial.mieAnisotropy == 0.5);
  CHECK(partial.rayleighScattering == AtmosphereDesc{}.rayleighScattering);
  CHECK(partial.ozoneCenter == AtmosphereDesc{}.ozoneCenter);
}

TEST_CASE("atmosphere_the_profiles_fall_by_e_over_a_scale_height_and_the_ozone_is_a_tent_and_the_coefficients_are_per_metre") {
  AtmosphereDesc const desc;
  atmosphere::Densities const ground = atmosphere::densitiesAt(desc, 0.0);
  CHECK(ground.rayleigh == 1.0);
  CHECK(ground.mie == 1.0);
  CHECK(ground.ozone == 0.0);
  atmosphere::Densities const oneScale = atmosphere::densitiesAt(desc, 8000.0);
  CHECK(oneScale.rayleigh == doctest::Approx(std::exp(-1.0)).epsilon(1e-12));
  CHECK(oneScale.mie == doctest::Approx(std::exp(-8000.0 / 1200.0)).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 1200.0).mie == doctest::Approx(std::exp(-1.0)).epsilon(1e-12));
  // The tent: 0 at 10 km and at 40 km, 1 at 25 km, a half at 17.5 km and at 32.5 km, nothing outside.
  CHECK(atmosphere::densitiesAt(desc, 10000.0).ozone == doctest::Approx(0.0).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 25000.0).ozone == doctest::Approx(1.0).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 17500.0).ozone == doctest::Approx(0.5).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 32500.0).ozone == doctest::Approx(0.5).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 40000.0).ozone == doctest::Approx(0.0).epsilon(1e-12));
  CHECK(atmosphere::densitiesAt(desc, 5000.0).ozone == 0.0);
  CHECK(atmosphere::densitiesAt(desc, 50000.0).ozone == 0.0);
  // A height under the surface is the surface's.
  CHECK(atmosphere::densitiesAt(desc, -500.0).rayleigh == 1.0);
  CHECK(atmosphere::densitiesAt(desc, -500.0).mie == 1.0);

  // Per metre, from the per-megametre numbers: Rayleigh scatters, Mie scatters and absorbs, the ozone only absorbs.
  atmosphere::Scattering const s = atmosphere::scatteringAt(desc, 0.0);
  CHECK(s.rayleigh.x == doctest::Approx(5.802e-6).epsilon(1e-12));
  CHECK(s.rayleigh.y == doctest::Approx(13.558e-6).epsilon(1e-12));
  CHECK(s.rayleigh.z == doctest::Approx(33.1e-6).epsilon(1e-12));
  CHECK(s.mie.x == doctest::Approx(3.996e-6).epsilon(1e-12));
  glm::dvec3 const extinctionGround = atmosphere::extinctionAt(desc, 0.0);
  CHECK(extinctionGround.x == doctest::Approx((5.802 + 3.996 + 4.4) * 1e-6).epsilon(1e-12));
  CHECK(extinctionGround.z == doctest::Approx((33.1 + 3.996 + 4.4) * 1e-6).epsilon(1e-12));
  glm::dvec3 const extinctionOzone = atmosphere::extinctionAt(desc, 25000.0);
  atmosphere::Densities const d = atmosphere::densitiesAt(desc, 25000.0);
  CHECK(extinctionOzone.y == doctest::Approx((13.558 * d.rayleigh + (3.996 + 4.4) * d.mie + 1.881 * 1.0) * 1e-6).epsilon(1e-12));
}

TEST_CASE("atmosphere_the_phase_functions_integrate_to_one_over_the_sphere_and_peak_where_they_should") {
  auto const integral = [](auto phase) {
    constexpr int cells = 20000;
    double sum = 0.0;
    for (int i = 0; i < cells; ++i) {
      double const c = -1.0 + (static_cast<double>(i) + 0.5) * 2.0 / cells;
      sum += phase(c) * 2.0 * std::numbers::pi * (2.0 / cells);
    }
    return sum;
  };
  CHECK(integral([](double c) { return atmosphere::rayleighPhase(c); }) == doctest::Approx(1.0).epsilon(1e-6));
  for (double g : {0.0, 0.3, 0.8, -0.5, 0.95}) {
    CAPTURE(g);
    CHECK(integral([g](double c) { return atmosphere::miePhase(g, c); }) == doctest::Approx(1.0).epsilon(2e-3));
  }
  // Rayleigh is symmetric and smallest at a right angle; Mie with a positive g is larger forward than backward, with a negative g the other way, and with g = 0 it is Rayleigh's shape.
  CHECK(atmosphere::rayleighPhase(0.3) == atmosphere::rayleighPhase(-0.3));
  CHECK(atmosphere::rayleighPhase(0.0) < atmosphere::rayleighPhase(1.0));
  CHECK(atmosphere::rayleighPhase(0.0) == doctest::Approx(3.0 / (16.0 * std::numbers::pi)).epsilon(1e-12));
  CHECK(atmosphere::miePhase(0.8, 1.0) > 10.0 * atmosphere::miePhase(0.8, -1.0));
  CHECK(atmosphere::miePhase(-0.8, -1.0) > 10.0 * atmosphere::miePhase(-0.8, 1.0));
  CHECK(atmosphere::miePhase(0.0, 0.4) == doctest::Approx(atmosphere::rayleighPhase(0.4)).epsilon(1e-12));
}

TEST_CASE("atmosphere_the_geometry_of_a_ray_in_the_shell_is_the_spheres_and_a_point_along_a_ray_stays_on_it") {
  Shell const shell = earthShell();
  CHECK(shell.top == earthRadius + 60000.0);
  CHECK(shell.horizon() == doctest::Approx(std::sqrt(shell.top * shell.top - earthRadius * earthRadius)).epsilon(1e-12));
  CHECK(shell.horizon() == doctest::Approx(874000.0).epsilon(0.01)); // the horizon of a point on the top: about 874 km

  // Straight up from the ground and from 10 km: the rest of the height. Straight down: the height. A horizontal ray from the ground reaches the top at the horizon's distance.
  CHECK(atmosphere::distanceToTop(shell, earthRadius, 1.0) == doctest::Approx(60000.0).epsilon(1e-9));
  CHECK(atmosphere::distanceToTop(shell, earthRadius + 10000.0, 1.0) == doctest::Approx(50000.0).epsilon(1e-9));
  CHECK(atmosphere::distanceToTop(shell, earthRadius, 0.0) == doctest::Approx(shell.horizon()).epsilon(1e-9));
  CHECK(atmosphere::distanceToTop(shell, shell.top, 1.0) == doctest::Approx(0.0).epsilon(1e-9));
  CHECK(atmosphere::distanceToPlanet(shell, earthRadius + 2000.0, -1.0) == doctest::Approx(2000.0).epsilon(1e-9));
  // From above the top, a ray that points away does not meet it, and one that points at it does.
  CHECK(atmosphere::distanceToTop(shell, shell.top + 1000.0, 1.0) < 0.0);
  CHECK(atmosphere::distanceToTop(shell, shell.top + 1000.0, -1.0) > 0.0);

  // The planet: a ray down meets it, a ray at the horizon from the ground does not (tangent), and from 100 km up the horizon is at an angle below the level.
  CHECK(atmosphere::hitsPlanet(shell, earthRadius + 2.0, -0.01));
  CHECK(!atmosphere::hitsPlanet(shell, earthRadius + 2.0, 0.01));
  CHECK(!atmosphere::hitsPlanet(shell, earthRadius, 0.0));
  double const height = 100000.0;
  double const r = earthRadius + height;
  double const tangent = -std::sqrt(1.0 - (earthRadius / r) * (earthRadius / r));
  CHECK(!atmosphere::hitsPlanet(shell, r, tangent + 1e-6));
  CHECK(atmosphere::hitsPlanet(shell, r, tangent - 1e-6));
  CHECK(atmosphere::distanceToPlanet(shell, r, tangent + 1e-6) < 0.0);
  CHECK(atmosphere::distanceToPlanet(shell, r, tangent - 1e-6) > 0.0);
  CHECK(atmosphere::distanceToPlanet(shell, r, 0.5) < 0.0); // upward: never

  // A point along a ray: after the distance to the top it is on the top, after the distance to the planet on the planet.
  for (double mu : {1.0, 0.7, 0.2, 0.0, -0.1}) {
    double const r0 = earthRadius + 5000.0;
    double const toTop = atmosphere::distanceToTop(shell, r0, mu);
    CAPTURE(mu);
    REQUIRE(toTop > 0.0);
    CHECK(std::sqrt(r0 * r0 + 2.0 * r0 * mu * toTop + toTop * toTop) == doctest::Approx(shell.top).epsilon(1e-12));
  }
  for (double mu : {-1.0, -0.6, -0.2}) {
    double const r0 = earthRadius + 5000.0;
    double const toPlanet = atmosphere::distanceToPlanet(shell, r0, mu);
    CAPTURE(mu);
    REQUIRE(toPlanet > 0.0);
    CHECK(std::sqrt(r0 * r0 + 2.0 * r0 * mu * toPlanet + toPlanet * toPlanet) == doctest::Approx(earthRadius).epsilon(1e-12));
  }
}

TEST_CASE("atmosphere_the_transmittance_tables_mapping_puts_its_edges_at_the_texel_centres_and_every_texel_comes_back_to_itself") {
  Shell const shell = earthShell();
  // The edges: x = 0 is the first texel's centre and x = 1 the last's.
  glm::dvec2 const low = atmosphere::transmittanceUv(shell, earthRadius, 1.0);   // the ground, straight up: the shortest path (d = d_min), at the horizon distance 0
  CHECK(low.x == doctest::Approx(0.5 / atmosphere::transmittanceWidth).epsilon(1e-12));
  CHECK(low.y == doctest::Approx(0.5 / atmosphere::transmittanceHeight).epsilon(1e-12));
  glm::dvec2 const high = atmosphere::transmittanceUv(shell, shell.top, -0.0001); // the top, along the horizon's chord: the longest path
  CHECK(high.y == doctest::Approx(1.0 - 0.5 / atmosphere::transmittanceHeight).epsilon(1e-12));
  glm::dvec2 const grazing = atmosphere::transmittanceUv(shell, earthRadius, 0.0); // the ground, along the horizon: the longest path from there
  CHECK(grazing.x == doctest::Approx(1.0 - 0.5 / atmosphere::transmittanceWidth).epsilon(1e-9));

  // Every texel's centre: uv to a ray state and back is the same uv.
  double worst = 0.0;
  int checked = 0;
  for (std::uint32_t j = 0; j < atmosphere::transmittanceHeight; ++j) {
    for (std::uint32_t i = 0; i < atmosphere::transmittanceWidth; ++i) {
      glm::dvec2 const uv((static_cast<double>(i) + 0.5) / atmosphere::transmittanceWidth, (static_cast<double>(j) + 0.5) / atmosphere::transmittanceHeight);
      atmosphere::RayState const state = atmosphere::transmittanceFromUv(shell, uv);
      REQUIRE(state.r >= shell.radius - 1e-6);
      REQUIRE(state.r <= shell.top + 1e-6);
      REQUIRE(state.mu >= -1.0);
      REQUIRE(state.mu <= 1.0);
      glm::dvec2 const back = atmosphere::transmittanceUv(shell, state.r, state.mu);
      worst = std::max({worst, std::abs(back.x - uv.x), std::abs(back.y - uv.y)});
      ++checked;
    }
  }
  MESSAGE(checked, " texel centres, the worst round trip ", worst);
  CHECK(worst < 1e-6);

  // From the ray's side: a ray state, its uv and back, away from the corners where `mu` is not determined by the table's coordinates.
  double worstMu = 0.0;
  for (double height : {0.0, 10.0, 1000.0, 30000.0, 59000.0}) {
    for (double mu : {-0.3, -0.05, 0.0, 0.01, 0.3, 0.9}) {
      double const r = shell.radius + height;
      if (atmosphere::hitsPlanet(shell, r, mu)) {
        continue; // a ray that meets the planet has no transmittance to the top: the table holds the rays that go up and the grazing ones
      }
      atmosphere::RayState const back = atmosphere::transmittanceFromUv(shell, atmosphere::transmittanceUv(shell, r, mu));
      CAPTURE(height);
      CAPTURE(mu);
      CHECK(back.r == doctest::Approx(r).epsilon(1e-9));
      worstMu = std::max(worstMu, std::abs(back.mu - mu));
    }
  }
  CHECK(worstMu < 5e-4); // half-texel offsets cost nothing at a texel's centre but a state between two is read through the neighbours
}

TEST_CASE("atmosphere_the_multiple_scattering_tables_mapping_is_linear_in_the_suns_cosine_and_the_height_and_comes_back_to_itself") {
  Shell const shell = earthShell();
  glm::dvec2 const bottomLeft = atmosphere::multiScatterUv(shell, shell.radius, -1.0);
  CHECK(bottomLeft.x == doctest::Approx(0.5 / atmosphere::multiScatterSize).epsilon(1e-12));
  CHECK(bottomLeft.y == doctest::Approx(0.5 / atmosphere::multiScatterSize).epsilon(1e-12));
  glm::dvec2 const topRight = atmosphere::multiScatterUv(shell, shell.top, 1.0);
  CHECK(topRight.x == doctest::Approx(1.0 - 0.5 / atmosphere::multiScatterSize).epsilon(1e-12));
  CHECK(topRight.y == doctest::Approx(1.0 - 0.5 / atmosphere::multiScatterSize).epsilon(1e-12));
  glm::dvec2 const middle = atmosphere::multiScatterUv(shell, shell.radius + 30000.0, 0.0);
  CHECK(middle.x == doctest::Approx(0.5).epsilon(1e-12));
  CHECK(middle.y == doctest::Approx(0.5).epsilon(1e-12));
  // Out of range is held to the edge.
  CHECK(atmosphere::multiScatterUv(shell, shell.radius - 100.0, -3.0) == bottomLeft);
  CHECK(atmosphere::multiScatterUv(shell, shell.top + 100.0, 3.0) == topRight);
  for (std::uint32_t j = 0; j < atmosphere::multiScatterSize; ++j) {
    for (std::uint32_t i = 0; i < atmosphere::multiScatterSize; ++i) {
      glm::dvec2 const uv((static_cast<double>(i) + 0.5) / atmosphere::multiScatterSize, (static_cast<double>(j) + 0.5) / atmosphere::multiScatterSize);
      atmosphere::RayState const state = atmosphere::multiScatterFromUv(shell, uv);
      glm::dvec2 const back = atmosphere::multiScatterUv(shell, state.r, state.mu);
      CHECK(std::abs(back.x - uv.x) < 1e-12);
      CHECK(std::abs(back.y - uv.y) < 1e-12);
    }
  }
}

TEST_CASE("atmosphere_a_zenith_path_through_the_layers_has_the_closed_form_optical_depth_and_the_integrator_converges") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  // Straight up from the ground the path is radial, so the optical depth is the integral of each density over the height: sigma0 H (1 - exp(-top / H)) for an exponential layer
  // and sigma0 w for the tent (its whole area is inside the atmosphere).
  double const top = desc.height;
  glm::dvec3 const depth = desc.rayleighScattering * 1e-6 * desc.rayleighScaleHeight * (1.0 - std::exp(-top / desc.rayleighScaleHeight)) +
                           (desc.mieScattering + desc.mieAbsorption) * 1e-6 * desc.mieScaleHeight * (1.0 - std::exp(-top / desc.mieScaleHeight)) +
                           desc.ozoneAbsorption * 1e-6 * desc.ozoneHalfWidth;
  glm::dvec3 const expected = glm::exp(-depth);
  glm::dvec3 const t256 = atmosphere::transmittanceToTop(desc, shell, earthRadius, 1.0, 256);
  // The midpoint rule's error is (step / scale height)^2 / 24 of the optical depth of the thinnest layer: 1.6e-3 of the Mie layer's 0.01 at 256 steps, 16 times less at 1,024.
  CHECK(relativeDifference(t256, expected).x < 1e-4);
  CHECK(relativeDifference(t256, expected).y < 1e-4);
  CHECK(relativeDifference(t256, expected).z < 1e-4);
  // The Earth's zenith transmittance falls toward the blue and stays under 1 and over a half.
  CHECK(t256.x > t256.y);
  CHECK(t256.y > t256.z);
  CHECK(t256.x < 1.0);
  CHECK(t256.z > 0.5);
  // Convergence: 40 steps (the table's) are within a fraction of a percent, 1024 within 1e-8.
  glm::dvec3 const t40 = atmosphere::transmittanceToTop(desc, shell, earthRadius, 1.0, atmosphere::transmittanceSteps);
  glm::dvec3 const t1024 = atmosphere::transmittanceToTop(desc, shell, earthRadius, 1.0, 1024);
  CHECK(largest(relativeDifference(t40, expected)) < 5e-3);
  CHECK(largest(relativeDifference(t1024, expected)) < 1e-5);
  CHECK(largest(relativeDifference(t1024, expected)) < largest(relativeDifference(t256, expected)) / 8.0); // second order: four times the steps, a sixteenth of the error
}

TEST_CASE("atmosphere_transmittance_is_a_product_of_its_parts_falls_with_the_path_and_has_no_atmosphere_to_lose_in_a_vacuum") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  double const r = earthRadius + 1500.0;
  double const mu = 0.3;
  double const total = atmosphere::distanceToTop(shell, r, mu);
  REQUIRE(total > 0.0);
  for (double split : {0.1, 0.5, 0.93}) {
    CAPTURE(split);
    double const first = total * split;
    double const r2 = std::sqrt(r * r + 2.0 * r * mu * first + first * first);
    double const mu2 = (r * mu + first) / r2;
    glm::dvec3 const whole = atmosphere::transmittanceAlong(desc, shell, r, mu, total, 2048);
    glm::dvec3 const a = atmosphere::transmittanceAlong(desc, shell, r, mu, first, 2048);
    glm::dvec3 const b = atmosphere::transmittanceAlong(desc, shell, r2, mu2, total - first, 2048);
    CHECK(largest(relativeDifference(a * b, whole)) < 1e-6);
  }
  // A lower angle is a longer path through denser air: less light, in every channel.
  glm::dvec3 previous(1.0);
  for (double angle : {1.0, 0.6, 0.3, 0.1, 0.02, 0.0}) {
    glm::dvec3 const t = atmosphere::transmittanceToTop(desc, shell, earthRadius, angle);
    CAPTURE(angle);
    CHECK(t.x < previous.x);
    CHECK(t.y < previous.y);
    CHECK(t.z < previous.z);
    previous = t;
  }
  // Along the horizon from the ground the red survives and the blue does not: the sunset.
  glm::dvec3 const horizon = atmosphere::transmittanceToTop(desc, shell, earthRadius, 0.0);
  CHECK(horizon.x > 10.0 * horizon.z);
  CHECK(horizon.x < 0.2);
  // Twice the coefficients is the square of the transmittance.
  AtmosphereDesc thick = desc;
  thick.rayleighScattering *= 2.0;
  thick.mieScattering *= 2.0;
  thick.mieAbsorption *= 2.0;
  thick.ozoneAbsorption *= 2.0;
  glm::dvec3 const single = atmosphere::transmittanceToTop(desc, shell, earthRadius, 0.5);
  glm::dvec3 const doubled = atmosphere::transmittanceToTop(thick, shell, earthRadius, 0.5);
  CHECK(largest(relativeDifference(doubled, single * single)) < 1e-9);
  // A vacuum loses nothing.
  AtmosphereDesc vacuum;
  vacuum.rayleighScattering = glm::dvec3(0.0);
  vacuum.mieScattering = glm::dvec3(0.0);
  vacuum.mieAbsorption = glm::dvec3(0.0);
  vacuum.ozoneAbsorption = glm::dvec3(0.0);
  glm::dvec3 const none = atmosphere::transmittanceToTop(vacuum, shell, earthRadius, 0.0);
  CHECK(none == glm::dvec3(1.0));
  // No path, no loss.
  CHECK(atmosphere::transmittanceAlong(desc, shell, earthRadius, 1.0, 0.0) == glm::dvec3(1.0));
  CHECK(atmosphere::transmittanceAlong(desc, shell, earthRadius, 1.0, -5.0) == glm::dvec3(1.0));
  CHECK(atmosphere::transmittanceAlong(desc, shell, earthRadius, 1.0, 1000.0, 0) == glm::dvec3(1.0));
}

TEST_CASE("atmosphere_the_suns_light_at_a_point_is_the_transmittance_to_the_sun_and_nothing_where_the_planet_is_in_the_way") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  // On the ground the sun below the horizon is behind the planet; at the horizon (a hair above) it is red and weak; overhead it is nearly all there.
  CHECK(atmosphere::sunLightAt(desc, shell, earthRadius, -0.01) == glm::dvec3(0.0));
  CHECK(atmosphere::sunLightAt(desc, shell, earthRadius + 2.0, -1.0) == glm::dvec3(0.0));
  glm::dvec3 const overhead = atmosphere::sunLightAt(desc, shell, earthRadius, 1.0);
  CHECK(overhead.x > 0.85);
  CHECK(overhead.z > 0.5);
  CHECK(overhead == atmosphere::transmittanceToTop(desc, shell, earthRadius, 1.0));
  glm::dvec3 const sunset = atmosphere::sunLightAt(desc, shell, earthRadius, 0.0);
  CHECK(sunset.x > 3.0 * sunset.z);
  CHECK(sunset.x < overhead.x);
  // From high enough up a sun that is below the local horizon is still there: 100 km up, the horizon is 10 degrees below the level.
  double const r = earthRadius + 100000.0;
  CHECK(atmosphere::sunLightAt(desc, shell, r, -0.1) != glm::dvec3(0.0));
  CHECK(atmosphere::sunLightAt(desc, shell, r, -0.5) == glm::dvec3(0.0));
  // Above the atmosphere there is nothing in the way.
  CHECK(atmosphere::sunLightAt(desc, shell, shell.top + 5000.0, 0.7) == glm::dvec3(1.0));
}

TEST_CASE("atmosphere_the_multiple_scattering_directions_cover_the_sphere_evenly_and_the_series_is_finite_positive_and_grows_with_the_air") {
  // The sample: 64 unit vectors, each in a band of equal area, with the golden angle between azimuths.
  glm::dvec3 mean(0.0);
  for (std::uint32_t k = 0; k < atmosphere::multiScatterDirections; ++k) {
    glm::dvec3 const d = atmosphere::multiScatterDirection(k);
    CHECK(glm::length(d) == doctest::Approx(1.0).epsilon(1e-12));
    CHECK(d.y == doctest::Approx(1.0 - (2.0 * k + 1.0) / atmosphere::multiScatterDirections).epsilon(1e-12));
    mean += d;
  }
  CHECK(glm::length(mean / static_cast<double>(atmosphere::multiScatterDirections)) < 0.02); // a fair sample: its mean is near the centre
  CHECK(atmosphere::multiScatterDirection(0).y > 0.98);
  CHECK(atmosphere::multiScatterDirection(atmosphere::multiScatterDirections - 1).y < -0.98);

  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  glm::dvec3 const day = atmosphere::multipleScatteringAt(desc, shell, earthRadius + 100.0, 1.0);
  MESSAGE("Psi at the ground, sun overhead: ", day.x, " ", day.y, " ", day.z);
  CHECK(day.x > 0.0);
  CHECK(day.y > 0.0);
  CHECK(day.z > 0.0);
  CHECK(day.z > day.x); // the blue scatters most
  CHECK(day.z < 1.0);
  // A tenth of the Rayleigh coefficients has a tenth of the scatterers to light: less than the Earth's. (Ten times as many is not more: the sun's own light is spent on the way down.)
  AtmosphereDesc thin = desc;
  thin.rayleighScattering *= 0.1;
  CHECK(atmosphere::multipleScatteringAt(thin, shell, earthRadius + 100.0, 1.0).z < day.z);
  AtmosphereDesc thick = desc;
  thick.rayleighScattering *= 10.0;
  CHECK(atmosphere::multipleScatteringAt(thick, shell, earthRadius + 100.0, 1.0).z < day.z);
  // Absorption takes energy out of every order: with none, the series is larger.
  AtmosphereDesc clear = desc;
  clear.mieAbsorption = glm::dvec3(0.0);
  clear.ozoneAbsorption = glm::dvec3(0.0);
  glm::dvec3 const noAbsorption = atmosphere::multipleScatteringAt(clear, shell, earthRadius + 100.0, 1.0);
  CHECK(noAbsorption.x > day.x);
  CHECK(noAbsorption.z > day.z);
  // With nothing to scatter and a black ground there is no light to add up.
  AtmosphereDesc vacuum = desc;
  vacuum.rayleighScattering = glm::dvec3(0.0);
  vacuum.mieScattering = glm::dvec3(0.0);
  vacuum.groundAlbedo = glm::vec3(0.0f);
  CHECK(atmosphere::multipleScatteringAt(vacuum, shell, earthRadius + 100.0, 1.0) == glm::dvec3(0.0));
  // The ground's colour is what some of the series is made of: a white ground gives more than a black one, from above the air's bulk as from the surface.
  AtmosphereDesc white = desc;
  white.groundAlbedo = glm::vec3(1.0f);
  AtmosphereDesc black = desc;
  black.groundAlbedo = glm::vec3(0.0f);
  CHECK(atmosphere::multipleScatteringAt(white, shell, earthRadius + 100.0, 1.0).x > atmosphere::multipleScatteringAt(black, shell, earthRadius + 100.0, 1.0).x);
  // The series' sum is finite even for a very thick, white world (the transfer is under 1 by construction), and there the sun's light does not reach the ground at all.
  AtmosphereDesc fog = desc;
  fog.rayleighScattering = glm::dvec3(2000.0);
  fog.groundAlbedo = glm::vec3(1.0f);
  glm::dvec3 const foggy = atmosphere::multipleScatteringAt(fog, shell, earthRadius + 100.0, 1.0);
  CHECK(std::isfinite(foggy.x));
  CHECK(foggy.x >= 0.0);
  CHECK(foggy.x < 0.01 * day.x);
}

TEST_CASE("atmosphere_the_sky_from_the_ground_is_blue_overhead_whiter_at_the_horizon_red_toward_a_setting_sun_and_the_integrator_converges") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  atmosphere::SkyQuery zenith;
  zenith.height = 2.0;
  zenith.view = glm::dvec3(0.0, 1.0, 0.0);
  zenith.sun = glm::normalize(glm::dvec3(0.6, 0.8, 0.0));
  zenith.multipleScattering = false;
  atmosphere::Sky const overhead = atmosphere::skyReference(desc, shell, zenith);
  MESSAGE("overhead, single scattering: ", overhead.inScattered.x, " ", overhead.inScattered.y, " ", overhead.inScattered.z, "; T ", overhead.transmittance.x, " ", overhead.transmittance.y,
          " ", overhead.transmittance.z);
  CHECK(overhead.inScattered.z > overhead.inScattered.y);
  CHECK(overhead.inScattered.y > overhead.inScattered.x);
  CHECK(overhead.transmittance.x > 0.8);
  CHECK(largest(relativeDifference(overhead.transmittance, atmosphere::transmittanceToTop(desc, shell, shell.radius + 2.0, 1.0))) < 1e-12);

  // Toward the horizon, away from the sun: the long path whitens it (the blue is spent), against the zenith's blue.
  atmosphere::SkyQuery horizon = zenith;
  horizon.view = glm::normalize(glm::dvec3(-1.0, 0.02, 0.0));
  atmosphere::Sky const low = atmosphere::skyReference(desc, shell, horizon);
  CHECK(low.inScattered.x / low.inScattered.z > 1.5 * (overhead.inScattered.x / overhead.inScattered.z));
  CHECK(low.inScattered.x > overhead.inScattered.x); // and brighter
  CHECK(low.transmittance.z < overhead.transmittance.z);

  // A setting sun: the light along its own direction is red (the blue gone), and more of it is scattered into a ray that looks at the sun than into one that looks away (Mie's forward lobe).
  atmosphere::SkyQuery setting;
  setting.height = 2.0;
  setting.sun = glm::normalize(glm::dvec3(1.0, 0.03, 0.0));
  setting.view = setting.sun;
  setting.multipleScattering = false;
  atmosphere::Sky const toward = atmosphere::skyReference(desc, shell, setting);
  CHECK(toward.transmittance.x > 3.0 * toward.transmittance.z);
  atmosphere::SkyQuery away = setting;
  away.view = glm::normalize(glm::dvec3(-1.0, 0.03, 0.0));
  atmosphere::Sky const opposite = atmosphere::skyReference(desc, shell, away);
  CHECK(largest(toward.inScattered) > 2.0 * largest(opposite.inScattered));

  // Convergence of the integral: 64 steps against 256 and 1024.
  atmosphere::SkyQuery fine = horizon;
  fine.steps = 1024;
  atmosphere::Sky const reference = atmosphere::skyReference(desc, shell, fine);
  for (std::uint32_t steps : {64u, 256u}) {
    atmosphere::SkyQuery coarse = horizon;
    coarse.steps = steps;
    atmosphere::Sky const sky = atmosphere::skyReference(desc, shell, coarse);
    CAPTURE(steps);
    CHECK(largest(relativeDifference(sky.inScattered, reference.inScattered)) < (steps == 64u ? 2e-2 : 2e-3));
    CHECK(largest(relativeDifference(sky.transmittance, reference.transmittance)) < (steps == 64u ? 2e-2 : 2e-3));
  }
}

TEST_CASE("atmosphere_the_sky_is_the_same_all_round_with_the_sun_overhead_and_a_path_that_stops_short_has_less_light_and_more_transmittance") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  atmosphere::SkyQuery base;
  base.height = 10.0;
  base.sun = glm::dvec3(0.0, 1.0, 0.0);
  base.multipleScattering = false;
  base.steps = 128;
  atmosphere::Sky first;
  for (int k = 0; k < 4; ++k) {
    double const azimuth = 1.7 * k;
    base.view = glm::normalize(glm::dvec3(std::cos(azimuth), 0.3, std::sin(azimuth)));
    atmosphere::Sky const sky = atmosphere::skyReference(desc, shell, base);
    if (k == 0) {
      first = sky;
    }
    CAPTURE(k);
    CHECK(largest(relativeDifference(sky.inScattered, first.inScattered)) < 1e-9);
    CHECK(largest(relativeDifference(sky.transmittance, first.transmittance)) < 1e-9);
  }
  // Aerial perspective: the further the surface, the more in-scattered light and the less of what is behind it.
  atmosphere::SkyQuery path = base;
  path.view = glm::normalize(glm::dvec3(1.0, 0.0, 0.0));
  path.sun = glm::normalize(glm::dvec3(0.3, 0.9, 0.0));
  glm::dvec3 lastLight(0.0);
  glm::dvec3 lastT(1.0);
  for (double distance : {500.0, 5000.0, 50000.0, 200000.0}) {
    path.distance = distance;
    atmosphere::Sky const sky = atmosphere::skyReference(desc, shell, path);
    CAPTURE(distance);
    CHECK(sky.inScattered.x > lastLight.x);
    CHECK(sky.inScattered.z > lastLight.z);
    CHECK(sky.transmittance.x < lastT.x);
    CHECK(sky.transmittance.z < lastT.z);
    lastLight = sky.inScattered;
    lastT = sky.transmittance;
  }
  // A path of zero length, or one that starts beyond the top and points away, sees nothing.
  path.distance = 0.0;
  CHECK(atmosphere::skyReference(desc, shell, path).inScattered == glm::dvec3(0.0));
  CHECK(atmosphere::skyReference(desc, shell, path).transmittance == glm::dvec3(1.0));
  atmosphere::SkyQuery outside;
  outside.height = 500000.0;
  outside.view = glm::dvec3(0.0, 1.0, 0.0);
  outside.sun = glm::dvec3(1.0, 0.0, 0.0);
  atmosphere::Sky const nothing = atmosphere::skyReference(desc, shell, outside);
  CHECK(nothing.inScattered == glm::dvec3(0.0));
  CHECK(nothing.transmittance == glm::dvec3(1.0));
  // From above, looking down at the planet, the path ends at the planet and the atmosphere in front of it is seen; looking at the limb, the same air is seen edge-on.
  atmosphere::SkyQuery down = outside;
  down.view = glm::dvec3(0.0, -1.0, 0.0);
  down.sun = glm::normalize(glm::dvec3(0.2, 1.0, 0.1));
  down.multipleScattering = false;
  atmosphere::Sky const seen = atmosphere::skyReference(desc, shell, down);
  CHECK(seen.inScattered.z > seen.inScattered.x);
  CHECK(largest(relativeDifference(seen.transmittance, atmosphere::transmittanceAlong(desc, shell, shell.top, -1.0, desc.height, 256))) < 1e-12);
}

TEST_CASE("atmosphere_the_tables_forty_steps_hold_every_texel_within_a_percent_of_a_fine_integration") {
  // The shader integrates each texel of the transmittance table in `transmittanceSteps` midpoint steps; the reference takes 2,048. Measured when this was written: 40 steps are 0.23% off in
  // absolute terms and 0.58% in relative terms where the light is over 1% (64 steps 0.09% and 0.23%, 128 steps 0.02% and 0.06%): the grazing paths, long through a thin layer, are the worst.
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  double worstAbsolute = 0.0;
  double worstRelative = 0.0;
  int checked = 0;
  for (std::uint32_t j = 0; j < atmosphere::transmittanceHeight; j += 3) {
    for (std::uint32_t i = 0; i < atmosphere::transmittanceWidth; i += 5) {
      glm::dvec2 const uv((static_cast<double>(i) + 0.5) / atmosphere::transmittanceWidth, (static_cast<double>(j) + 0.5) / atmosphere::transmittanceHeight);
      atmosphere::RayState const state = atmosphere::transmittanceFromUv(shell, uv);
      glm::dvec3 const table = atmosphere::transmittanceToTop(desc, shell, state.r, state.mu, atmosphere::transmittanceSteps);
      glm::dvec3 const fine = atmosphere::transmittanceToTop(desc, shell, state.r, state.mu, 2048);
      glm::dvec3 const difference = glm::abs(table - fine);
      worstAbsolute = std::max(worstAbsolute, largest(difference));
      for (int channel = 0; channel < 3; ++channel) {
        if (fine[channel] > 1e-2) {
          worstRelative = std::max(worstRelative, difference[channel] / fine[channel]);
        }
      }
      ++checked;
    }
  }
  MESSAGE(checked, " texels: worst absolute ", worstAbsolute, ", worst relative ", worstRelative);
  CHECK(worstAbsolute < 5e-3);
  CHECK(worstRelative < 1e-2);
}

namespace {

/** Whether each channel of `actual` is within `relative` of `expected` (a golden: this code's own output, held bit-nearly so that a changed formula shows). */
bool nearTo(glm::dvec3 const &actual, glm::dvec3 const &expected, double relative = 1.0e-9) {
  for (int i = 0; i < 3; ++i) {
    if (!(std::abs(actual[i] - expected[i]) <= relative * std::abs(expected[i]))) {
      return false;
    }
  }
  return true;
}

atmosphere::SkyQuery queryFrom(double height, glm::dvec3 view, glm::dvec3 sun, std::optional<double> distance, bool multipleScattering) {
  atmosphere::SkyQuery query;
  query.height = height;
  query.view = glm::normalize(view);
  query.sun = glm::normalize(sun);
  query.distance = distance;
  query.multipleScattering = multipleScattering;
  return query;
}

} // namespace

TEST_CASE("atmosphere_the_series_and_the_sky_have_pinned_values") {
  // Goldens: this code's own output at the Earth's numbers, held to 1e-9 so that a changed formula, step or sign shows (they are not a proof: the proof is the shader's agreement
  // with these same functions within 2.6% at seven views in `RenderGpuTests`, and the closed forms of the other cases here). A golden changes only with a stated reason.
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  struct Point {
    double height;
    double sunMu;
    glm::dvec3 psi;
  };
  Point const points[] = {
      {100.0, 1.0, {0.0546633136055444, 0.0597847838718419, 0.070086730792881}},
      {100.0, 0.2, {0.0131139796037186, 0.0140776048470897, 0.0160043154244781}},
      {100.0, -0.1, {2.88710375118379e-05, 1.14002510212629e-05, 1.41035008327243e-05}},
      {5000.0, 0.6, {0.0327378989571256, 0.0372516464206567, 0.0496537503326846}},
      {30000.0, 0.0, {0.00260293436356398, 0.00241932437479815, 0.0051312650098483}},
      {59000.0, 0.9, {0.0358742169596382, 0.0333872356144588, 0.0380287770257824}},
      {2.0, 0.05, {0.00487521939846773, 0.00430542996472221, 0.00418999957133857}},
  };
  for (Point const &p : points) {
    glm::dvec3 const psi = atmosphere::multipleScatteringAt(desc, shell, earthRadius + p.height, p.sunMu);
    CHECK_MESSAGE(nearTo(psi, p.psi), "Psi at ", p.height, " m with the sun at ", p.sunMu, ": ", psi.x, " ", psi.y, " ", psi.z);
  }

  struct Case {
    char const *what;
    atmosphere::SkyQuery query;
    glm::dvec3 inScattered;
    glm::dvec3 transmittance;
  };
  Case const cases[] = {
      {"overhead by day", queryFrom(2.0, {0.0, 1.0, 0.0}, {0.6, 0.8, 0.0}, std::nullopt, true), {0.00681594963669117, 0.0142891538336521, 0.0327728114168394},
       {0.935972184479151, 0.863613044641233, 0.758892349693719}},
      {"toward a sun on the horizon", queryFrom(2.0, {1.0, 0.05, 0.0}, {1.0, 0.02, 0.0}, std::nullopt, true), {0.113862662626998, 0.035879398229093, 0.00736200602989094},
       {0.371566039257985, 0.12057127812315, 0.0147486654432671}},
      {"a surface 20 km away", queryFrom(1500.0, {0.0, -0.1, 1.0}, {0.3, 0.6, 0.2}, 20000.0, true), {0.00974135815005076, 0.0194004432966885, 0.0410998641287066},
       {0.857237144550755, 0.76952645102979, 0.586288384395406}},
      {"from 400 km down at the planet", queryFrom(400000.0, {0.0, -1.0, 0.1}, {0.5, 0.7, 0.2}, std::nullopt, true), {0.00615984705050437, 0.0133047167734157, 0.0320899346435082},
       {0.935597374607031, 0.862863629013169, 0.757652309886944}},
      {"overhead by day, single scattering", queryFrom(2.0, {0.0, 1.0, 0.0}, {0.6, 0.8, 0.0}, std::nullopt, false), {0.00475879061733263, 0.00947055467455725, 0.0194311870048168},
       {0.935972184479151, 0.863613044641233, 0.758892349693719}},
  };
  for (Case const &c : cases) {
    atmosphere::Sky const sky = atmosphere::skyReference(desc, shell, c.query);
    CHECK_MESSAGE(nearTo(sky.inScattered, c.inScattered), c.what, ": light ", sky.inScattered.x, " ", sky.inScattered.y, " ", sky.inScattered.z);
    CHECK_MESSAGE(nearTo(sky.transmittance, c.transmittance), c.what, ": transmittance ", sky.transmittance.x, " ", sky.transmittance.y, " ", sky.transmittance.z);
  }
}

TEST_CASE("atmosphere_a_thin_air_scatters_the_closed_form_amount_of_light_with_each_phase_function") {
  // Thin enough that the sun's light and the view are barely dimmed (the transmittances are above 0.998) and the second order is a thousandth of the first: what is left is
  // `phase(cos) * integral of sigma_s along the path`, and along a vertical path the integral of an exponential profile is closed.
  double const observer = 2.0;
  double const top = 60000.0;
  AtmosphereDesc desc;
  desc.rayleighScattering = glm::dvec3(5.802, 13.558, 33.1) * 1.0e-3;
  desc.mieScattering = glm::dvec3(3.996) * 1.0e-3;
  desc.mieAbsorption = glm::dvec3(0.0);
  desc.ozoneAbsorption = glm::dvec3(0.0);
  Shell const shell = earthShell(desc);
  glm::dvec3 const view(0.0, 1.0, 0.0);
  // A sun 50 degrees from the view, one straight toward it and one 60 degrees off (a vertical view has the sun above the horizon only when it is within a quarter turn of it).
  for (glm::dvec3 const &sunDirection : {glm::dvec3(std::sin(0.8726646259971648), std::cos(0.8726646259971648), 0.0), glm::dvec3(0.0, 1.0, 0.0),
                                         glm::dvec3(std::sin(1.0471975511965976), std::cos(1.0471975511965976), 0.0)}) {
    atmosphere::SkyQuery query;
    query.height = observer;
    query.view = view;
    query.sun = sunDirection;
    query.steps = 2048;
    query.multipleScattering = false;
    atmosphere::Sky const sky = atmosphere::skyReference(desc, shell, query);
    double const cosTheta = glm::dot(view, sunDirection);
    // The integral of sigma0 * exp(-h / H) from the observer to the top.
    auto const along = [&](double scaleHeight) { return scaleHeight * (std::exp(-observer / scaleHeight) - std::exp(-top / scaleHeight)); };
    glm::dvec3 const expected = desc.rayleighScattering * 1.0e-6 * along(desc.rayleighScaleHeight) * atmosphere::rayleighPhase(cosTheta) +
                                desc.mieScattering * 1.0e-6 * along(desc.mieScaleHeight) * atmosphere::miePhase(desc.mieAnisotropy, cosTheta);
    CHECK_MESSAGE(nearTo(sky.inScattered, expected, 2.0e-3),
                  "sun at cos ", cosTheta, ": ", sky.inScattered.x, " ", sky.inScattered.y, " ", sky.inScattered.z, " against ", expected.x, " ", expected.y, " ", expected.z);
    CHECK(glm::all(glm::greaterThan(sky.transmittance, glm::dvec3(0.998))));
    CHECK(glm::all(glm::lessThan(sky.transmittance, glm::dvec3(1.0))));
  }
  // Looking toward the sun the aerosols' forward lobe is brighter than looking away from it, with the same air: the phase function's convention, in a result.
  atmosphere::SkyQuery toward;
  toward.height = observer;
  toward.view = glm::normalize(glm::dvec3(0.0, 1.0, 0.1));
  toward.sun = toward.view;
  toward.multipleScattering = false;
  atmosphere::SkyQuery away = toward;
  away.sun = glm::normalize(glm::dvec3(0.0, 0.1, -1.0)); // low in the other half of the sky, a quarter turn from the view
  CHECK(atmosphere::skyReference(AtmosphereDesc{}, earthShell(), toward).inScattered.x > 3.0 * atmosphere::skyReference(AtmosphereDesc{}, earthShell(), away).inScattered.x);
}

TEST_CASE("atmosphere_multiple_scattering_adds_light_in_every_channel_and_is_on_by_default") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  atmosphere::SkyQuery const defaults;
  CHECK(defaults.multipleScattering);
  CHECK(defaults.steps == 256);
  atmosphere::SkyQuery with = queryFrom(2.0, {0.0, 1.0, 0.0}, {0.6, 0.8, 0.0}, std::nullopt, true);
  atmosphere::SkyQuery without = with;
  without.multipleScattering = false;
  atmosphere::Sky const a = atmosphere::skyReference(desc, shell, with);
  atmosphere::Sky const b = atmosphere::skyReference(desc, shell, without);
  for (int i = 0; i < 3; ++i) {
    CHECK(a.inScattered[i] > b.inScattered[i]);
    CHECK(a.inScattered[i] < 2.5 * b.inScattered[i]); // two orders after the first add tens of percent, not a multiple
    CHECK(a.transmittance[i] == b.transmittance[i]);
  }
  // The query's own default is the explicit one, bit for bit.
  atmosphere::SkyQuery plain;
  plain.height = 2.0;
  plain.view = glm::dvec3(0.0, 1.0, 0.0);
  plain.sun = glm::normalize(glm::dvec3(0.6, 0.8, 0.0));
  CHECK(atmosphere::skyReference(desc, shell, plain).inScattered == a.inScattered);
  // One step is a coarse estimate (the middle of a 60 km path is where the air is thin) but a real one: some light, not the empty sky of a path with no steps, and not the 256 steps'.
  atmosphere::SkyQuery coarse = with;
  coarse.steps = 1;
  glm::dvec3 const one = atmosphere::skyReference(desc, shell, coarse).inScattered;
  CHECK(one.z > 0.0);
  CHECK(one != a.inScattered);
  atmosphere::SkyQuery none = with;
  none.steps = 0;
  CHECK(atmosphere::skyReference(desc, shell, none).inScattered == glm::dvec3(0.0));
}

TEST_CASE("atmosphere_what_is_visible_of_the_sun_scales_the_light_scattered_at_each_point_of_the_path_and_nothing_else") {
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  atmosphere::SkyQuery const open = queryFrom(2.0, glm::normalize(glm::dvec3(0.6, 0.8, 0.0)), {0.0, 0.8, 0.6}, std::nullopt, true);
  atmosphere::Sky const whole = atmosphere::skyReference(desc, shell, open);
  atmosphere::SkyQuery half = open;
  half.visible = [](glm::dvec3 const &) { return 0.25; };
  atmosphere::Sky const quarter = atmosphere::skyReference(desc, shell, half);
  for (int i = 0; i < 3; ++i) {
    CHECK(quarter.inScattered[i] == doctest::Approx(0.25 * whole.inScattered[i]).epsilon(1e-12));
    CHECK(quarter.transmittance[i] == whole.transmittance[i]);
  }
  // It is asked at the points of the path, from the observer: lit only past 20 km, a ray keeps less than all and more than nothing, and every point asked is on the ray.
  atmosphere::SkyQuery far = open;
  double nearest = 1.0e30;
  far.visible = [&](glm::dvec3 const &from) {
    nearest = std::min(nearest, glm::length(from));
    CHECK(glm::length(glm::cross(from, open.view)) < 1e-6 * (1.0 + glm::length(from)));
    CHECK(glm::dot(from, open.view) > 0.0);
    return glm::length(from) > 20000.0 ? 1.0 : 0.0;
  };
  atmosphere::Sky const distant = atmosphere::skyReference(desc, shell, far);
  CHECK(nearest > 0.0);
  CHECK(nearest < 500.0);
  CHECK(distant.inScattered.z > 0.0);
  CHECK(distant.inScattered.z < 0.5 * whole.inScattered.z);
}

TEST_CASE("atmosphere_the_numbers_the_shader_shares_with_the_reference_are_these") {
  // The shader cannot include this header, so each number is written in both (`RenderGpuTests` holds the shader's text to these): a change here is a decision with the tables' size,
  // the cost and the accuracy in the record (ADR 020), not an edit.
  CHECK(atmosphere::transmittanceWidth == 256);
  CHECK(atmosphere::transmittanceHeight == 64);
  CHECK(atmosphere::multiScatterSize == 32);
  CHECK(atmosphere::transmittanceSteps == 40);
  CHECK(atmosphere::multiScatterDirections == 64);
  CHECK(atmosphere::multiScatterSteps == 20);
  CHECK(atmosphere::minSkySteps == 4);
  CHECK(atmosphere::maxSkySteps == 16);
  CHECK(atmosphere::metresPerSkyStep == 2500.0);

  // The integrators' default of 256 steps is the one the record calls the reference.
  AtmosphereDesc const desc;
  Shell const shell = earthShell(desc);
  glm::dvec3 const defaulted = atmosphere::transmittanceAlong(desc, shell, earthRadius + 100.0, 0.3, 30000.0);
  CHECK(defaulted == atmosphere::transmittanceAlong(desc, shell, earthRadius + 100.0, 0.3, 30000.0, 256));
  CHECK(defaulted != atmosphere::transmittanceAlong(desc, shell, earthRadius + 100.0, 0.3, 30000.0, 255));
  CHECK(defaulted != atmosphere::transmittanceAlong(desc, shell, earthRadius + 100.0, 0.3, 30000.0, 257));
  glm::dvec3 const toTop = atmosphere::transmittanceToTop(desc, shell, earthRadius + 100.0, 0.3);
  CHECK(toTop == atmosphere::transmittanceToTop(desc, shell, earthRadius + 100.0, 0.3, 256));
}
