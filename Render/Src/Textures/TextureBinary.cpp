#include "Textures/TextureBinary.hpp"

#include <format>

#include "Serialization/Binary.hpp"

namespace textures {

std::span<std::uint8_t const> levelOf(TextureBinary const &texture, std::uint32_t level) noexcept {
  std::uint64_t const offset = levelOffset(texture.width, texture.height, texture.layers, level);
  std::uint64_t const size = levelBytes(texture.width, texture.height, texture.layers, level);
  return {texture.bytes.data() + offset, static_cast<std::size_t>(size)};
}

std::expected<void, std::string> validate(TextureBinary const &texture) {
  if (texture.width == 0 || texture.height == 0 || texture.width > maxDimension || texture.height > maxDimension) {
    return std::unexpected(std::format("a texture is 1 to {} pixels on a side, this is {} x {}", maxDimension, texture.width, texture.height));
  }
  if (texture.layers == 0 || texture.layers > maxLayers) {
    return std::unexpected(std::format("a texture has 1 to {} layers, this has {}", maxLayers, texture.layers));
  }
  if (texture.kind == TextureKind::Image2D && texture.layers != 1) {
    return std::unexpected(std::format("a 2D image has one layer, this has {}", texture.layers));
  }
  if (texture.mips == 0 || texture.mips > fullMipCount(texture.width, texture.height)) {
    return std::unexpected(std::format("a {} x {} texture has 1 to {} levels, this has {}", texture.width, texture.height,
                                       fullMipCount(texture.width, texture.height), texture.mips));
  }
  std::uint64_t const expected = chainBytes(texture.width, texture.height, texture.layers, texture.mips);
  if (expected > maxCookedBytes) {
    return std::unexpected(std::format("a texture of {} bytes is over the limit of {}", expected, maxCookedBytes));
  }
  if (texture.bytes.size() != expected) {
    return std::unexpected(std::format("a {} x {} texture of {} layers and {} levels is {} bytes, this has {}", texture.width, texture.height,
                                       texture.layers, texture.mips, expected, texture.bytes.size()));
  }
  return {};
}

assets::Decoder<TextureBinary> textureDecoder() {
  return [](std::span<std::byte const> cooked, std::string_view path) -> std::expected<TextureBinary, std::string> {
    TextureBinary texture;
    std::span<std::uint8_t const> const bytes{reinterpret_cast<std::uint8_t const *>(cooked.data()), cooked.size()};
    std::expected<serialization::ReadReport, serialization::Issue> const loaded =
        serialization::loadBinary(bytes, texture, serialization::BinaryLimits::trusted());
    if (!loaded) {
      return std::unexpected(serialization::formatBinary(loaded.error(), path));
    }
    if (std::expected<void, std::string> const valid = validate(texture); !valid) {
      return std::unexpected(std::format("{}: {}", path, valid.error()));
    }
    return texture;
  };
}

} // namespace textures
