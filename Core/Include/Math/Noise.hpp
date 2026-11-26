#pragma once

#include <array>
#include <cmath>
#include <cstdint>

#include "Math/Hash.hpp"
#include "Math/Integer.hpp"
#include "Math/Scalar.hpp"

/**
 * @brief Coherent noise for the world generator: a pure function of the position and a seed, the same bits on every
 * machine, so any part of the world can be generated on its own, in any order, on any thread.
 *
 * The positions are `double`. A planet is tens of thousands of kilometres across, and a `float` has a resolution of 4 m
 * at 40,000 km: noise sampled at a `float` position would step. A `double` has well under a micrometre there. The lattice
 * cell a position is in is an `int64_t`, and only the fraction inside the cell, which is between 0 and 1, is a `float`:
 * that is all the precision the interpolation needs, and it is what keeps the speed of single-precision code.
 *
 * The functions are ports of the first noise code (`vibe-coded`'s `Noise.hpp`): the same lattice of gradients for a
 * seed, the same formulas in the same order, so for a position that a `float` can hold they give bit for bit the same
 * numbers (the tests have values taken from that code). Only exact operations are used, and no fused multiply-add.
 *
 * Keep positions within about +-2^52 of the origin; the integer cell saturates beyond +-2^63, and the answer there is
 * the same everywhere but is not noise.
 */
