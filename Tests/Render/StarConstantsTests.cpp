// What the star pass reads, made with no GPU (Docs/adr/021-stars-and-the-night-sky.md, sections B and C): the layout the shader reads by address, the catalogue's stars turned into the
// GPU's form (a direction, and a colour times the star's fraction of the sun's light), the camera's axes in the root's axes with the field of view, the pixel's solid angle that turns
// an illuminance into a radiance, and the planet's horizon made from the height in `double`.

#include <cmath>
#include <cstddef>
#include <numbers>

#include <doctest/doctest.h>
#include <glm/gtc/quaternion.hpp>

#include "Stars/Photometry.hpp"
#include "Stars/StarTypes.hpp"

using namespace stars;

namespace {

StarFrame frameOf() {
  StarFrame frame;
  frame.camera.verticalFov = glm::radians(60.0f);
  frame.aspect = 16.0f / 9.0f;
  frame.extent = {1920, 1080};
  frame.sunColor = glm::vec3(3.0f, 2.0f, 1.0f);
  return frame;
}

bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

} // namespace

TEST_CASE("star_constants_the_structures_have_the_layout_the_shader_reads") {
  CHECK(sizeof(GpuStar) == 32);
  CHECK(offsetof(GpuStar, light) == 16);
  CHECK(sizeof(StarConstants) == 112);
  CHECK(offsetof(StarConstants, viewX) == 0);
  CHECK(offsetof(StarConstants, viewY) == 16);
  CHECK(offsetof(StarConstants, viewZ) == 32);
  CHECK(offsetof(StarConstants, light) == 48);
  CHECK(offsetof(StarConstants, shape) == 64);
  CHECK(offsetof(StarConstants, up) == 80);
  CHECK(offsetof(StarConstants, pixel) == 96);
  CHECK(sizeof(StarPush) == 16);
  CHECK(offsetof(StarPush, stars) == 8);
}

TEST_CASE("star_constants_a_catalogue_becomes_gpu_stars_in_its_order_with_the_direction_the_magnitude_and_the_light") {
  Catalogue catalogue;
  Star first;
  first.direction = glm::vec3(0.0f, 0.0f, 1.0f);
  first.magnitude = -1.46f;
  first.colourIndex = 0.0f;
  Star second;
  second.direction = glm::vec3(1.0f, 0.0f, 0.0f);
  second.magnitude = 4.0f;
  second.colourIndex = 1.4f;
  catalogue.stars = {first, second};
  std::vector<GpuStar> const gpu = makeGpuStars(catalogue);
  REQUIRE(gpu.size() == 2);
  CHECK(gpu[0].direction == glm::vec4(0.0f, 0.0f, 1.0f, -1.46f));
  CHECK(gpu[1].direction == glm::vec4(1.0f, 0.0f, 0.0f, 4.0f));
  // The light is the colour (luminance 1) times the star's illuminance as a fraction of the sun's, made in double and cast once.
  glm::dvec3 const colour = glm::dvec3(colourOfIndex(0.0f));
  double const ratio = irradianceRatio(static_cast<double>(-1.46f));
  CHECK(gpu[0].light == glm::vec4(glm::vec3(colour * ratio), 0.0f));
  // The second star's own colour and magnitude, not the first's and not zero's.
  glm::dvec3 const colour2 = glm::dvec3(colourOfIndex(1.4f));
  double const ratio2 = irradianceRatio(4.0);
  CHECK(gpu[1].light == glm::vec4(glm::vec3(colour2 * ratio2), 0.0f));
  CHECK(gpu[1].light.x != gpu[0].light.x);
  // Sirius is about 7.7e-11 of the sun's light, and a star of magnitude 4 is 2.5 magnitudes... a hundred times and more fainter than Sirius.
  CHECK(near(ratio, 7.7e-11, 0.2e-11));
  CHECK(gpu[1].light.y < gpu[0].light.y * 0.02f);
}

TEST_CASE("star_constants_the_light_of_a_star_has_the_luminance_of_its_irradiance_ratio") {
  Catalogue catalogue;
  for (float bv : {-0.3f, 0.0f, 0.65f, 1.4f, 2.0f}) {
    Star star;
    star.magnitude = 1.0f;
    star.colourIndex = bv;
    catalogue.stars.push_back(star);
  }
  std::vector<GpuStar> const gpu = makeGpuStars(catalogue);
  double const ratio = irradianceRatio(1.0);
  for (GpuStar const &star : gpu) {
    // Rec. 709 luminance: the colour has luminance 1, so the light's luminance is the ratio itself.
    double const luminance = 0.2126 * star.light.x + 0.7152 * star.light.y + 0.0722 * star.light.z;
    CHECK(near(luminance / ratio, 1.0, 2e-6));
  }
}

