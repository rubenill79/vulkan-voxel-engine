#pragma once

#include <array>
#include <cmath>
#include <cstdint>

#include <glm/glm.hpp>

/**
 * @brief Hashing and coherent noise for the world generator.
 *
 * Everything here is a pure function of the position and a seed, so any part of the world can be generated on
 * its own, in any order, on any thread, and always comes out the same.
 */
namespace noise {

/**
 * @brief Scramble 32 bits thoroughly (the finalizer of MurmurHash3).
 * @param value Any number.
 * @return A number that looks unrelated to `value`.
 */
inline uint32_t scramble(uint32_t value) {
  value ^= value >> 16;
  value *= 0x85ebca6bu;
  value ^= value >> 13;
  value *= 0xc2b2ae35u;
  value ^= value >> 16;
  return value;
}

/**
 * @brief Hash a position on a plane.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param seed Different seeds give unrelated results.
 * @return A well-mixed 32-bit number.
 */
inline uint32_t hash(int x, int y, uint32_t seed) {
  return scramble(static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                  scramble(seed * 2246822519u + 0x9e3779b9u));
}

/**
 * @brief Hash a position in space.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param z The z coordinate.
 * @param seed Different seeds give unrelated results.
 * @return A well-mixed 32-bit number.
 */
inline uint32_t hash(int x, int y, int z, uint32_t seed) {
  return scramble(static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u +
                  static_cast<uint32_t>(z) * 3266489917u + scramble(seed * 2246822519u + 0x9e3779b9u));
}

/**
 * @brief Turn a hash into a number.
 * @param value A hash.
 * @return A number from 0 up to (not including) 1.
 */
inline float toUnit(uint32_t value) {
  return static_cast<float>(value >> 8) * (1.0f / 16777216.0f);
}

/**
 * @brief A random number for a position on a plane.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param seed Different seeds give unrelated results.
 * @return A number from 0 up to (not including) 1.
 */
inline float unit(int x, int y, uint32_t seed) {
  return toUnit(hash(x, y, seed));
}

inline float smootherStep(float t) {
  return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

/**
 * @brief Gradient (Perlin) noise on a plane: smooth, with features about one unit across.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param seed Which noise.
 * @return A value from about -1 to 1, mostly within a third of that.
 */
inline float gradient(float x, float y, uint32_t seed) {
  // Sixteen unit gradients around the circle.
  static constexpr std::array<std::array<float, 2>, 16> GRADIENTS = {{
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

  int x0 = static_cast<int>(std::floor(x));
  int y0 = static_cast<int>(std::floor(y));
  float fx = x - static_cast<float>(x0);
  float fy = y - static_cast<float>(y0);
  auto corner = [&](int ix, int iy, float dx, float dy) {
    auto const &g = GRADIENTS[hash(ix, iy, seed) & 15u];
    return g[0] * dx + g[1] * dy;
  };
  float u = smootherStep(fx);
  float v = smootherStep(fy);
  float bottom = glm::mix(corner(x0, y0, fx, fy), corner(x0 + 1, y0, fx - 1.0f, fy), u);
  float top = glm::mix(corner(x0, y0 + 1, fx, fy - 1.0f), corner(x0 + 1, y0 + 1, fx - 1.0f, fy - 1.0f), u);
  return glm::mix(bottom, top, v) * 1.4142f;
}

/**
 * @brief Gradient (Perlin) noise in space: smooth, with features about one unit across.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param z The z coordinate.
 * @param seed Which noise.
 * @return A value from about -1 to 1, mostly within a third of that.
 */
inline float gradient(float x, float y, float z, uint32_t seed) {
  // The twelve directions from the middle of a cube to the middle of its edges, four of them repeated.
  static constexpr std::array<std::array<float, 3>, 16> GRADIENTS = {{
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

  int x0 = static_cast<int>(std::floor(x));
  int y0 = static_cast<int>(std::floor(y));
  int z0 = static_cast<int>(std::floor(z));
  float fx = x - static_cast<float>(x0);
  float fy = y - static_cast<float>(y0);
  float fz = z - static_cast<float>(z0);
  auto corner = [&](int ix, int iy, int iz, float dx, float dy, float dz) {
    auto const &g = GRADIENTS[hash(ix, iy, iz, seed) & 15u];
    return g[0] * dx + g[1] * dy + g[2] * dz;
  };
  float u = smootherStep(fx);
  float v = smootherStep(fy);
  float w = smootherStep(fz);
  auto plane = [&](int dz, float offsetZ) {
    float bottom = glm::mix(corner(x0, y0, z0 + dz, fx, fy, offsetZ),
                            corner(x0 + 1, y0, z0 + dz, fx - 1.0f, fy, offsetZ), u);
    float top = glm::mix(corner(x0, y0 + 1, z0 + dz, fx, fy - 1.0f, offsetZ),
                         corner(x0 + 1, y0 + 1, z0 + dz, fx - 1.0f, fy - 1.0f, offsetZ), u);
    return glm::mix(bottom, top, v);
  };
  return glm::mix(plane(0, fz), plane(1, fz - 1.0f), w);
}

/**
 * @brief Layers of noise on a plane, each twice as fine and half as strong as the one before.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from about -1 to 1.
 */
inline float fractal(float x, float y, int octaves, uint32_t seed) {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  float frequency = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    sum += amplitude * gradient(x * frequency, y * frequency, seed + static_cast<uint32_t>(i) * 101u);
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0f;
  }
  return sum / total;
}

/**
 * @brief Like fractal() but folded into sharp ridges.
 * @param x The x coordinate.
 * @param y The y coordinate.
 * @param octaves How many layers.
 * @param seed Which noise.
 * @return A value from 0 (valleys) to 1 (crests).
 */
inline float ridged(float x, float y, int octaves, uint32_t seed) {
  float sum = 0.0f;
  float amplitude = 1.0f;
  float total = 0.0f;
  float frequency = 1.0f;
  for (int i = 0; i < octaves; ++i) {
    float ridge = 1.0f - std::abs(gradient(x * frequency, y * frequency, seed + static_cast<uint32_t>(i) * 131u));
    sum += amplitude * ridge * ridge;
    total += amplitude;
    amplitude *= 0.5f;
    frequency *= 2.0f;
  }
  return sum / total;
}

} // namespace noise
