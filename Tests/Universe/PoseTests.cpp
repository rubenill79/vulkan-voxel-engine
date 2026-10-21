#include <bit>
#include <cmath>
#include <cstdint>

#include <doctest/doctest.h>
#include "Math/Random.hpp"
#include "Support/PoseReference.hpp"
#include "Universe/Pose.hpp"

namespace {

using universe::Pose;

glm::dvec3 randomUnitVector(math::Stream &stream) {
  glm::dvec3 v{stream.nextNormalDouble(), stream.nextNormalDouble(), stream.nextNormalDouble()};
  return v / std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
}

glm::dquat randomRotation(math::Stream &stream) {
  return universe::axisAngle(randomUnitVector(stream), (stream.nextDouble() * 2.0 - 1.0) * 6.283185307179586);
}

glm::dvec3 randomVector(math::Stream &stream, double size) {
  return {(stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size, (stream.nextDouble() * 2.0 - 1.0) * size};
}

double length(glm::dvec3 const &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

double distanceBetween(glm::dvec3 const &a, glm::dvec3 const &b) { return length(a - b); }

std::uint64_t bitsOf(double value) { return std::bit_cast<std::uint64_t>(value); }

} // namespace

TEST_CASE("the_cross_product_follows_the_right_hand_rule_and_changes_sign_when_swapped_to_the_bit") {
  CHECK(universe::crossProduct({1, 0, 0}, {0, 1, 0}) == glm::dvec3{0, 0, 1});
  CHECK(universe::crossProduct({0, 1, 0}, {0, 0, 1}) == glm::dvec3{1, 0, 0});
  CHECK(universe::crossProduct({0, 0, 1}, {1, 0, 0}) == glm::dvec3{0, 1, 0});
  CHECK(universe::crossProduct({2, 3, 4}, {2, 3, 4}) == glm::dvec3{0, 0, 0});
  math::Stream stream(71, 1);
  for (int i = 0; i < 1'000; ++i) {
    glm::dvec3 const a = randomVector(stream, 1e3);
    glm::dvec3 const b = randomVector(stream, 1e3);
    glm::dvec3 const ab = universe::crossProduct(a, b);
    glm::dvec3 const ba = universe::crossProduct(b, a);
    CHECK(bitsOf(ab.x) == bitsOf(-ba.x));
    CHECK(bitsOf(ab.y) == bitsOf(-ba.y));
    CHECK(bitsOf(ab.z) == bitsOf(-ba.z));
  }
}

TEST_CASE("the_identity_pose_leaves_a_point_as_it_is_to_the_bit") {
  Pose const identity;
  glm::dvec3 const p{1.5, -2.25e7, 3.0e-9};
  glm::dvec3 const q = universe::apply(identity, p);
  CHECK(bitsOf(q.x) == bitsOf(p.x));
  CHECK(bitsOf(q.y) == bitsOf(p.y));
  CHECK(bitsOf(q.z) == bitsOf(p.z));
  glm::dvec3 const r = universe::applyInverse(identity, p);
  CHECK(bitsOf(r.x) == bitsOf(p.x));
  CHECK(bitsOf(r.y) == bitsOf(p.y));
  CHECK(bitsOf(r.z) == bitsOf(p.z));
}

TEST_CASE("a_turn_about_an_axis_follows_the_right_hand_rule") {
  glm::dquat const quarter = universe::axisAngle({0, 0, 1}, 0x1.921fb54442d18p+0); // pi/2 about z
  glm::dvec3 const turned = universe::rotate(quarter, {1, 0, 0});
  CHECK(turned.x == doctest::Approx(0.0).scale(1.0).epsilon(1e-15));
  CHECK(turned.y == doctest::Approx(1.0).epsilon(1e-15));
  CHECK(turned.z == 0.0);
  glm::dvec3 const half = universe::rotate(universe::axisAngle({1, 0, 0}, 0x1.921fb54442d18p+1), {0, 1, 0}); // pi about x
  CHECK(half.y == doctest::Approx(-1.0).epsilon(1e-15));
  CHECK(half.z == doctest::Approx(0.0).scale(1.0).epsilon(1e-15));
  // The angle 0 is the identity, exactly.
  glm::dquat const none = universe::axisAngle({0, 1, 0}, 0.0);
  CHECK(none.w == 1.0);
  CHECK(none.x == 0.0);
  CHECK(none.y == 0.0);
  CHECK(none.z == 0.0);
}

TEST_CASE("a_quaternion_made_by_axis_angle_has_length_one_to_a_few_ulps") {
  math::Stream stream(71, 2);
  for (int i = 0; i < 2'000; ++i) {
    glm::dquat const q = randomRotation(stream);
    double const squared = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    CHECK(std::fabs(squared - 1.0) < 1e-15);
  }
  glm::dquat const unit = universe::normalized({3.0, 0.0, 4.0, 0.0});
  CHECK(unit.w == doctest::Approx(0.6).epsilon(1e-15));
  CHECK(unit.y == doctest::Approx(0.8).epsilon(1e-15)); // (the constructor takes w first: w = 3, y = 4)
  CHECK(unit.x == 0.0);
  CHECK(unit.z == 0.0);
  // All four parts at once: each is divided by the length of the whole.
  glm::dquat const general = universe::normalized({1.0, 2.0, 3.0, 4.0}); // w = 1, x = 2, y = 3, z = 4
  double const norm = std::sqrt(30.0);
  CHECK(general.w == doctest::Approx(1.0 / norm).epsilon(1e-15));
  CHECK(general.x == doctest::Approx(2.0 / norm).epsilon(1e-15));
  CHECK(general.y == doctest::Approx(3.0 / norm).epsilon(1e-15));
  CHECK(general.z == doctest::Approx(4.0 / norm).epsilon(1e-15));
}

TEST_CASE("rotating_a_vector_is_within_a_few_ulps_of_the_exact_rotation") {
  math::Stream stream(71, 3);
  double worst = 0.0;
  for (int i = 0; i < 20'000; ++i) {
    glm::dquat const q = randomRotation(stream);
    glm::dvec3 const v = randomVector(stream, 1e7);
    glm::dvec3 const got = universe::rotate(q, v);
    reference::Vec const exact = reference::rotate(reference::toUnitQuat(q), reference::toVec(v));
    double const error = reference::distance(got, exact);
    worst = std::fmax(worst, error / length(v));
    CHECK(error < 4e-15 * length(v));
  }
  MESSAGE("worst error of rotate, relative to the vector: ", worst);
}

TEST_CASE("the_product_of_quaternions_is_the_turn_of_the_second_then_the_first") {
  math::Stream stream(71, 4);
  bool differs = false;
  for (int i = 0; i < 5'000; ++i) {
    glm::dquat const a = randomRotation(stream);
    glm::dquat const b = randomRotation(stream);
    glm::dvec3 const v = randomVector(stream, 1e3);
    glm::dvec3 const together = universe::rotate(universe::multiply(a, b), v);
    glm::dvec3 const apart = universe::rotate(a, universe::rotate(b, v));
    CHECK(distanceBetween(together, apart) < 1e-11);
    glm::dvec3 const swapped = universe::rotate(universe::multiply(b, a), v);
    differs = differs || distanceBetween(together, swapped) > 1.0;
  }
  CHECK(differs); // (turns do not commute: a product that was symmetric would be a mistake)
}

TEST_CASE("the_conjugate_undoes_a_rotation_and_the_inverse_pose_undoes_a_pose") {
  math::Stream stream(71, 5);
  for (int i = 0; i < 5'000; ++i) {
    Pose const pose{randomVector(stream, 1e9), randomRotation(stream)};
    glm::dvec3 const p = randomVector(stream, 1e4);
    glm::dvec3 const back = universe::rotate(universe::conjugate(pose.orientation), universe::rotate(pose.orientation, p));
    CHECK(distanceBetween(back, p) < 1e-14 * length(p)); // (1.1e-15 of the vector measured)
    // The pose is at 1e9 m: the rotation of its position has an error of a few ULPs of that, and the round trip keeps it.
    double const scale = length(pose.position) + length(p);
    glm::dvec3 const there = universe::apply(pose, p);
    CHECK(distanceBetween(universe::applyInverse(pose, there), p) < 1e-14 * scale);
    Pose const undo = universe::inverse(pose);
    CHECK(distanceBetween(universe::apply(undo, there), p) < 1e-14 * scale);
    CHECK(distanceBetween(universe::apply(undo, pose.position), glm::dvec3{0.0}) < 1e-14 * scale);
  }
}

TEST_CASE("a_composed_pose_is_the_inner_pose_then_the_outer_one") {
  math::Stream stream(71, 6);
  double worst = 0.0;
  for (int i = 0; i < 5'000; ++i) {
    Pose const outer{randomVector(stream, 1e6), randomRotation(stream)};
    Pose const inner{randomVector(stream, 1e3), randomRotation(stream)};
    glm::dvec3 const p = randomVector(stream, 1e2);
    glm::dvec3 const together = universe::apply(universe::compose(outer, inner), p);
    glm::dvec3 const apart = universe::apply(outer, universe::apply(inner, p));
    worst = std::fmax(worst, distanceBetween(together, apart));
    CHECK(distanceBetween(together, apart) < 1e-8);
    reference::Vec const exact = reference::apply(reference::toPose(outer), reference::apply(reference::toPose(inner), reference::toVec(p)));
    CHECK(reference::distance(together, exact) < 1e-8);
  }
  MESSAGE("worst difference between one composed pose and two applications: ", worst, " m at 1e6 m");
  // Composing is not commutative, and the identity is neutral.
  Pose const a{{1, 2, 3}, universe::axisAngle({0, 0, 1}, 1.0)};
  Pose const b{{4, 5, 6}, universe::axisAngle({1, 0, 0}, 0.5)};
  CHECK(distanceBetween(universe::compose(a, b).position, universe::compose(b, a).position) > 1.0);
  Pose const same = universe::compose(Pose{}, a);
  CHECK(bitsOf(same.position.x) == bitsOf(a.position.x));
  CHECK(bitsOf(same.orientation.w) == bitsOf(a.orientation.w));
  CHECK(bitsOf(same.orientation.z) == bitsOf(a.orientation.z));
}
