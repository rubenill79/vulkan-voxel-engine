#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Serialization/Binary.hpp"
#include "Textures/Mips.hpp"
#include "Textures/TextureBinary.hpp"

using namespace textures;

namespace {

Rgba8 randomImage(std::uint32_t width, std::uint32_t height, std::uint64_t seed) {
  Rgba8 image;
  image.width = width;
  image.height = height;
  image.pixels.resize(std::size_t{width} * height * 4);
  for (std::size_t i = 0; i < image.pixels.size(); ++i) {
    image.pixels[i] = static_cast<std::uint8_t>(math::draw(seed, 1, i) >> 24);
  }
  return image;
}

Rgba8 uniformImage(std::uint32_t width, std::uint32_t height, std::array<std::uint8_t, 4> rgba) {
  Rgba8 image;
  image.width = width;
  image.height = height;
  for (std::size_t i = 0; i < std::size_t{width} * height; ++i) {
    image.pixels.insert(image.pixels.end(), rgba.begin(), rgba.end());
  }
  return image;
}

std::uint64_t hashOf(std::vector<std::uint8_t> const &bytes) {
  math::Hasher64 hasher;
  hasher.update(bytes.data(), bytes.size());
  return hasher.digest();
}

std::span<std::byte const> asBytes(std::vector<std::uint8_t> const &bytes) {
  return {reinterpret_cast<std::byte const *>(bytes.data()), bytes.size()};
}

TextureBinary validTexture() {
  TextureBinary texture;
  texture.width = 4;
  texture.height = 4;
  texture.mips = 3;
  texture.bytes.assign(chainBytes(4, 4, 1, 3), 7);
  return texture;
}

} // namespace

TEST_CASE("the_layout_of_a_chain_is_level_by_level_and_halves_down_to_one_pixel") {
  CHECK(fullMipCount(1, 1) == 1);
  CHECK(fullMipCount(16, 16) == 5);
  CHECK(fullMipCount(1024, 512) == 11);
  CHECK(fullMipCount(3, 5) == 3);
  CHECK(fullMipCount(1, 4096) == 13);
  CHECK(fullMipCount(16384, 16384) == 15);
  CHECK(levelSize(5, 0) == 5);
  CHECK(levelSize(5, 1) == 2);
  CHECK(levelSize(5, 2) == 1);
  CHECK(levelSize(5, 9) == 1);
  CHECK(levelSize(5, 31) == 1);
  CHECK(levelSize(5, 32) == 1);
  CHECK(levelSize(5, 33) == 1);
  CHECK(levelSize(5, 40) == 1);
  CHECK(levelSize(0x80000000u, 30) == 2);
  CHECK(levelSize(0x80000000u, 31) == 1);
  CHECK(levelBytes(4, 4, 1, 0) == 64);
  CHECK(levelBytes(4, 4, 3, 1) == 2 * 2 * 4 * 3);
  CHECK(levelOffset(4, 4, 2, 0) == 0);
  CHECK(levelOffset(4, 4, 2, 1) == 128);
  CHECK(levelOffset(4, 4, 2, 2) == 128 + 32);
  CHECK(chainBytes(4, 4, 1, 3) == 64 + 16 + 4);
  CHECK(chainBytes(4, 2, 1, 3) == 32 + 8 + 4);
}

