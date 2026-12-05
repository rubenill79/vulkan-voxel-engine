// What the ring pass reads, made with no GPU (Docs/adr/027-rings.md, sections C and D): the layout the shader reads by address, the camera's rays in the root's axes, the camera from the body
// in the body's radii with its height over the ring plane made in `double`, the pole, the way to the star, the light and the bands.

#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

#include <doctest/doctest.h>
#include <glm/gtc/quaternion.hpp>

#include "Rings/RingTypes.hpp"

using namespace rings;

namespace {

bool near(float actual, double expected, double tolerance = 1e-6) { return std::abs(static_cast<double>(actual) - expected) <= tolerance; }

bool near(glm::vec4 const &actual, glm::dvec3 const &expected, double tolerance = 1e-6) {
  return near(actual.x, expected.x, tolerance) && near(actual.y, expected.y, tolerance) && near(actual.z, expected.z, tolerance);
}

std::vector<universe::RingBand> twoBands() { return {universe::RingBand{7.5e7, 9.0e7, 0.25, 0.125}, universe::RingBand{1.2e8, 1.5e8, 2.0, 0.5}}; }

/** A body of radius 60,000 km, 600,000 km along -z from a camera of 60 degrees over a picture twice as wide as high; the pole and the way to the star are not unit vectors. */
RingFrame frameOf(std::vector<universe::RingBand> const &bands) {
  RingFrame frame;
  frame.camera.verticalFov = glm::radians(60.0f);
  frame.camera.nearPlane = 0.25f;
  frame.aspect = 2.0f;
  frame.extent = {800, 400};
  frame.offset = {1.2e8, -3.0e8, -6.0e8};
  frame.radius = 6.0e7;
  frame.pole = {0.0, 2.0, 0.0};
  frame.toStar = {3.0, -4.0, 0.0};
  frame.light = {3.0f, 2.0f, 1.0f};
  frame.bands = bands;
  return frame;
}

} // namespace

TEST_CASE("ring_constants_the_structures_have_the_layout_the_shader_reads") {
  CHECK(sizeof(RingConstants) == 384);
  CHECK(offsetof(RingConstants, rayY) == 16);
  CHECK(offsetof(RingConstants, rayZ) == 32);
  CHECK(offsetof(RingConstants, camera) == 48);
  CHECK(offsetof(RingConstants, normal) == 64);
  CHECK(offsetof(RingConstants, sun) == 80);
  CHECK(offsetof(RingConstants, light) == 96);
  CHECK(offsetof(RingConstants, pixel) == 112);
  CHECK(offsetof(RingConstants, bands) == 128);
  CHECK(sizeof(RingPush) == 16);
  CHECK(offsetof(RingPush, scene) == 8);
  CHECK(offsetof(RingPush, depth) == 12);
  CHECK(maxBands == 16);
  CHECK(maxSystems == 4);
}

TEST_CASE("ring_constants_the_body_the_camera_and_the_star_are_in_the_bodys_radii_and_unit_vectors") {
  std::vector<universe::RingBand> const bands = twoBands();
  RingConstants const c = makeRingConstants(frameOf(bands));
  double const tanHalf = std::tan(std::numbers::pi / 6.0);
  CHECK(near(c.rayX, {2.0 * tanHalf, 0.0, 0.0}));
  CHECK(c.rayX.w == 0.25f);
  // Vulkan's y is down: a pixel below the middle looks down.
  CHECK(near(c.rayY, {0.0, -tanHalf, 0.0}));
  CHECK(near(c.rayZ, {0.0, 0.0, -1.0}));
  CHECK(near(c.camera, {-2.0, 5.0, 10.0}, 1e-6));
  CHECK(near(c.camera.w, 5.0));
  CHECK(near(c.normal, {0.0, 1.0, 0.0}));
  CHECK(near(c.normal.w, 1.0 / 6.0e7, 1e-15));
  CHECK(near(c.sun, {0.6, -0.8, 0.0}));
  // The sine of the star over the plane, whichever side it is on.
  CHECK(near(c.sun.w, 0.8));
  CHECK(glm::vec3(c.light) == glm::vec3(3.0f, 2.0f, 1.0f));
  CHECK(c.light.w == 2.0f);
  CHECK(near(c.pixel.x, 2.0 / 800.0, 1e-9));
  CHECK(near(c.pixel.y, 2.0 / 400.0, 1e-9));
  CHECK(c.pixel.z == shadowReach);
  CHECK(near(c.bands[0].x, 1.25));
  CHECK(near(c.bands[0].y, 1.5));
  CHECK(c.bands[0].z == 0.25f);
  CHECK(c.bands[0].w == 0.125f);
  CHECK(near(c.bands[1].x, 2.0));
  CHECK(near(c.bands[1].y, 2.5));
  CHECK(c.bands[1].z == 2.0f);
  CHECK(c.bands[1].w == 0.5f);
  CHECK(c.bands[2] == glm::vec4(0.0f));
}

