#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "Textures/TextureBinary.hpp"

/**
 * @file
 * The mip chain of a texture, made on the import job (Docs/adr/010-drawing-a-scene.md, section C). It is a deterministic function
 * of the pixels: the same bytes on every machine and at any thread count, because the tables are made from `math::pow` and the
 * averaging is in integers.
 */
namespace textures {

/** @brief A decoded picture: `width * height` pixels of 4 bytes, rows from the top. */
struct Rgba8 {
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::vector<std::uint8_t> pixels;
};

/**
 * @brief The sRGB byte (0 to 255) as linear light in 16 bits (0 to 65535), `round(65535 * ((c + 0.055) / 1.055)^2.4)` for
 * c = byte / 255 above the curve's knee, `c / 12.92` below it, computed with `math::pow` and made once.
 */
std::uint16_t srgbToLinear16(std::uint8_t byte) noexcept;

/** @brief The sRGB byte whose linear value is nearest to `linear` (a tie goes to the darker byte). The inverse that the averaging uses. */
std::uint8_t linear16ToSrgb(std::uint16_t linear) noexcept;

/**
 * @brief The bytes of `mips` levels of `layers` pictures that all have the size of the first, laid out as `TextureBinary::bytes`
 * says (a level at a time, every layer in it).
 *
 * A level is half the size of the one before in each direction (rounded down, at least 1); each of its pixels is the average of the
 * 2 x 2 block above it, where a block that runs past an odd edge repeats the last row or column. With `srgb` the three colour
 * channels are averaged as linear light (a sum of four 16-bit values, rounded half up, and back to the nearest byte) and alpha
 * linearly; without it every channel is averaged as it is, rounded half up. Normal maps are not renormalised.
 *
 * @param mips How many levels to make, 1 to `fullMipCount`. The first is a copy of the pictures.
 */
std::vector<std::uint8_t> buildLevels(std::span<Rgba8 const> layers, bool srgb, std::uint32_t mips);

} // namespace textures
