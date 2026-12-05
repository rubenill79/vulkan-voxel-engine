#include "Textures/TextureImporter.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <vector>

#include "Logging/Log.hpp"
#include "Serialization/Binary.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Json.hpp"
#include "VFS/Path.hpp"

// Only the formats the engine takes from files, so that a mod's file reaches no other decoder. Defined in this one file.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 16384
#include "stb_image.h"

namespace textures {

namespace {

logging::Channel const channel{"render.textures"};

/** The sidecar's keys read into `settings`; a problem is the sentence that names the sidecar. */
std::expected<void, std::string> readSettings(assets::ImportContext const &context, TextureSettings &settings) {
  serialization::ReadReport const report = serialization::fromValue(context.settings(), settings);
  std::string problems;
  for (serialization::Issue const &issue : report.issues) {
    std::string line = std::format("{}.meta: {}: {}", context.path(), issue.path, issue.message);
    if (issue.severity == serialization::Severity::Warning) {
      logging::warning(channel, "{}", line);
    } else {
      problems += problems.empty() ? "" : "\n";
      problems += line;
    }
  }
  if (!report.ok()) {
    return std::unexpected(std::move(problems));
  }
  return {};
}

std::uint32_t readLe32(std::span<std::byte const> bytes, std::size_t at) noexcept {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value |= std::to_integer<std::uint32_t>(bytes[at + i]) << (8 * i);
  }
  return value;
}

/**
 * @brief A copy of a top-down BMP that says its rows run from the bottom up; empty for every other file.
 *
 * stb_image 2.33 and 2.34 compare a BMP's height without its sign and so refuse every top-down one (fixed on stb's `dev` branch, not on `master` on 2026-12-05).
 * The same rows read as bottom-up come out in reverse order, which `reverseRows` puts back: the same pixels with any version. A height past the limit is
 * left as it is, to be refused.
 */
std::vector<std::byte> asBottomUp(std::span<std::byte const> bytes) {
  // "BM", and at 14 the size of the header: from 40 bytes on, the height at 22 is a signed 32-bit number.
  if (bytes.size() < 26 || bytes[0] != std::byte{'B'} || bytes[1] != std::byte{'M'} || readLe32(bytes, 14) < 40) {
    return {};
  }
  auto const height = static_cast<std::int32_t>(readLe32(bytes, 22));
  if (height >= 0 || height < -static_cast<std::int32_t>(maxDimension)) {
    return {};
  }
  std::vector<std::byte> copy(bytes.begin(), bytes.end());
  auto const rows = static_cast<std::uint32_t>(-height);
  for (std::size_t i = 0; i < 4; ++i) {
    copy[22 + i] = static_cast<std::byte>(rows >> (8 * i));
  }
  return copy;
}

/** The rows of `image` in the opposite order. */
void reverseRows(Rgba8 &image) noexcept {
  std::size_t const row = std::size_t{image.width} * 4;
  std::span<std::uint8_t> const pixels(image.pixels);
  for (std::size_t y = 0; y < image.height / 2; ++y) {
    std::ranges::swap_ranges(pixels.subspan(y * row, row), pixels.subspan((image.height - 1 - y) * row, row));
  }
}

} // namespace

std::expected<Rgba8, std::string> decodeImage(std::span<std::byte const> bytes, std::string_view name, CookShape shape) {
  if (bytes.size() > static_cast<std::size_t>(INT32_MAX)) {
    return std::unexpected(std::format("{}: the file is too large to be a picture", name));
  }
  std::vector<std::byte> const bottomUp = asBottomUp(bytes);
  if (!bottomUp.empty()) {
    bytes = bottomUp;
  }
  auto const *const data = reinterpret_cast<stbi_uc const *>(bytes.data());
  int const length = static_cast<int>(bytes.size());
  int width = 0;
  int height = 0;
  int channels = 0;
  if (!stbi_info_from_memory(data, length, &width, &height, &channels)) {
    return std::unexpected(std::format("{}: not a PNG, JPEG, TGA or BMP picture that can be read ({})", name, stbi_failure_reason()));
  }
  // A top-down BMP past the limit still says its height as a negative number, and `stbi_info` passes that on.
  std::int64_t const rows = height < 0 ? -std::int64_t{height} : std::int64_t{height};
  if (width <= 0 || rows <= 0 || width > static_cast<std::int64_t>(maxDimension) || rows > static_cast<std::int64_t>(maxDimension)) {
    return std::unexpected(std::format("{}: {} x {} pixels, over the limit of {} on a side", name, width, rows, maxDimension));
  }
  std::uint32_t const levels = shape.mips ? fullMipCount(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(rows)) : 1;
  std::uint64_t const cooked = chainBytes(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(rows), shape.layers, levels);
  if (cooked > maxCookedBytes) {
    return std::unexpected(std::format("{}: {} x {} pixels in {} layers and {} levels is {} bytes, over the limit of {} bytes", name, width, rows,
                                       shape.layers, levels, cooked, maxCookedBytes));
  }
  stbi_uc *const pixels = stbi_load_from_memory(data, length, &width, &height, &channels, 4);
  if (pixels == nullptr) {
    return std::unexpected(std::format("{}: cannot decode the picture ({})", name, stbi_failure_reason()));
  }
  Rgba8 image;
  image.width = static_cast<std::uint32_t>(width);
  image.height = static_cast<std::uint32_t>(height);
  image.pixels.assign(pixels, pixels + std::size_t{image.width} * image.height * 4);
  stbi_image_free(pixels);
  if (!bottomUp.empty()) {
    reverseRows(image);
  }
  return image;
}

