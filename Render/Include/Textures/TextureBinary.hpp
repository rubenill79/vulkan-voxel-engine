#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <vector>

#include "Assets/AssetResources.hpp"
#include "Serialization/Type.hpp"

/**
 * @file
 * The cooked form of a texture (Docs/adr/010-drawing-a-scene.md, section C): a picture or an array of equal pictures as RGBA8
 * with its whole mip chain already made, so that the frame never builds one and an upload is a copy of every level. It is a
 * described type written with the binary format, like `shaders::ShaderBinary`.
 *
 * **The bytes are laid out level by level, and inside a level layer by layer:** level 0 of every layer, then level 1 of every
 * layer, and so on, each layer's level `width_l * height_l * 4` bytes, rows from the top, where `size_l = max(1, size >> l)`.
 * That puts all the layers of one level in one run, so a level is one copy region.
 */
namespace textures {

/** @brief The largest side of a texture, the largest number of layers and the largest cooked size, for every layer of the file system. */
inline constexpr std::uint32_t maxDimension = 16384;
inline constexpr std::uint32_t maxLayers = 2048;
inline constexpr std::uint64_t maxCookedBytes = std::uint64_t{256} << 20;

enum class TextureKind : std::uint8_t { Image2D, Array2D };
ENGINE_ENUM(TextureKind, "render.TextureKind", ENGINE_ENUMERATOR(Image2D), ENGINE_ENUMERATOR(Array2D))

/** @brief What the bytes mean. A block-compressed format would be another value (a later record's). */
enum class TextureFormat : std::uint8_t { R8G8B8A8Unorm, R8G8B8A8Srgb };
ENGINE_ENUM(TextureFormat, "render.TextureFormat", ENGINE_ENUMERATOR(R8G8B8A8Unorm), ENGINE_ENUMERATOR(R8G8B8A8Srgb))

/** @brief The filter the picture wants by default (block tiles want `Nearest`); a material's sampler may say otherwise. */
enum class TextureFilter : std::uint8_t { Linear, Nearest };
// Lower case, since a sidecar and a texture array's list say it in JSON: `"filter": "nearest"`.
ENGINE_ENUM(TextureFilter, "render.TextureFilter", ::serialization::EnumValue{"linear", static_cast<std::int64_t>(Self::Linear)},
            ::serialization::EnumValue{"nearest", static_cast<std::int64_t>(Self::Nearest)})

struct TextureBinary {
  TextureKind kind = TextureKind::Image2D;
  TextureFormat format = TextureFormat::R8G8B8A8Srgb;
  TextureFilter filter = TextureFilter::Linear;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  /** 1 for `Image2D`. */
  std::uint32_t layers = 1;
  std::uint32_t mips = 1;
  /** Every level of every layer (a blob). */
  std::vector<std::uint8_t> bytes;
};
ENGINE_TYPE(TextureBinary, "render.TextureBinary", 1, ENGINE_FIELD(kind), ENGINE_FIELD(format), ENGINE_FIELD(filter), ENGINE_FIELD(width),
            ENGINE_FIELD(height), ENGINE_FIELD(layers), ENGINE_FIELD(mips), ENGINE_FIELD(bytes))

/** @brief The size of a level: `max(1, size >> level)`. */
constexpr std::uint32_t levelSize(std::uint32_t size, std::uint32_t level) noexcept {
  std::uint32_t const shifted = level >= 32 ? 0 : size >> level;
  return shifted > 0 ? shifted : 1;
}

/** @brief The number of levels of a full chain down to 1 x 1: `1 + floor(log2(max(width, height)))`. */
constexpr std::uint32_t fullMipCount(std::uint32_t width, std::uint32_t height) noexcept {
  std::uint32_t largest = width > height ? width : height;
  std::uint32_t count = 1;
  while (largest > 1) {
    largest >>= 1;
    ++count;
  }
  return count;
}

/** @brief The bytes of level `level` of all the layers. */
constexpr std::uint64_t levelBytes(std::uint32_t width, std::uint32_t height, std::uint32_t layers, std::uint32_t level) noexcept {
  return std::uint64_t{levelSize(width, level)} * levelSize(height, level) * 4 * layers;
}

/** @brief Where level `level` starts in the bytes. */
constexpr std::uint64_t levelOffset(std::uint32_t width, std::uint32_t height, std::uint32_t layers, std::uint32_t level) noexcept {
  std::uint64_t offset = 0;
  for (std::uint32_t l = 0; l < level; ++l) {
    offset += levelBytes(width, height, layers, l);
  }
  return offset;
}

/** @brief The size of the bytes of a chain of `mips` levels. */
constexpr std::uint64_t chainBytes(std::uint32_t width, std::uint32_t height, std::uint32_t layers, std::uint32_t mips) noexcept {
  return levelOffset(width, height, layers, mips);
}

/** @brief The bytes of one level of all layers of a texture whose fields are consistent (`validate`). */
std::span<std::uint8_t const> levelOf(TextureBinary const &texture, std::uint32_t level) noexcept;

/**
 * @brief Whether the fields agree: sizes within the limits, one layer for a 2D image, a chain that fits the size, and exactly the
 * bytes the layout needs. The reason is a sentence without the file's name.
 */
std::expected<void, std::string> validate(TextureBinary const &texture);

/** @brief The decoder that goes with the importers: the binary format into a `TextureBinary`, validated. */
assets::Decoder<TextureBinary> textureDecoder();

} // namespace textures