TEST_CASE("star_constants_an_empty_catalogue_makes_no_gpu_stars") { CHECK(makeGpuStars(Catalogue{}).empty()); }

TEST_CASE("star_constants_the_cameras_axes_are_in_the_roots_axes_with_the_field_of_view_in_the_w_parts") {
  StarFrame frame = frameOf();
  StarConstants const constants = makeStarConstants(frame);
  // An identity camera in an identity frame: right is +x, up is +y and it looks along -z.
  CHECK(glm::vec3(constants.viewX) == glm::vec3(1.0f, 0.0f, 0.0f));
  CHECK(glm::vec3(constants.viewY) == glm::vec3(0.0f, 1.0f, 0.0f));
  CHECK(glm::vec3(constants.viewZ) == glm::vec3(0.0f, 0.0f, -1.0f));
  double const tanHalf = std::tan(static_cast<double>(frame.camera.verticalFov) * 0.5);
  CHECK(near(constants.viewY.w, 1.0 / tanHalf, 1e-6));
  CHECK(near(constants.viewX.w, 1.0 / (tanHalf * static_cast<double>(frame.aspect)), 1e-6));
  // A wider picture sees more to the sides: the x scale is the smaller.
  CHECK(constants.viewX.w < constants.viewY.w);
}

TEST_CASE("star_constants_the_frame_turn_takes_the_camera_into_the_roots_axes_and_the_camera_turn_is_applied_first") {
  StarFrame frame = frameOf();
  // The camera's frame is turned a quarter about +z in the root's axes: its +x is the root's +y.
  frame.frameToRoot = glm::angleAxis(std::numbers::pi / 2.0, glm::dvec3(0.0, 0.0, 1.0));
  StarConstants constants = makeStarConstants(frame);
  CHECK(near(constants.viewX.x, 0.0, 1e-6));
  CHECK(near(constants.viewX.y, 1.0, 1e-6));
  CHECK(near(constants.viewY.x, -1.0, 1e-6));
  CHECK(near(constants.viewZ.z, -1.0, 1e-6));
  // The camera's own turn, in its frame: looking a quarter up about +x turns -z toward +y; then the frame's turn about +z leaves +y -> -x.
  frame.camera.orientation = glm::angleAxis(std::numbers::pi / 2.0, glm::dvec3(1.0, 0.0, 0.0));
  constants = makeStarConstants(frame);
  CHECK(near(constants.viewZ.x, -1.0, 1e-6));
  CHECK(near(constants.viewZ.y, 0.0, 1e-6));
  CHECK(near(constants.viewZ.z, 0.0, 1e-6));
  // The three axes stay a unit orthogonal set.
  glm::vec3 const x = glm::vec3(constants.viewX);
  glm::vec3 const y = glm::vec3(constants.viewY);
  glm::vec3 const z = glm::vec3(constants.viewZ);
  CHECK(near(glm::length(x), 1.0, 1e-6));
  CHECK(near(glm::dot(x, y), 0.0, 1e-6));
  CHECK(near(glm::dot(y, z), 0.0, 1e-6));
  // Right-handed: x cross y is the camera's +z, which is the opposite of the way it looks.
  CHECK(near(glm::dot(glm::cross(x, y), z), -1.0, 1e-6));
}

TEST_CASE("star_constants_a_pixels_solid_angle_is_the_square_of_its_side_at_the_middle_of_the_view") {
  // 90 degrees over 1000 rows: each row is 2 / 1000 of the tangent plane at distance 1.
  CHECK(near(pixelSolidAngle(std::numbers::pi / 2.0, 1000), 4.0e-6, 1e-12));
  // More rows, a smaller pixel, as the square.
  CHECK(near(pixelSolidAngle(std::numbers::pi / 2.0, 2000) * 4.0, pixelSolidAngle(std::numbers::pi / 2.0, 1000), 1e-15));
  // A zero height is one row, never a division by zero.
  CHECK(std::isfinite(pixelSolidAngle(1.0, 0)));
  CHECK(pixelSolidAngle(1.0, 0) == pixelSolidAngle(1.0, 1));
  // The whole sphere is 4 pi: a view of 90 degrees over 1000 rows at 16:9 has about 1.78e3 * 1e3 pixels of 4e-6 sr, which is 7.1 sr and under it.
  CHECK(pixelSolidAngle(std::numbers::pi / 2.0, 1080) * 1080.0 * 1920.0 < 4.0 * std::numbers::pi);
}

