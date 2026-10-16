#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include <doctest/doctest.h>
#include <glm/glm.hpp>
#include "Math/Random.hpp"
#include "Math/Scalar.hpp"

namespace {

// Equal as bits, except that any NaN equals any NaN (the two sides compute the same way, but say nothing about payloads).
bool sameFloat(float a, float b) {
  if (a != a && b != b) {
    return true;
  }
  return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
}

bool sameDouble(double a, double b) {
  if (a != a && b != b) {
    return true;
  }
  return std::bit_cast<std::uint64_t>(a) == std::bit_cast<std::uint64_t>(b);
}

// Numbers that find the edges: zeros of both signs, ones, tiny, huge, infinities, NaN.
std::vector<float> awkwardFloats() {
  float const inf = std::numeric_limits<float>::infinity();
  return {0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 2.0f, 1e-30f, -1e-30f, 1e30f, -1e30f,
          std::numeric_limits<float>::denorm_min(), std::numeric_limits<float>::max(), inf, -inf,
          std::numeric_limits<float>::quiet_NaN()};
}

} // namespace

TEST_CASE("min_max_and_clamp_are_glms_for_floats_including_the_awkward_ones") {
  std::vector<float> const values = awkwardFloats();
  for (float const x : values) {
    for (float const y : values) {
      CAPTURE(x);
      CAPTURE(y);
      CHECK(sameFloat(math::min(x, y), glm::min(x, y)));
      CHECK(sameFloat(math::max(x, y), glm::max(x, y)));
      for (float const z : values) {
        CHECK(sameFloat(math::clamp(x, y, z), glm::clamp(x, y, z)));
      }
    }
  }
}

TEST_CASE("min_and_max_with_a_nan_give_the_first_argument_not_the_number") {
  // `std::fmin(NaN, 1)` is 1; these are `(y < x) ? y : x`, so a NaN second argument leaves the first, and a NaN first
  // argument stays. The point is that the rule is fixed, whatever it is.
  float const nan = std::numeric_limits<float>::quiet_NaN();
  CHECK(math::min(1.0f, nan) == 1.0f);
  CHECK(math::max(1.0f, nan) == 1.0f);
  CHECK(math::min(nan, 1.0f) != math::min(nan, 1.0f)); // NaN
  CHECK(math::max(nan, 1.0f) != math::max(nan, 1.0f)); // NaN
}

TEST_CASE("mix_and_smoothstep_are_glms_bit_for_bit") {
  math::Stream stream(31337);
  for (int i = 0; i < 200'000; ++i) {
    float const a = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    float const b = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    float const t = static_cast<float>(stream.nextDouble() * 3.0 - 1.0);
    CAPTURE(a);
    CAPTURE(b);
    CAPTURE(t);
    CHECK(sameFloat(math::mix(a, b, t), glm::mix(a, b, t)));
    CHECK(sameFloat(math::smoothstep(a, b, t * 10.0f), glm::smoothstep(a, b, t * 10.0f)));
    double const da = static_cast<double>(a) * 1.0000001;
    double const db = static_cast<double>(b) - 0.1;
    double const dt = static_cast<double>(t);
    CHECK(sameDouble(math::mix(da, db, dt), glm::mix(da, db, dt)));
    CHECK(sameDouble(math::smoothstep(da, db, dt * 10.0), glm::smoothstep(da, db, dt * 10.0)));
  }
  for (float const x : awkwardFloats()) {
    for (float const y : awkwardFloats()) {
      CHECK(sameFloat(math::mix(x, y, 0.25f), glm::mix(x, y, 0.25f)));
      CHECK(sameFloat(math::smoothstep(x, y, 0.5f), glm::smoothstep(x, y, 0.5f)));
    }
  }
}

TEST_CASE("mix_is_exact_at_both_ends") {
  math::Stream stream(5);
  for (int i = 0; i < 10'000; ++i) {
    float const a = static_cast<float>(stream.nextDouble() * 2000.0 - 1000.0);
    float const b = static_cast<float>(stream.nextDouble() * 2000.0 - 1000.0);
    CHECK(math::mix(a, b, 0.0f) == a);
    CHECK(math::mix(a, b, 1.0f) == b);
  }
}

TEST_CASE("smoother_step_has_the_values_of_perlins_curve") {
  CHECK(math::smootherStep(0.0f) == 0.0f);
  CHECK(math::smootherStep(1.0f) == 1.0f);
  CHECK(math::smootherStep(0.5f) == 0.5f);
  CHECK(math::smootherStep(0.25f) == 0.103515625f); // 6/1024 - 15/256 + 10/64, all exact in binary
  CHECK(math::smootherStep(0.75f) == 0.896484375f);
  CHECK(math::smootherStep(0.0) == 0.0);
  CHECK(math::smootherStep(1.0) == 1.0);
}