TEST_CASE("a_texture_is_valid_only_when_its_fields_agree_with_its_bytes") {
  CHECK(validate(validTexture()).has_value());

  TextureBinary texture = validTexture();
  texture.width = 0;
  CHECK(validate(texture).error().contains("pixels on a side"));
  texture = validTexture();
  texture.height = maxDimension + 1;
  CHECK(validate(texture).error().contains("pixels on a side"));
  texture = validTexture();
  texture.layers = 0;
  CHECK(validate(texture).error().contains("layers"));
  texture = validTexture();
  texture.layers = maxLayers + 1;
  CHECK(validate(texture).error().contains("layers"));
  texture = validTexture();
  texture.layers = 2;
  CHECK(validate(texture).error().contains("one layer"));
  texture = validTexture();
  texture.mips = 0;
  CHECK(validate(texture).error().contains("levels"));
  texture = validTexture();
  texture.mips = 4;
  CHECK(validate(texture).error().contains("1 to 3 levels"));
  texture = validTexture();
  texture.bytes.pop_back();
  CHECK(validate(texture).error().contains("84 bytes, this has 83"));
  texture = validTexture();
  texture.bytes.push_back(0);
  CHECK(validate(texture).error().contains("84 bytes, this has 85"));

  // An array has as many layers as it says; a limit on the whole is checked before the bytes are compared.
  texture = validTexture();
  texture.kind = TextureKind::Array2D;
  texture.layers = 3;
  texture.bytes.assign(chainBytes(4, 4, 3, 3), 1);
  CHECK(validate(texture).has_value());
  texture = TextureBinary{};
  texture.width = maxDimension;
  texture.height = maxDimension;
  texture.mips = 1;
  CHECK(validate(texture).error().contains("over the limit"));

  // The edges of the limits are inside them. A texture made of nothing is no texture.
  CHECK(validate(TextureBinary{}).error().contains("pixels on a side"));
  texture = TextureBinary{};
  texture.width = maxDimension;
  texture.height = 1;
  texture.mips = 1;
  texture.bytes.assign(std::size_t{maxDimension} * 4, 0);
  CHECK(validate(texture).has_value());
  texture = TextureBinary{};
  texture.kind = TextureKind::Array2D;
  texture.width = 1;
  texture.height = 1;
  texture.layers = maxLayers;
  texture.mips = 1;
  texture.bytes.assign(std::size_t{maxLayers} * 4, 0);
  CHECK(validate(texture).has_value());
  // A chain of exactly the byte limit is not over it: 8192 x 8192 is refused here for having no bytes, not for its size.
  texture = TextureBinary{};
  texture.width = 8192;
  texture.height = 8192;
  texture.mips = 1;
  auto const atTheLimit = validate(texture);
  REQUIRE_FALSE(atTheLimit.has_value());
  CHECK(atTheLimit.error().contains("this has 0"));
  CHECK_FALSE(atTheLimit.error().contains("over the limit"));
}

TEST_CASE("the_limits_of_a_texture_are_the_ones_the_record_names") {
  CHECK(maxDimension == 16384);
  CHECK(maxLayers == 2048);
  CHECK(maxCookedBytes == 268435456);
  CHECK(Rgba8{}.width == 0);
  CHECK(Rgba8{}.height == 0);
  // Each side of a texture made of nothing is nothing (the error of one hides the other).
  TextureBinary const empty;
  CHECK(empty.width == 0);
  CHECK(empty.height == 0);
}

TEST_CASE("the_srgb_tables_follow_the_curve_to_within_one_unit_and_invert_each_other") {
  CHECK(srgbToLinear16(0) == 0);
  CHECK(srgbToLinear16(255) == 65535);
  std::uint16_t previous = 0;
  for (int byte = 0; byte < 256; ++byte) {
    std::uint16_t const decoded = srgbToLinear16(static_cast<std::uint8_t>(byte));
    CHECK(decoded >= previous);
    previous = decoded;
    double const c = byte / 255.0;
    double const reference = (c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4)) * 65535.0;
    CHECK(std::abs(decoded - reference) <= 1.0);
    CHECK(linear16ToSrgb(decoded) == byte);
  }
  std::uint8_t last = 0;
  for (std::uint32_t linear = 0; linear < 65536; ++linear) {
    std::uint8_t const encoded = linear16ToSrgb(static_cast<std::uint16_t>(linear));
    CHECK(encoded >= last);
    last = encoded;
  }
  CHECK(linear16ToSrgb(0) == 0);
  CHECK(linear16ToSrgb(65535) == 255);
}