TEST_CASE("ring_constants_the_rays_are_the_cameras_turned_by_its_frames_turn_in_the_roots_axes") {
  std::vector<universe::RingBand> const bands = twoBands();
  RingFrame frame = frameOf(bands);
  frame.camera.orientation = glm::angleAxis(0.7, glm::normalize(glm::dvec3(0.3, 1.0, -0.2)));
  frame.frameToRoot = glm::angleAxis(1.9, glm::normalize(glm::dvec3(1.0, -0.4, 0.8)));
  RingConstants const c = makeRingConstants(frame);
  glm::dquat const turn = frame.frameToRoot * frame.camera.orientation;
  double const tanHalf = std::tan(std::numbers::pi / 6.0);
  CHECK(near(c.rayX, turn * glm::dvec3(2.0 * tanHalf, 0.0, 0.0)));
  CHECK(near(c.rayY, turn * glm::dvec3(0.0, -tanHalf, 0.0)));
  CHECK(near(c.rayZ, turn * glm::dvec3(0.0, 0.0, -1.0)));
  // The body's numbers are given in the root's axes and are not turned again.
  CHECK(near(c.normal, {0.0, 1.0, 0.0}));
  CHECK(near(c.camera, {-2.0, 5.0, 10.0}));
}

TEST_CASE("ring_constants_the_cameras_height_over_the_plane_is_made_in_double") {
  std::vector<universe::RingBand> const bands = twoBands();
  RingFrame frame = frameOf(bands);
  frame.pole = {1.0, 1.0, 0.0};
  // Ten thousand radii out, a thousandth of a radius over a tilted plane: a float's dot product of the float camera would lose it.
  glm::dvec3 const pole = glm::normalize(frame.pole);
  glm::dvec3 const along = glm::normalize(glm::dvec3(1.0, -1.0, 0.0));
  frame.offset = -(1.0e4 * along + 1.0e-3 * pole + glm::dvec3(0.0, 0.0, 0.3)) * frame.radius;
  RingConstants const c = makeRingConstants(frame);
  CHECK(near(c.camera.w, 1.0e-3, 1e-9));
}

TEST_CASE("ring_constants_no_more_bands_than_the_shader_reads_and_none_for_a_body_with_no_radius") {
  std::vector<universe::RingBand> many;
  for (int i = 0; i < 17; ++i) {
    many.push_back(universe::RingBand{6.0e7 + i * 1.0e6, 6.05e7 + i * 1.0e6, 1.0, 0.5});
  }
  RingConstants const full = makeRingConstants(frameOf(many));
  CHECK(full.light.w == 16.0f);
  CHECK(near(full.bands[15].x, (6.0e7 + 15.0e6) / 6.0e7));
  RingFrame none = frameOf(many);
  none.radius = 0.0;
  RingConstants const nothing = makeRingConstants(none);
  CHECK(nothing.light.w == 0.0f);
  CHECK(nothing.bands[0] == glm::vec4(0.0f));
  CHECK(nothing.camera == glm::vec4(0.0f));
  CHECK(near(nothing.rayZ, {0.0, 0.0, -1.0}));
  // Only the bands the frame names: the one past them, which is in the same array here, is not read.
  RingFrame two = frameOf(many);
  two.bands = std::span<universe::RingBand const>(many).first(2);
  RingConstants const some = makeRingConstants(two);
  CHECK(some.light.w == 2.0f);
  CHECK(some.bands[1] != glm::vec4(0.0f));
  CHECK(some.bands[2] == glm::vec4(0.0f));
  RingFrame flat = frameOf(many);
  flat.extent = {0, 0};
  RingConstants const smallest = makeRingConstants(flat);
  CHECK(smallest.pixel.x == 2.0f);
  CHECK(smallest.pixel.y == 2.0f);
}