namespace math::noise {

namespace detail {

// Sixteen unit gradients around the circle.
inline constexpr std::array<std::array<float, 2>, 16> gradients2 = {{
    {1.0f, 0.0f},
    {0.9238795f, 0.3826834f},
    {0.7071068f, 0.7071068f},
    {0.3826834f, 0.9238795f},
    {0.0f, 1.0f},
    {-0.3826834f, 0.9238795f},
    {-0.7071068f, 0.7071068f},
    {-0.9238795f, 0.3826834f},
    {-1.0f, 0.0f},
    {-0.9238795f, -0.3826834f},
    {-0.7071068f, -0.7071068f},
    {-0.3826834f, -0.9238795f},
    {0.0f, -1.0f},
    {0.3826834f, -0.9238795f},
    {0.7071068f, -0.7071068f},
    {0.9238795f, -0.3826834f},
}};

// The twelve directions from the middle of a cube to the middle of its edges, four of them repeated.
inline constexpr std::array<std::array<float, 3>, 16> gradients3 = {{
    {1.0f, 1.0f, 0.0f},
    {-1.0f, 1.0f, 0.0f},
    {1.0f, -1.0f, 0.0f},
    {-1.0f, -1.0f, 0.0f},
    {1.0f, 0.0f, 1.0f},
    {-1.0f, 0.0f, 1.0f},
    {1.0f, 0.0f, -1.0f},
    {-1.0f, 0.0f, -1.0f},
    {0.0f, 1.0f, 1.0f},
    {0.0f, -1.0f, 1.0f},
    {0.0f, 1.0f, -1.0f},
    {0.0f, -1.0f, -1.0f},
    {1.0f, 1.0f, 0.0f},
    {-1.0f, 1.0f, 0.0f},
    {0.0f, -1.0f, 1.0f},
    {0.0f, -1.0f, -1.0f},
}};

// The cell after this one. It wraps where a signed `+ 1` would overflow, which is undefined, for a position beyond what a
// cell can hold (floorToInt64 saturates there): the answer is nonsense as noise, but it is the same on every machine.
constexpr std::int64_t nextCell(std::int64_t cell) noexcept {
  return static_cast<std::int64_t>(static_cast<std::uint64_t>(cell) + 1u);
}

} // namespace detail

/**
 * @brief Gradient (Perlin) noise on a plane: smooth, with features about one unit across.
 * @param seed Which noise.
 * @return A value from about -1 to 1, mostly within a third of that. Exactly 0 at every whole-number position.
 */
inline float gradient(double x, double y, std::uint32_t seed) noexcept {
  std::int64_t const x0 = floorToInt64(x);
  std::int64_t const y0 = floorToInt64(y);
  float const fx = static_cast<float>(x - static_cast<double>(x0));
  float const fy = static_cast<float>(y - static_cast<double>(y0));
  auto const corner = [seed](std::int64_t ix, std::int64_t iy, float dx, float dy) noexcept {
    auto const &g = detail::gradients2[hash(ix, iy, seed) & 15u];
    return g[0] * dx + g[1] * dy;
  };
  float const u = smootherStep(fx);
  float const v = smootherStep(fy);
  std::int64_t const x1 = detail::nextCell(x0);
  std::int64_t const y1 = detail::nextCell(y0);
  float const bottom = mix(corner(x0, y0, fx, fy), corner(x1, y0, fx - 1.0f, fy), u);
  float const top = mix(corner(x0, y1, fx, fy - 1.0f), corner(x1, y1, fx - 1.0f, fy - 1.0f), u);
  return mix(bottom, top, v) * 1.4142f;
}

/**
 * @brief What a 3D gradient takes from a position's x and y alone: the fractions, their fades and the four hashes of the corners of the cell's column, without the
 * height. A caller that samples many heights over one (x, y) (a column of a voxel world, a batch of the generation graph) makes it once and asks `gradient3At` for each
 * height. `gradient3At(gradient3Plane(x, y, seed), z)` is `gradient(x, y, z, seed)` to the bit: the same operations in the same order, written in two parts. It is a
 * second spelling of the formula, so a test holds the two against each other (`Tests/Math/NoiseTests.cpp`), on ordinary and hostile positions; the one-piece `gradient`
 * stays as it was because clang's code for a loop over many heights of it is faster than for this one (235 ms against 277 for spike S3's generator, measured), and the
 * hand-written generators are the reference that the generation graph is measured against.
 */
struct Gradient3Plane {
  /** The fraction of x and of y in their cells, and each minus one (the offset to the next corner). */
  float fx0 = 0.0f;
  float fx1 = 0.0f;
  float fy0 = 0.0f;
  float fy1 = 0.0f;
  /** The fades of the two fractions. */
  float u = 0.0f;
  float v = 0.0f;
  /** `hashPlane` at the corners (x0, y0), (x1, y0), (x0, y1) and (x1, y1) of the column. */
  std::array<std::uint32_t, 4> corners{};
};

/** @brief The part of `gradient(x, y, z, seed)` that does not depend on z. */
inline Gradient3Plane gradient3Plane(double x, double y, std::uint32_t seed) noexcept {
  std::int64_t const x0 = floorToInt64(x);
  std::int64_t const y0 = floorToInt64(y);
  float const fx = static_cast<float>(x - static_cast<double>(x0));
  float const fy = static_cast<float>(y - static_cast<double>(y0));
  std::int64_t const x1 = detail::nextCell(x0);
  std::int64_t const y1 = detail::nextCell(y0);
  Gradient3Plane plane;
  plane.fx0 = fx;
  plane.fx1 = fx - 1.0f;
  plane.fy0 = fy;
  plane.fy1 = fy - 1.0f;
  plane.u = smootherStep(fx);
  plane.v = smootherStep(fy);
  plane.corners = {math::detail::hashPlane(x0, y0, seed), math::detail::hashPlane(x1, y0, seed), math::detail::hashPlane(x0, y1, seed),
                   math::detail::hashPlane(x1, y1, seed)};
  return plane;
}

/** @brief The rest of `gradient(x, y, z, seed)`: the height's share, given what `gradient3Plane(x, y, seed)` made. */
inline float gradient3At(Gradient3Plane const &plane, double z) noexcept {
  std::int64_t const z0 = floorToInt64(z);
  float const fz = static_cast<float>(z - static_cast<double>(z0));
  float const w = smootherStep(fz);
  std::int64_t const z1 = detail::nextCell(z0);
  float const fz1 = fz - 1.0f;
  auto const corner = [&plane](std::size_t which, std::int64_t iz, float dx, float dy, float dz) noexcept {
    auto const &g = detail::gradients3[math::detail::hashWithHeight(plane.corners[which], iz) & 15u];
    return g[0] * dx + g[1] * dy + g[2] * dz;
  };
  float const lowerBottom = mix(corner(0, z0, plane.fx0, plane.fy0, fz), corner(1, z0, plane.fx1, plane.fy0, fz), plane.u);
  float const lowerTop = mix(corner(2, z0, plane.fx0, plane.fy1, fz), corner(3, z0, plane.fx1, plane.fy1, fz), plane.u);
  float const upperBottom = mix(corner(0, z1, plane.fx0, plane.fy0, fz1), corner(1, z1, plane.fx1, plane.fy0, fz1), plane.u);
  float const upperTop = mix(corner(2, z1, plane.fx0, plane.fy1, fz1), corner(3, z1, plane.fx1, plane.fy1, fz1), plane.u);
  return mix(mix(lowerBottom, lowerTop, plane.v), mix(upperBottom, upperTop, plane.v), w);
}

/**
 * @brief Gradient (Perlin) noise in space: smooth, with features about one unit across.
 * @param seed Which noise.
 * @return A value from about -1 to 1, mostly within a third of that. Exactly 0 at every whole-number position.
 */
inline float gradient(double x, double y, double z, std::uint32_t seed) noexcept {
  std::int64_t const x0 = floorToInt64(x);
  std::int64_t const y0 = floorToInt64(y);
  std::int64_t const z0 = floorToInt64(z);
  float const fx = static_cast<float>(x - static_cast<double>(x0));
  float const fy = static_cast<float>(y - static_cast<double>(y0));
  float const fz = static_cast<float>(z - static_cast<double>(z0));
  auto const corner = [seed](std::int64_t ix, std::int64_t iy, std::int64_t iz, float dx, float dy, float dz) noexcept {
    auto const &g = detail::gradients3[hash(ix, iy, iz, seed) & 15u];
    return g[0] * dx + g[1] * dy + g[2] * dz;
  };
  float const u = smootherStep(fx);
  float const v = smootherStep(fy);
  float const w = smootherStep(fz);
  std::int64_t const x1 = detail::nextCell(x0);
  std::int64_t const y1 = detail::nextCell(y0);
  std::int64_t const z1 = detail::nextCell(z0);
  auto const plane = [&](std::int64_t cellZ, float offsetZ) noexcept {
    float const bottom = mix(corner(x0, y0, cellZ, fx, fy, offsetZ), corner(x1, y0, cellZ, fx - 1.0f, fy, offsetZ), u);
    float const top = mix(corner(x0, y1, cellZ, fx, fy - 1.0f, offsetZ), corner(x1, y1, cellZ, fx - 1.0f, fy - 1.0f, offsetZ), u);
    return mix(bottom, top, v);
  };
  return mix(plane(z0, fz), plane(z1, fz - 1.0f), w);
}

/**
 * @brief Layers of noise on a plane, each twice as fine and half as strong as the one before.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from about -1 to 1.
 */
inline float fractal(double x, double y, int octaves, std::uint32_t seed) noexcept {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  double frequency = 1.0;
  for (int i = 0; i < octaves; ++i) {
    sum += amplitude * gradient(x * frequency, y * frequency, seed + static_cast<std::uint32_t>(i) * 101u);
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0;
  }
  return sum / total;
}

/**
 * @brief Like fractal() but folded into sharp ridges.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from 0 (valleys) to 1 (crests).
 */
inline float ridged(double x, double y, int octaves, std::uint32_t seed) noexcept {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  double frequency = 1.0;
  for (int i = 0; i < octaves; ++i) {
    float const ridge =
        1.0f - std::fabs(gradient(x * frequency, y * frequency, seed + static_cast<std::uint32_t>(i) * 131u));
    sum += amplitude * ridge * ridge;
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0;
  }
  return sum / total;
}

/**
 * @brief Layers of noise in space, each twice as fine and half as strong as the one before: `fractal(x, y, octaves, seed)` with a third coordinate. The octaves are
 * added in the order of the 2D code (the same frequency, amplitude and seed steps), so with one octave this is exactly `gradient(x, y, z, seed)`.
 *
 * It exists for a planet (Docs/adr/015-far-terrain-on-a-sphere.md): the surface of a sphere sampled at its 3D point has no seam at the edges of a cube and no
 * pinch at the poles, where noise of two coordinates has both. Written for this engine: no `vibe-coded` code to match.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from about -1 to 1 (the 3D gradient itself reaches a hair over 1).
 */
inline float fractal(double x, double y, double z, int octaves, std::uint32_t seed) noexcept {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  double frequency = 1.0;
  for (int i = 0; i < octaves; ++i) {
    sum += amplitude * gradient(x * frequency, y * frequency, z * frequency, seed + static_cast<std::uint32_t>(i) * 101u);
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0;
  }
  return sum / total;
}

/**
 * @brief Like the 3D fractal() but folded into sharp ridges: `ridged(x, y, octaves, seed)` with a third coordinate, in the order of the 2D code.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from 0 (valleys) to 1 (crests).
 */
inline float ridged(double x, double y, double z, int octaves, std::uint32_t seed) noexcept {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  double frequency = 1.0;
  for (int i = 0; i < octaves; ++i) {
    float const ridge =
        1.0f - std::fabs(gradient(x * frequency, y * frequency, z * frequency, seed + static_cast<std::uint32_t>(i) * 131u));
    sum += amplitude * ridge * ridge;
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0;
  }
  return sum / total;
}

} // namespace math::noise