TEST_CASE("the_nearest_byte_is_found_in_linear_light_and_a_tie_goes_to_the_darker_one") {
  // Half of the light between black and white is the sRGB byte 188, not 128.
  CHECK(linear16ToSrgb(32768) == 188);
  for (int byte = 0; byte < 255; ++byte) {
    std::uint32_t const sum = std::uint32_t{srgbToLinear16(static_cast<std::uint8_t>(byte))} + srgbToLinear16(static_cast<std::uint8_t>(byte + 1));
    // The middle (rounded down) is as near to the lower byte as to the upper one, or nearer to the lower: the lower. One more is nearer the upper.
    CHECK(linear16ToSrgb(static_cast<std::uint16_t>(sum / 2)) == byte);
    CHECK(linear16ToSrgb(static_cast<std::uint16_t>(sum / 2 + 1)) == byte + 1);
  }
}

TEST_CASE("a_uniform_picture_keeps_its_colour_at_every_level_in_both_colour_spaces") {
  for (bool const srgb : {true, false}) {
    for (int value : {0, 1, 2, 17, 100, 128, 200, 254, 255}) {
      Rgba8 const image = uniformImage(8, 4, {static_cast<std::uint8_t>(value), static_cast<std::uint8_t>(255 - value), static_cast<std::uint8_t>(value), 77});
      std::uint32_t const mips = fullMipCount(8, 4);
      std::vector<std::uint8_t> const bytes = buildLevels(std::span<Rgba8 const>(&image, 1), srgb, mips);
      REQUIRE(bytes.size() == chainBytes(8, 4, 1, mips));
      for (std::size_t i = 0; i < bytes.size(); i += 4) {
        CHECK(bytes[i] == value);
        CHECK(bytes[i + 1] == 255 - value);
        CHECK(bytes[i + 2] == value);
        CHECK(bytes[i + 3] == 77);
      }
    }
  }
}

TEST_CASE("a_2_by_2_block_is_averaged_as_light_for_colour_and_linearly_for_alpha_and_data") {
  Rgba8 image;
  image.width = 2;
  image.height = 2;
  image.pixels = {0,   0,   0,   0,  // black, transparent
                  255, 255, 255, 255, // white, opaque
                  0,   0,   0,   0,  //
                  255, 255, 255, 255};
  std::vector<std::uint8_t> const colour = buildLevels(std::span<Rgba8 const>(&image, 1), true, 2);
  std::vector<std::uint8_t> const data = buildLevels(std::span<Rgba8 const>(&image, 1), false, 2);
  REQUIRE(colour.size() == 16 + 4);
  // Level 1 is the last four bytes: half the light is byte 188, half the alpha is 128 (127.5 rounded half up).
  CHECK(colour[16] == 188);
  CHECK(colour[17] == 188);
  CHECK(colour[18] == 188);
  CHECK(colour[19] == 128);
  CHECK(data[16] == 128);
  CHECK(data[17] == 128);
  CHECK(data[18] == 128);
  CHECK(data[19] == 128);
}

TEST_CASE("an_odd_edge_repeats_its_last_row_and_column_and_the_extra_one_is_dropped") {
  // 3 x 3 -> 1 x 1: the average of the top-left 2 x 2 block (data mode, so plain integers).
  Rgba8 image;
  image.width = 3;
  image.height = 3;
  image.pixels.assign(36, 0);
  auto set = [&](std::uint32_t x, std::uint32_t y, std::uint8_t value) {
    for (int c = 0; c < 4; ++c) {
      image.pixels[(y * 3 + x) * 4 + c] = value;
    }
  };
  set(0, 0, 10);
  set(1, 0, 20);
  set(0, 1, 30);
  set(1, 1, 41);
  set(2, 2, 255);
  set(2, 0, 255);
  std::vector<std::uint8_t> const bytes = buildLevels(std::span<Rgba8 const>(&image, 1), false, 2);
  REQUIRE(bytes.size() == 36 + 4);
  CHECK(bytes[36] == (10 + 20 + 30 + 41 + 2) / 4);

  // 3 x 1 -> 1 x 1: the row is its own second row, so the block is (a, b, a, b).
  Rgba8 row;
  row.width = 3;
  row.height = 1;
  row.pixels = {0, 0, 0, 0, 100, 100, 100, 100, 200, 200, 200, 200};
  std::vector<std::uint8_t> const flat = buildLevels(std::span<Rgba8 const>(&row, 1), false, 2);
  CHECK(flat[12] == 50);
}

