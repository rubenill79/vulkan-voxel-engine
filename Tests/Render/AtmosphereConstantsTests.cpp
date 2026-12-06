// What the atmosphere passes read, made with no GPU (Docs/adr/020-the-atmosphere.md, section D): the layout the shader reads by address, the description's units turned into the
// shader's (per megametre into per metre), the sun's illuminance in the scene's unit, the view ray's axes (Vulkan's y flip) and the horizon made from the height in `double`.

#include <cmath>
#include <cstddef>
#include <numbers>

#include <doctest/doctest.h>
#include <glm/gtc/quaternion.hpp>

#include "Atmosphere/AtmosphereTypes.hpp"

using namespace atmosphere;

namespace {

AtmosphereFrame earthFrame(double height) {
  AtmosphereFrame frame;
  frame.desc = earthAtmosphere();
  frame.planetRadius = 6371000.0;
  frame.cameraHeight = height;
  frame.sunDirection = glm::vec3(0.0f, 0.0f, 2.0f);
  frame.sunColor = glm::vec3(3.0f, 2.0f, 1.0f);
  frame.up = glm::dvec3(0.0, 1.0, 0.0);
  return frame;
}

} // namespace

TEST_CASE("atmosphere_constants_the_structures_have_the_layout_the_shader_reads") {
  CHECK(sizeof(AtmosphereConstants) == 272);
  CHECK(sizeof(AtmospherePush) == 32);
  CHECK(offsetof(AtmosphereConstants, rayleigh) == 0);
  CHECK(offsetof(AtmosphereConstants, shape) == 64);
  CHECK(offsetof(AtmosphereConstants, sun) == 96);
  CHECK(offsetof(AtmosphereConstants, up) == 128);
  CHECK(offsetof(AtmosphereConstants, rayZ) == 176);
  CHECK(offsetof(AtmosphereConstants, star) == 192);
  CHECK(offsetof(AtmosphereConstants, occluders) == 208);
  CHECK(offsetof(AtmospherePush, constants) == 0);
  CHECK(offsetof(AtmospherePush, transmittance) == 8);
  CHECK(offsetof(AtmospherePush, multiScatter) == 12);
  CHECK(offsetof(AtmospherePush, scene) == 16);
  CHECK(offsetof(AtmospherePush, depth) == 20);
  CHECK(offsetof(AtmospherePush, sampler) == 24);
}

TEST_CASE("atmosphere_constants_the_coefficients_are_per_metre_and_each_scale_is_beside_its_coefficient") {
  AtmosphereConstants const c = makeAtmosphereConstants(earthFrame(1500.0));
  CHECK(c.rayleigh.x == doctest::Approx(5.802e-6f).epsilon(1e-6));
  CHECK(c.rayleigh.y == doctest::Approx(13.558e-6f).epsilon(1e-6));
  CHECK(c.rayleigh.z == doctest::Approx(33.1e-6f).epsilon(1e-6));
  CHECK(c.rayleigh.w == 8000.0f);
  CHECK(c.mieScattering.x == doctest::Approx(3.996e-6f).epsilon(1e-6));
  CHECK(c.mieScattering.w == 1200.0f);
  CHECK(c.mieAbsorption.x == doctest::Approx(4.4e-6f).epsilon(1e-6));
  CHECK(c.mieAbsorption.w == doctest::Approx(0.8f));
  CHECK(c.ozone.x == doctest::Approx(0.650e-6f).epsilon(1e-6));
  CHECK(c.ozone.y == doctest::Approx(1.881e-6f).epsilon(1e-6));
  CHECK(c.ozone.z == doctest::Approx(0.085e-6f).epsilon(1e-6));
  CHECK(c.ozone.w == 25000.0f);
  CHECK(c.albedo.x == doctest::Approx(0.3f));
  CHECK(c.albedo.y == doctest::Approx(0.3f));
  CHECK(c.albedo.z == doctest::Approx(0.3f));
}

