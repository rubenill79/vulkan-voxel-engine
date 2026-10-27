#include "Textures/Mips.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#include "Assert/Assert.hpp"
#include "Math/Exact.hpp"
#include "Math/Integer.hpp"

namespace textures {

namespace {

struct Tables {
  std::array<std::uint16_t, 256> decode{};
  std::array<std::uint8_t, 65536> encode{};

  Tables() {
    for (int byte = 0; byte < 256; ++byte) {
      float const c = static_cast<float>(byte) / 255.0f;
      float const linear = c <= 0.04045f ? c / 12.92f : math::pow((c + 0.055f) / 1.055f, 2.4f);
      std::int64_t const scaled = math::floorToInt64(static_cast<double>(linear * 65535.0f + 0.5f));
      decode[byte] = static_cast<std::uint16_t>(std::clamp<std::int64_t>(scaled, 0, 65535));
    }
    // The curve's ends come out exact (0 and 65535); a test pins them.
    // The nearest byte in linear light: a boundary is the middle of two neighbours' values, and a tie goes to the darker one.
    std::uint32_t byte = 0;
    for (std::uint32_t linear = 0; linear < 65536; ++linear) {
      while (byte < 255 && 2 * linear > std::uint32_t{decode[byte]} + decode[byte + 1]) {
        ++byte;
      }
      encode[linear] = static_cast<std::uint8_t>(byte);
    }
  }
};

Tables const &tables() {
  static Tables const instance;
  return instance;
}

/** One level down for one layer: `source` is `sw * sh` pixels, `target` is `max(1, sw / 2) * max(1, sh / 2)`. */
void downsample(std::uint8_t const *source, std::uint32_t sw, std::uint32_t sh, std::uint8_t *target, bool srgb) {
  std::uint32_t const tw = levelSize(sw, 1);
  std::uint32_t const th = levelSize(sh, 1);
  Tables const &t = tables();
  for (std::uint32_t y = 0; y < th; ++y) {
    // The first row and column of a block are always inside (the target is `max(1, size / 2)` big); the second is outside only for a
    // size of 1, and then it is the first again.
    std::uint32_t const y0 = 2 * y;
    std::uint32_t const y1 = std::min(sh - 1, 2 * y + 1);
    for (std::uint32_t x = 0; x < tw; ++x) {
      std::uint32_t const x0 = 2 * x;
      std::uint32_t const x1 = std::min(sw - 1, 2 * x + 1);
      std::uint8_t const *const p00 = source + (std::size_t{y0} * sw + x0) * 4;
      std::uint8_t const *const p01 = source + (std::size_t{y0} * sw + x1) * 4;
      std::uint8_t const *const p10 = source + (std::size_t{y1} * sw + x0) * 4;
      std::uint8_t const *const p11 = source + (std::size_t{y1} * sw + x1) * 4;
      std::uint8_t *const out = target + (std::size_t{y} * tw + x) * 4;
      for (int channel = 0; channel < 4; ++channel) {
        if (srgb && channel < 3) {
          std::uint32_t const sum = std::uint32_t{t.decode[p00[channel]]} + t.decode[p01[channel]] + t.decode[p10[channel]] + t.decode[p11[channel]];
          out[channel] = t.encode[(sum + 2) >> 2];
        } else {
          std::uint32_t const sum = std::uint32_t{p00[channel]} + p01[channel] + p10[channel] + p11[channel];
          out[channel] = static_cast<std::uint8_t>((sum + 2) >> 2);
        }
      }
    }
  }
}

} // namespace

std::uint16_t srgbToLinear16(std::uint8_t byte) noexcept { return tables().decode[byte]; }

std::uint8_t linear16ToSrgb(std::uint16_t linear) noexcept { return tables().encode[linear]; }

std::vector<std::uint8_t> buildLevels(std::span<Rgba8 const> layers, bool srgb, std::uint32_t mips) {
  ENGINE_CHECK(!layers.empty(), "a texture has at least one layer");
  std::uint32_t const width = layers.front().width;
  std::uint32_t const height = layers.front().height;
  std::uint32_t const count = static_cast<std::uint32_t>(layers.size());
  ENGINE_CHECK(mips >= 1 && mips <= fullMipCount(width, height), "a chain has 1 to fullMipCount levels");
  for (Rgba8 const &layer : layers) {
    ENGINE_CHECK(layer.width == width && layer.height == height && layer.pixels.size() == std::size_t{width} * height * 4,
                 "every layer is the same size as the first and is width * height pixels");
  }

  std::vector<std::uint8_t> bytes(chainBytes(width, height, count, mips));
  std::uint64_t const layerBytes0 = levelBytes(width, height, 1, 0);
  for (std::uint32_t layer = 0; layer < count; ++layer) {
    std::memcpy(bytes.data() + layer * layerBytes0, layers[layer].pixels.data(), static_cast<std::size_t>(layerBytes0));
  }
  std::uint64_t previousOffset = 0;
  for (std::uint32_t level = 1; level < mips; ++level) {
    std::uint64_t const offset = levelOffset(width, height, count, level);
    std::uint64_t const sourceLayerBytes = levelBytes(width, height, 1, level - 1);
    std::uint64_t const targetLayerBytes = levelBytes(width, height, 1, level);
    for (std::uint32_t layer = 0; layer < count; ++layer) {
      downsample(bytes.data() + previousOffset + layer * sourceLayerBytes, levelSize(width, level - 1), levelSize(height, level - 1),
                 bytes.data() + offset + layer * targetLayerBytes, srgb);
    }
    previousOffset = offset;
  }
  return bytes;
}

} // namespace textures