TEST_CASE("a_level_one_pixel_wide_or_high_reads_only_its_own_pixels") {
  // A column and a row of 0, 100, 200 and 40 (data mode, plain integers): level 1 pairs them, level 2 averages the pairs.
  constexpr std::array<std::uint8_t, 4> values{0, 100, 200, 40};
  Rgba8 column;
  column.width = 1;
  column.height = 4;
  Rgba8 row;
  row.width = 4;
  row.height = 1;
  for (std::uint8_t value : values) {
    for (Rgba8 *image : {&column, &row}) {
      image->pixels.insert(image->pixels.end(), {value, value, value, value});
    }
  }
  for (Rgba8 const &image : {column, row}) {
    std::vector<std::uint8_t> const bytes = buildLevels(std::span<Rgba8 const>(&image, 1), false, 3);
    REQUIRE(bytes.size() == 16 + 8 + 4);
    // (0 + 0 + 100 + 100 + 2) / 4 = 50 and (200 + 200 + 40 + 40 + 2) / 4 = 120.
    CHECK(bytes[16] == 50);
    CHECK(bytes[20] == 120);
    // (50 + 50 + 120 + 120 + 2) / 4 = 85.
    CHECK(bytes[24] == 85);
    CHECK(bytes[27] == 85);
  }
}

TEST_CASE("layers_are_cooked_apart_and_a_level_holds_all_of_them_one_after_another") {
  Rgba8 const dark = uniformImage(4, 4, {0, 0, 0, 255});
  Rgba8 const light = uniformImage(4, 4, {255, 255, 255, 255});
  std::vector<Rgba8> const layers{dark, light};
  std::vector<std::uint8_t> const bytes = buildLevels(layers, true, 3);
  REQUIRE(bytes.size() == chainBytes(4, 4, 2, 3));
  for (std::uint32_t level = 0; level < 3; ++level) {
    std::uint64_t const offset = levelOffset(4, 4, 2, level);
    std::uint64_t const layerBytes = levelBytes(4, 4, 1, level);
    for (std::uint64_t i = 0; i < layerBytes; i += 4) {
      CHECK(bytes[offset + i] == 0);
      CHECK(bytes[offset + layerBytes + i] == 255);
    }
  }
}

TEST_CASE("an_srgb_chain_agrees_with_a_double_precision_reference_to_one_step") {
  Rgba8 const image = randomImage(33, 17, 5);
  std::uint32_t const mips = fullMipCount(33, 17);
  std::vector<std::uint8_t> const bytes = buildLevels(std::span<Rgba8 const>(&image, 1), true, mips);

  auto decode = [](std::uint8_t byte) {
    double const c = byte / 255.0;
    return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
  };
  auto encode = [](double linear) {
    double const c = linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1 / 2.4) - 0.055;
    return std::clamp(c * 255.0, 0.0, 255.0);
  };
  std::vector<std::uint8_t> previous = image.pixels;
  std::uint32_t pw = 33;
  std::uint32_t ph = 17;
  int worst = 0;
  for (std::uint32_t level = 1; level < mips; ++level) {
    std::uint32_t const w = levelSize(33, level);
    std::uint32_t const h = levelSize(17, level);
    std::uint8_t const *const actual = bytes.data() + levelOffset(33, 17, 1, level);
    for (std::uint32_t y = 0; y < h; ++y) {
      for (std::uint32_t x = 0; x < w; ++x) {
        std::uint32_t const x0 = std::min(pw - 1, 2 * x);
        std::uint32_t const x1 = std::min(pw - 1, 2 * x + 1);
        std::uint32_t const y0 = std::min(ph - 1, 2 * y);
        std::uint32_t const y1 = std::min(ph - 1, 2 * y + 1);
        for (int c = 0; c < 4; ++c) {
          auto at = [&](std::uint32_t px, std::uint32_t py) { return previous[(py * pw + px) * 4 + c]; };
          double expected = 0;
          if (c < 3) {
            expected = encode((decode(at(x0, y0)) + decode(at(x1, y0)) + decode(at(x0, y1)) + decode(at(x1, y1))) / 4.0);
          } else {
            expected = (at(x0, y0) + at(x1, y0) + at(x0, y1) + at(x1, y1)) / 4.0;
          }
          int const difference = static_cast<int>(std::lround(std::abs(actual[(y * w + x) * 4 + c] - expected)));
          worst = std::max(worst, difference);
        }
      }
    }
    previous.assign(actual, actual + std::size_t{w} * h * 4);
    pw = w;
    ph = h;
  }
  CHECK(worst <= 1);
}