TEST_CASE("atmosphere_constants_the_shape_has_the_radius_the_top_the_height_and_the_ozone_half_width") {
  AtmosphereConstants const c = makeAtmosphereConstants(earthFrame(1500.0));
  CHECK(c.shape.x == 6371000.0f);
  CHECK(c.shape.y == 6431000.0f);
  CHECK(c.shape.z == 1500.0f);
  CHECK(c.shape.w == 15000.0f);

  AtmosphereFrame tall = earthFrame(1500.0);
  tall.planetRadius = 3.0e6;
  tall.desc.height = 100000.0;
  tall.desc.ozoneHalfWidth = 9000.0;
  AtmosphereConstants const t = makeAtmosphereConstants(tall);
  CHECK(t.shape.x == 3000000.0f);
  CHECK(t.shape.y == 3100000.0f);
  CHECK(t.shape.w == 9000.0f);
}

TEST_CASE("atmosphere_constants_a_camera_under_the_sphere_is_on_it") {
  AtmosphereConstants const under = makeAtmosphereConstants(earthFrame(-5000.0));
  AtmosphereConstants const on = makeAtmosphereConstants(earthFrame(0.0));
  CHECK(under.shape.z == 0.0f);
  CHECK(under.up == on.up);
}

TEST_CASE("atmosphere_constants_the_sun_is_a_unit_vector_and_its_illuminance_is_pi_times_the_scenes_colour") {
  AtmosphereFrame frame = earthFrame(100.0);
  AtmosphereConstants const c = makeAtmosphereConstants(frame);
  CHECK(c.sun.x == doctest::Approx(0.0f));
  CHECK(c.sun.y == doctest::Approx(0.0f));
  CHECK(c.sun.z == doctest::Approx(1.0f));
  CHECK(c.sun.w == doctest::Approx(0.004675f));
  float const pi = static_cast<float>(std::numbers::pi);
  CHECK(c.sunLight.x == doctest::Approx(3.0f * pi));
  CHECK(c.sunLight.y == doctest::Approx(2.0f * pi));
  CHECK(c.sunLight.z == doctest::Approx(1.0f * pi));
  CHECK(c.sunLight.w == 1.0f);
  frame.multipleScattering = false;
  CHECK(makeAtmosphereConstants(frame).sunLight.w == 0.0f);
}

TEST_CASE("atmosphere_constants_the_horizon_is_made_from_the_height_and_a_camera_two_metres_up_has_it_to_a_float") {
  double const radius = 6371000.0;
  for (double const height : {2.0, 100.0, 8848.0, 1.0e5, 3.0e7}) {
    AtmosphereConstants const c = makeAtmosphereConstants(earthFrame(height));
    double const expected = -std::sqrt(height * (2.0 * radius + height)) / (radius + height);
    CHECK(std::abs(static_cast<double>(c.up.w) - expected) <= std::abs(expected) * 2e-7);
    CHECK(c.up.w < 0.0f);
  }
  // On the ground the ray that touches the planet is level: no horizon below the camera's tangent plane.
  CHECK(std::abs(makeAtmosphereConstants(earthFrame(0.0)).up.w) == 0.0f);
  // Higher up the horizon is further below: more negative.
  CHECK(makeAtmosphereConstants(earthFrame(1.0e5)).up.w < makeAtmosphereConstants(earthFrame(1.0e3)).up.w);
}

TEST_CASE("atmosphere_constants_the_vertical_is_normalised_and_cast_last") {
  AtmosphereFrame frame = earthFrame(10.0);
  frame.up = glm::dvec3(3.0, 0.0, 4.0);
  AtmosphereConstants const c = makeAtmosphereConstants(frame);
  CHECK(c.up.x == doctest::Approx(0.6f));
  CHECK(c.up.y == doctest::Approx(0.0f));
  CHECK(c.up.z == doctest::Approx(0.8f));
}