TEST_CASE("star_constants_the_sun_light_is_pi_times_the_scenes_colour_and_the_w_is_one_over_a_pixels_solid_angle") {
  StarFrame frame = frameOf();
  StarConstants const constants = makeStarConstants(frame);
  CHECK(near(constants.light.x, 3.0 * std::numbers::pi, 1e-5));
  CHECK(near(constants.light.y, 2.0 * std::numbers::pi, 1e-5));
  CHECK(near(constants.light.z, 1.0 * std::numbers::pi, 1e-5));
  double const omega = pixelSolidAngle(static_cast<double>(frame.camera.verticalFov), frame.extent.height);
  CHECK(near(constants.light.w * omega, 1.0, 1e-5));
}

TEST_CASE("star_constants_the_quad_is_three_sigmas_and_a_pixel_and_a_sigma_under_a_tenth_of_a_pixel_is_raised_to_it") {
  StarFrame frame = frameOf();
  frame.psfSigma = 0.75f;
  StarConstants constants = makeStarConstants(frame);
  CHECK(constants.shape.x == 0.75f);
  CHECK(near(constants.shape.y, 3.0 * 0.75 + 1.0, 1e-6));
  frame.psfSigma = 0.0f;
  constants = makeStarConstants(frame);
  CHECK(near(constants.shape.x, 0.1, 1e-7));
  CHECK(near(constants.shape.y, 1.3, 1e-6));
  frame.psfSigma = -3.0f;
  CHECK(near(makeStarConstants(frame).shape.x, 0.1, 1e-7));
}

TEST_CASE("star_constants_no_planet_hides_nothing_and_a_planet_hides_what_is_below_its_horizon_made_from_the_height") {
  StarFrame frame = frameOf();
  CHECK(makeStarConstants(frame).shape.z == -2.0f);
  frame.planetRadius = 6371000.0;
  frame.cameraHeight = 0.0;
  // On the ground the horizon is the horizontal: a star is hidden when it is below the vertical's plane.
  CHECK(near(makeStarConstants(frame).shape.z, 0.0, 1e-9));
  // Two metres up: -sqrt(h (2 R + h)) / (R + h) to the precision of a float, where two large radii would not.
  frame.cameraHeight = 2.0;
  double const expected = -std::sqrt(2.0 * (2.0 * 6371000.0 + 2.0)) / (6371000.0 + 2.0);
  CHECK(makeStarConstants(frame).shape.z == static_cast<float>(expected));
  // From orbit the horizon is far below the horizontal, and at a huge height it tends to -1.
  frame.cameraHeight = 400000.0;
  double const orbit = makeStarConstants(frame).shape.z;
  CHECK(orbit < -0.3);
  CHECK(orbit > -0.4);
  frame.cameraHeight = 1.0e12;
  CHECK(makeStarConstants(frame).shape.z < -0.9999);
  // A camera under the surface is on it.
  frame.cameraHeight = -50.0;
  CHECK(near(makeStarConstants(frame).shape.z, 0.0, 1e-9));
}

TEST_CASE("star_constants_the_vertical_is_normalised_and_the_pixel_size_is_two_over_the_extent_with_a_floor_of_one_pixel") {
  StarFrame frame = frameOf();
  frame.up = glm::dvec3(0.0, 3.0, 4.0);
  StarConstants constants = makeStarConstants(frame);
  CHECK(near(glm::length(glm::vec3(constants.up)), 1.0, 1e-6));
  CHECK(near(constants.up.y, 0.6, 1e-6));
  CHECK(near(constants.up.z, 0.8, 1e-6));
  CHECK(near(constants.pixel.x, 2.0 / 1920.0, 1e-9));
  CHECK(near(constants.pixel.y, 2.0 / 1080.0, 1e-9));
  CHECK(constants.pixel.z == 1920.0f);
  CHECK(constants.pixel.w == 1080.0f);
  frame.extent = {0, 0};
  constants = makeStarConstants(frame);
  CHECK(constants.pixel.x == 2.0f);
  CHECK(constants.pixel.y == 2.0f);
  CHECK(std::isfinite(constants.light.w));
}