TEST_CASE("the_cooked_bytes_of_a_chain_are_pinned") {
  // A golden of this code's own output, not a proof: it changes only with a stated reason (the tables, the rounding or the layout),
  // and it must be the same on Windows and Linux. Pinned 2026-10-22 from the first run of this code (Debug, then Release). The reference test above is what shows the values are right.
  Rgba8 const a = randomImage(37, 21, 11);
  Rgba8 const b = randomImage(37, 21, 12);
  std::vector<Rgba8> const layers{a, b};
  std::uint32_t const mips = fullMipCount(37, 21);
  CHECK(hashOf(buildLevels(layers, true, mips)) == 0x3373a5815b0e926aull);
  CHECK(hashOf(buildLevels(layers, false, mips)) == 0x087e670581f70e82ull);
}

TEST_CASE("a_texture_goes_through_the_binary_format_and_the_decoder_unchanged") {
  Rgba8 const image = randomImage(6, 5, 3);
  TextureBinary original;
  original.kind = TextureKind::Image2D;
  original.format = TextureFormat::R8G8B8A8Unorm;
  original.filter = TextureFilter::Nearest;
  original.width = 6;
  original.height = 5;
  original.mips = fullMipCount(6, 5);
  original.bytes = buildLevels(std::span<Rgba8 const>(&image, 1), false, original.mips);

  auto encoded = serialization::toBinary(original);
  REQUIRE(encoded.has_value());
  auto const decoded = textureDecoder()(asBytes(*encoded), "tex/a.png");
  REQUIRE(decoded.has_value());
  CHECK(decoded->kind == original.kind);
  CHECK(decoded->format == original.format);
  CHECK(decoded->filter == original.filter);
  CHECK(decoded->width == 6);
  CHECK(decoded->height == 5);
  CHECK(decoded->layers == 1);
  CHECK(decoded->mips == original.mips);
  CHECK(decoded->bytes == original.bytes);
}

TEST_CASE("the_decoder_refuses_a_texture_whose_fields_disagree_and_names_the_file") {
  TextureBinary broken = validTexture();
  broken.bytes.pop_back();
  auto encoded = serialization::toBinary(broken);
  REQUIRE(encoded.has_value());
  auto const decoded = textureDecoder()(asBytes(*encoded), "tex/broken.png");
  REQUIRE_FALSE(decoded.has_value());
  CHECK(decoded.error().contains("tex/broken.png"));
  CHECK(decoded.error().contains("84 bytes"));

  std::vector<std::uint8_t> const garbage{1, 2, 3, 4, 5};
  auto const refused = textureDecoder()(asBytes(garbage), "tex/garbage.png");
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().contains("tex/garbage.png"));
}

TEST_CASE("a_level_of_a_texture_is_the_span_the_layout_says") {
  TextureBinary texture = validTexture();
  for (std::size_t i = 0; i < texture.bytes.size(); ++i) {
    texture.bytes[i] = static_cast<std::uint8_t>(i);
  }
  std::span<std::uint8_t const> const level1 = levelOf(texture, 1);
  CHECK(level1.size() == 16);
  CHECK(level1.data() == texture.bytes.data() + 64);
  std::span<std::uint8_t const> const level2 = levelOf(texture, 2);
  CHECK(level2.size() == 4);
  CHECK(level2.front() == 80);
}