TEST_CASE("atmosphere_constants_the_view_ray_spans_the_field_of_view_with_the_y_flip_and_the_cameras_axes") {
  AtmosphereFrame frame = earthFrame(10.0);
  frame.camera.verticalFov = static_cast<float>(std::numbers::pi / 2.0);
  frame.camera.nearPlane = 0.25f;
  frame.aspect = 2.0f;
  AtmosphereConstants c = makeAtmosphereConstants(frame);
  // A camera looking down -z with +x to the right and +y up: a pixel at the right edge of the image looks 45 degrees right at 90 degrees of field of view, twice as wide as it is high.
  CHECK(c.rayX.x == doctest::Approx(2.0f));
  CHECK(c.rayX.y == doctest::Approx(0.0f).epsilon(1e-6));
  CHECK(c.rayX.w == 0.25f);
  CHECK(c.rayY.y == doctest::Approx(-1.0f));
  CHECK(c.rayZ.z == doctest::Approx(-1.0f));

  // Turned a quarter turn about +y: the camera's -z becomes -x, and its +x becomes -z.
  frame.camera.orientation = glm::angleAxis(std::numbers::pi / 2.0, glm::dvec3(0.0, 1.0, 0.0));
  c = makeAtmosphereConstants(frame);
  CHECK(c.rayZ.x == doctest::Approx(-1.0f));
  CHECK(c.rayZ.z == doctest::Approx(0.0f).epsilon(1e-6));
  CHECK(c.rayX.z == doctest::Approx(-2.0f));
  CHECK(c.rayY.y == doctest::Approx(-1.0f));

  // A narrower field of view gives a smaller reach: tan(30 degrees) at 60 degrees.
  frame.camera.orientation = glm::dquat(1.0, 0.0, 0.0, 0.0);
  frame.camera.verticalFov = static_cast<float>(std::numbers::pi / 3.0);
  frame.aspect = 1.0f;
  c = makeAtmosphereConstants(frame);
  CHECK(c.rayX.x == doctest::Approx(static_cast<float>(std::tan(std::numbers::pi / 6.0))));
  CHECK(c.rayY.y == doctest::Approx(-static_cast<float>(std::tan(std::numbers::pi / 6.0))));
}

TEST_CASE("atmosphere_constants_take_the_named_spheres_in_order_up_to_four_and_the_disk_can_be_left_out") {
  AtmosphereFrame frame = earthFrame(10.0);
  frame.eclipse.star = glm::vec4(1.0f, 2.0f, 3.0f, 4.0f);
  for (std::size_t i = 0; i < scene::maxOccluders; ++i) {
    float const k = static_cast<float>(i + 1);
    frame.eclipse.occluders[i] = glm::vec4(k, 10.0f * k, 100.0f * k, 1000.0f * k);
  }
  AtmosphereConstants c = makeAtmosphereConstants(frame);
  CHECK(c.star == glm::vec4(1.0f, 2.0f, 3.0f, 4.0f));
  for (glm::vec4 const &occluder : c.occluders) {
    CHECK(occluder == glm::vec4(0.0f));
  }
  CHECK(c.sun.w == static_cast<float>(frame.desc.sunAngularRadius));

  // Bits 1, 3, 4, 6 and 7: the first four of them, closed up; the fifth is left out.
  frame.occluders = 0b11011010;
  c = makeAtmosphereConstants(frame);
  CHECK(c.occluders[0] == frame.eclipse.occluders[1]);
  CHECK(c.occluders[1] == frame.eclipse.occluders[3]);
  CHECK(c.occluders[2] == frame.eclipse.occluders[4]);
  CHECK(c.occluders[3] == frame.eclipse.occluders[6]);
  // The first and the last of the frame's places count too.
  frame.occluders = 0b10000001;
  c = makeAtmosphereConstants(frame);
  CHECK(c.occluders[0] == frame.eclipse.occluders[0]);
  CHECK(c.occluders[1] == frame.eclipse.occluders[7]);
  CHECK(c.occluders[2] == glm::vec4(0.0f));

  // A sphere with no radius is not taken, so that the list the shader reads ends where it should.
  frame.eclipse.occluders[3].w = 0.0f;
  frame.occluders = 0b00001010;
  c = makeAtmosphereConstants(frame);
  CHECK(c.occluders[0] == frame.eclipse.occluders[1]);
  CHECK(c.occluders[1] == glm::vec4(0.0f));
  frame.occluders = 0b00001000;
  c = makeAtmosphereConstants(frame);
  CHECK(c.occluders[0] == glm::vec4(0.0f));

  frame.sunDisk = false;
  c = makeAtmosphereConstants(frame);
  CHECK(c.sun.w == 0.0f);
  CHECK(glm::vec3(c.sun) == glm::vec3(0.0f, 0.0f, 1.0f));
}
