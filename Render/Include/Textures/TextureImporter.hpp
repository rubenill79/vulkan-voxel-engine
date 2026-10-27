#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Importer.hpp"
#include "Textures/Mips.hpp"
#include "Textures/TextureBinary.hpp"

/**
 * @file
 * Pictures as assets (Docs/adr/010-drawing-a-scene.md, section C): `.png`, `.jpg`, `.tga` and `.bmp` are decoded by the engine's one
 * `stb_image` into RGBA8, given their whole mip chain, and cooked as a `TextureBinary`; `.texarray.json` lists the tiles of an array
 * texture (block faces) and does the same for each, with a dependency on every tile so that editing one imports the array again.
 *
 * The settings of a picture are its sidecar, `<file>.meta`: `{"srgb": true, "mips": true, "filter": "linear"}`. A picture of colour
 * is sRGB (the default); a normal, roughness or any other data map says `"srgb": false`.
 */
namespace textures {

/** @brief What a sidecar (or a texture array's list) may say about how a picture is cooked. */
struct TextureSettings {
  /** The bytes are colour in the sRGB curve (averaged as light and sampled with the curve undone) rather than plain numbers. */
  bool srgb = true;
  /** Make the whole chain; without it the texture has one level. */
  bool mips = true;
  TextureFilter filter = TextureFilter::Linear;
};
ENGINE_TYPE(TextureSettings, "render.TextureSettings", 1, ENGINE_FIELD(srgb), ENGINE_FIELD(mips), ENGINE_FIELD(filter))

/** @brief The list in a `.texarray.json`: the tiles in the order of the layers, and how to cook them. */
struct TextureArrayFile {
  std::vector<std::string> tiles;
  bool srgb = true;
  bool mips = true;
  TextureFilter filter = TextureFilter::Nearest;
};
ENGINE_TYPE(TextureArrayFile, "render.TextureArrayFile", 1, ENGINE_FIELD(tiles), ENGINE_FIELD(srgb), ENGINE_FIELD(mips), ENGINE_FIELD(filter))

/** @brief What a picture is going to be cooked into, so that the size of the whole texture is checked from its header. */
struct CookShape {
  /** The layers of the texture it is one of (a tile of an array is one of as many as the array has). */
  std::uint32_t layers = 1;
  /** The texture keeps every level of the chain and not only the first. */
  bool mips = false;
};

/**
 * @brief Decode a PNG, JPEG, TGA or BMP to RGBA8 (16-bit pictures are reduced to 8, a picture with no alpha gets 255).
 *
 * The size is read from the header first and refused over `maxDimension` on a side, or over `maxCookedBytes` for the whole texture
 * `shape` describes (every layer and level), before any pixel is allocated; the other formats `stb_image` can read are not
 * compiled in.
 * @param name The file's name for the message.
 */
std::expected<Rgba8, std::string> decodeImage(std::span<std::byte const> bytes, std::string_view name, CookShape shape = {});

/** @brief The cooked texture of decoded pictures (one is a 2D image, as many as `layers` an array) with the chain the settings ask for. */
TextureBinary cookTexture(std::span<Rgba8 const> layers, TextureKind kind, TextureSettings const &settings);

class TextureImporter final : public assets::Importer {
public:
  std::string_view name() const noexcept override { return "texture"; }
  /** @brief 1: raise it when the chain's filter, the tables or the layout change. */
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".png", ".jpg", ".jpeg", ".tga", ".bmp"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override;
};

class TextureArrayImporter final : public assets::Importer {
public:
  std::string_view name() const noexcept override { return "texarray"; }
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".texarray.json"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override;
};

/** @brief The cooked bytes of a texture in the binary format, in memory the layer's budget counts. */
std::expected<assets::Bytes, std::string> encodeTexture(TextureBinary const &texture, assets::ImportContext &context);

} // namespace textures