TextureBinary cookTexture(std::span<Rgba8 const> layers, TextureKind kind, TextureSettings const &settings) {
  TextureBinary texture;
  texture.kind = kind;
  texture.format = settings.srgb ? TextureFormat::R8G8B8A8Srgb : TextureFormat::R8G8B8A8Unorm;
  texture.filter = settings.filter;
  texture.width = layers.front().width;
  texture.height = layers.front().height;
  texture.layers = static_cast<std::uint32_t>(layers.size());
  texture.mips = settings.mips ? fullMipCount(texture.width, texture.height) : 1;
  texture.bytes = buildLevels(layers, settings.srgb, texture.mips);
  return texture;
}

std::expected<assets::Bytes, std::string> encodeTexture(TextureBinary const &texture, assets::ImportContext &context) {
  std::expected<std::vector<std::uint8_t>, serialization::Issue> encoded = serialization::toBinary(texture);
  if (!encoded) {
    return std::unexpected(serialization::formatBinary(encoded.error(), context.path()));
  }
  assets::Bytes result(&context.memory());
  result.resize(encoded->size());
  std::memcpy(result.data(), encoded->data(), encoded->size());
  return result;
}

std::expected<assets::Bytes, std::string> TextureImporter::import(assets::ImportContext &context) const {
  TextureSettings settings;
  if (std::expected<void, std::string> const read = readSettings(context, settings); !read) {
    return std::unexpected(read.error());
  }
  std::expected<Rgba8, std::string> image = decodeImage(context.source(), context.path(), CookShape{1, settings.mips});
  if (!image) {
    return std::unexpected(std::move(image.error()));
  }
  TextureBinary const texture = cookTexture(std::span<Rgba8 const>(&*image, 1), TextureKind::Image2D, settings);
  return encodeTexture(texture, context);
}

std::expected<assets::Bytes, std::string> TextureArrayImporter::import(assets::ImportContext &context) const {
  std::string_view const text = context.sourceText();
  std::expected<serialization::Value, serialization::Issue> parsed = serialization::parseJson(text, serialization::ParseLimits::untrusted());
  if (!parsed) {
    return std::unexpected(serialization::format(parsed.error(), context.path(), text));
  }
  TextureArrayFile file;
  serialization::ReadReport const report = serialization::fromValue(*parsed, file);
  std::string problems;
  for (serialization::Issue const &issue : report.issues) {
    std::string line = serialization::format(issue, context.path(), text);
    if (issue.severity == serialization::Severity::Warning) {
      logging::warning(channel, "{}", line);
    } else {
      problems += problems.empty() ? "" : "\n";
      problems += line;
    }
  }
  if (!report.ok()) {
    return std::unexpected(std::move(problems));
  }
  if (file.tiles.empty() || file.tiles.size() > maxLayers) {
    return std::unexpected(std::format("{}: a texture array has 1 to {} tiles, this lists {}", context.path(), maxLayers, file.tiles.size()));
  }

  std::vector<Rgba8> layers;
  layers.reserve(file.tiles.size());
  for (std::string const &tile : file.tiles) {
    if (std::string_view const problem = vfs::pathProblem(tile); !problem.empty()) {
      return std::unexpected(std::format("{}: the tile \"{}\" is not a path: {}", context.path(), tile, problem));
    }
    std::expected<assets::Bytes, std::string> bytes = context.readDependency(tile);
    if (!bytes) {
      return std::unexpected(std::format("{}: {}", context.path(), bytes.error()));
    }
    std::expected<Rgba8, std::string> image =
        decodeImage(std::span<std::byte const>(bytes->data(), bytes->size()), tile, CookShape{static_cast<std::uint32_t>(file.tiles.size()), file.mips});
    if (!image) {
      return std::unexpected(std::format("{}: {}", context.path(), image.error()));
    }
    if (!layers.empty() && (image->width != layers.front().width || image->height != layers.front().height)) {
      return std::unexpected(std::format("{}: the tile \"{}\" is {} x {} and the first is {} x {}: the tiles of an array are all one size",
                                         context.path(), tile, image->width, image->height, layers.front().width, layers.front().height));
    }
    layers.push_back(std::move(*image));
  }
  TextureSettings const settings{file.srgb, file.mips, file.filter};
  TextureBinary const texture = cookTexture(layers, TextureKind::Array2D, settings);
  return encodeTexture(texture, context);
}

} // namespace textures
