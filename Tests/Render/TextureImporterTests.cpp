#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/Importer.hpp"
#include "Logging/Log.hpp"
#include "Support/ImageBuilders.hpp"
#include "Support/MemoryFiles.hpp"
#include "Textures/TextureImporter.hpp"

using namespace textures;

namespace {

using support::bytesOf;
using support::toBytes;

std::pmr::memory_resource &heap() { return *std::pmr::get_default_resource(); }

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** How many of the lines a `MemorySink` kept are warnings on `channel` with `part` in the text. */
std::size_t warningsAbout(std::shared_ptr<logging::MemorySink> const &sink, std::string_view channel, std::string_view part) {
  std::size_t count = 0;
  for (logging::MemorySink::Entry const &entry : sink->entries()) {
    if (entry.channel == channel && entry.level == logging::Level::Warning && contains(entry.message, part)) {
      ++count;
    }
  }
  return count;
}

void putFile(support::MemoryFiles &files, std::string const &path, std::vector<std::uint8_t> const &bytes) {
  files.source->set(path, std::as_bytes(std::span(bytes.data(), bytes.size())));
}

assets::ImportContext contextFor(support::MemoryFiles &files, std::string path, assets::Bytes source) {
  return assets::ImportContext(files.files, heap(), std::move(path), std::move(source));
}

/** The cooked bytes of an import, decoded the way the engine reads them. */
std::expected<TextureBinary, std::string> decodeCooked(assets::Bytes const &cooked, std::string_view path) {
  return textureDecoder()(std::span<std::byte const>(cooked.data(), cooked.size()), path);
}

std::array<std::uint8_t, 3> gradient(std::uint32_t x, std::uint32_t y) {
  return {static_cast<std::uint8_t>(x * 60), static_cast<std::uint8_t>(y * 100), static_cast<std::uint8_t>(x * 20 + y * 30)};
}

std::vector<std::uint8_t> flatBmp(std::uint32_t width, std::uint32_t height, std::uint8_t value) {
  return support::bmp24(width, height, [value](std::uint32_t, std::uint32_t) { return std::array<std::uint8_t, 3>{value, value, value}; });
}

/** Just the signature and a header chunk that claims a size: all that `stbi_info` reads. */
std::vector<std::uint8_t> pngHeaderOnly(std::uint32_t width, std::uint32_t height) {
  std::vector<std::uint8_t> out{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  support::putBe32(out, 13);
  std::vector<std::uint8_t> body{'I', 'H', 'D', 'R'};
  support::putBe32(body, width);
  support::putBe32(body, height);
  body.insert(body.end(), {8, 6, 0, 0, 0});
  out.insert(out.end(), body.begin(), body.end());
  support::putBe32(out, support::crc32Of(body));
  // `stbi_info` reads on to the first IDAT (it looks for a transparency chunk on the way), so give it an empty one.
  support::putBe32(out, 0);
  std::vector<std::uint8_t> const idat{'I', 'D', 'A', 'T'};
  out.insert(out.end(), idat.begin(), idat.end());
  support::putBe32(out, support::crc32Of(idat));
  return out;
}

} // namespace

TEST_CASE("a_bmp_is_cooked_with_its_pixels_in_level_zero_opaque_and_a_full_chain") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, "tex/a.bmp", toBytes(support::bmp24(4, 2, gradient)));
  auto const cooked = TextureImporter{}.import(context);
  std::string const why = cooked ? std::string() : cooked.error();
  INFO(why);
  REQUIRE(cooked.has_value());
  auto const texture = decodeCooked(*cooked, "tex/a.bmp");
  REQUIRE(texture.has_value());
  CHECK(texture->kind == TextureKind::Image2D);
  CHECK(texture->format == TextureFormat::R8G8B8A8Srgb);
  CHECK(texture->filter == TextureFilter::Linear);
  CHECK(texture->width == 4);
  CHECK(texture->height == 2);
  CHECK(texture->layers == 1);
  CHECK(texture->mips == 3);
  std::span<std::uint8_t const> const level0 = levelOf(*texture, 0);
  for (std::uint32_t y = 0; y < 2; ++y) {
    for (std::uint32_t x = 0; x < 4; ++x) {
      auto const expected = gradient(x, y);
      CHECK(level0[(y * 4 + x) * 4 + 0] == expected[0]);
      CHECK(level0[(y * 4 + x) * 4 + 1] == expected[1]);
      CHECK(level0[(y * 4 + x) * 4 + 2] == expected[2]);
      CHECK(level0[(y * 4 + x) * 4 + 3] == 255);
    }
  }
}

TEST_CASE("a_png_with_alpha_is_read_exactly_and_the_same_file_always_gives_the_same_bytes") {
  std::vector<std::uint8_t> rgba;
  for (int i = 0; i < 3 * 3; ++i) {
    rgba.insert(rgba.end(), {static_cast<std::uint8_t>(i * 20), static_cast<std::uint8_t>(255 - i * 20), static_cast<std::uint8_t>(i), static_cast<std::uint8_t>(10 + i * 30)});
  }
  std::vector<std::uint8_t> const file = support::png(3, 3, rgba);
  support::MemoryFiles files;
  assets::ImportContext first = contextFor(files, "tex/a.png", toBytes(file));
  assets::ImportContext second = contextFor(files, "tex/a.png", toBytes(file));
  auto const one = TextureImporter{}.import(first);
  auto const two = TextureImporter{}.import(second);
  REQUIRE(one.has_value());
  REQUIRE(two.has_value());
  CHECK(std::equal(one->begin(), one->end(), two->begin(), two->end()));
  auto const texture = decodeCooked(*one, "tex/a.png");
  REQUIRE(texture.has_value());
  CHECK(texture->mips == 2);
  std::span<std::uint8_t const> const level0 = levelOf(*texture, 0);
  CHECK(std::equal(level0.begin(), level0.end(), rgba.begin(), rgba.end()));
}

TEST_CASE("a_sidecar_turns_off_the_curve_and_the_chain_and_picks_the_filter") {
  support::MemoryFiles files;
  files.set("tex/n.bmp.meta", R"({"srgb": false, "mips": false, "filter": "nearest"})");
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "tex/n.bmp", toBytes(flatBmp(8, 8, 90)));
  REQUIRE(context.loadSidecar().has_value());
  auto const cooked = TextureImporter{}.import(context);
  REQUIRE(cooked.has_value());
  auto const texture = decodeCooked(*cooked, "tex/n.bmp");
  REQUIRE(texture.has_value());
  CHECK(texture->format == TextureFormat::R8G8B8A8Unorm);
  CHECK(texture->filter == TextureFilter::Nearest);
  CHECK(texture->mips == 1);
  CHECK(texture->bytes.size() == 8 * 8 * 4);
}

TEST_CASE("a_sidecar_with_an_unknown_key_warns_and_one_with_a_wrong_value_fails_and_names_the_sidecar") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  support::MemoryFiles files;
  files.set("tex/w.bmp.meta", R"({"srgb": true, "gamma": 2.2})");
  files.set("tex/f.bmp.meta", R"({"srgb": 3})");
  files.files.rescan();

  assets::ImportContext warned = contextFor(files, "tex/w.bmp", toBytes(flatBmp(2, 2, 1)));
  REQUIRE(warned.loadSidecar().has_value());
  CHECK(TextureImporter{}.import(warned).has_value());
  CHECK(warningsAbout(sink, "render.textures", "gamma") == 1);

  assets::ImportContext failed = contextFor(files, "tex/f.bmp", toBytes(flatBmp(2, 2, 1)));
  REQUIRE(failed.loadSidecar().has_value());
  auto const cooked = TextureImporter{}.import(failed);
  REQUIRE_FALSE(cooked.has_value());
  CHECK(contains(cooked.error(), "tex/f.bmp.meta"));
  CHECK(contains(cooked.error(), "srgb"));
}

TEST_CASE("what_is_not_a_picture_the_decoder_can_read_fails_with_the_file_name_and_a_reason") {
  support::MemoryFiles files;
  // A truncated PNG is refused ("outofdata"); stb's BMP reader fills the rows that are missing with zeros and says nothing, which
  // ADR 010's Result lists as a limit.
  std::vector<std::uint8_t> const pixels(8 * 8 * 4, 0x55);
  std::vector<std::uint8_t> const whole = support::png(8, 8, pixels);
  std::vector<std::uint8_t> const truncated(whole.begin(), whole.begin() + whole.size() - 40);
  std::vector<std::uint8_t> const gif{'G', 'I', 'F', '8', '9', 'a', 1, 0, 1, 0, 0, 0, 0, ';'};
  std::vector<std::uint8_t> const text{'h', 'e', 'l', 'l', 'o'};
  std::vector<std::uint8_t> const empty;
  for (auto const &[name, bytes] : std::vector<std::pair<std::string, std::vector<std::uint8_t> const *>>{
           {"tex/truncated.png", &truncated}, {"tex/anim.png", &gif}, {"tex/text.png", &text}, {"tex/empty.png", &empty}}) {
    assets::ImportContext context = contextFor(files, name, toBytes(*bytes));
    auto const cooked = TextureImporter{}.import(context);
    REQUIRE_FALSE(cooked.has_value());
    CHECK(contains(cooked.error(), name));
  }
}

TEST_CASE("a_picture_over_the_limits_is_refused_from_its_header_before_any_pixel_is_made") {
  support::MemoryFiles files;
  // 20,000 pixels wide: over the side limit (the decoder itself refuses a side over 16,384).
  assets::ImportContext wide = contextFor(files, "tex/wide.png", toBytes(pngHeaderOnly(20000, 1)));
  auto const tooWide = TextureImporter{}.import(wide);
  REQUIRE_FALSE(tooWide.has_value());
  CHECK(contains(tooWide.error(), "tex/wide.png"));

  // 16384 x 16384 is within the side limit but a gigabyte of pixels: over the byte limit.
  assets::ImportContext huge = contextFor(files, "tex/huge.png", toBytes(pngHeaderOnly(16384, 16384)));
  auto const tooBig = TextureImporter{}.import(huge);
  REQUIRE_FALSE(tooBig.has_value());
  CHECK(contains(tooBig.error(), "268435456"));

  // A picture of 8192 x 8192 is exactly the limit in level 0: with no chain it passes the header (and is then refused for the pixels it
  // does not have, since the header is all this file is), with the chain it is over, and the header says so.
  files.set("tex/flat.png.meta", R"({"mips": false})");
  files.files.rescan();
  assets::ImportContext flat = contextFor(files, "tex/flat.png", toBytes(pngHeaderOnly(8192, 8192)));
  REQUIRE(flat.loadSidecar().has_value());
  auto const atTheLimit = TextureImporter{}.import(flat);
  REQUIRE_FALSE(atTheLimit.has_value());
  CHECK(contains(atTheLimit.error(), "cannot decode"));
  CHECK_FALSE(contains(atTheLimit.error(), "over the limit"));
  assets::ImportContext chain = contextFor(files, "tex/chain.png", toBytes(pngHeaderOnly(8192, 8192)));
  auto const tooLong = TextureImporter{}.import(chain);
  REQUIRE_FALSE(tooLong.has_value());
  CHECK(contains(tooLong.error(), "over the limit"));
  CHECK(contains(tooLong.error(), "14 levels"));
}

TEST_CASE("the_layers_of_an_array_count_against_the_byte_limit_from_the_first_tile_on") {
  support::MemoryFiles files;
  putFile(files, "tiles/big.png", pngHeaderOnly(8192, 8192));
  files.files.rescan();
  auto importList = [&files](std::string_view json) {
    assets::ImportContext context = contextFor(files, "x.texarray.json", bytesOf(json));
    return TextureArrayImporter{}.import(context);
  };
  // One tile with no chain is exactly the limit (and then has no pixels); two are over it, before any tile is decoded.
  auto const one = importList(R"({"tiles": ["tiles/big.png"], "mips": false})");
  REQUIRE_FALSE(one.has_value());
  CHECK(contains(one.error(), "cannot decode"));
  auto const two = importList(R"({"tiles": ["tiles/big.png", "tiles/big.png"], "mips": false})");
  REQUIRE_FALSE(two.has_value());
  CHECK(contains(two.error(), "over the limit"));
  CHECK(contains(two.error(), "2 layers"));
}

TEST_CASE("pictures_one_pixel_wide_or_high_are_decoded") {
  for (auto const &[width, height] : std::vector<std::pair<std::uint32_t, std::uint32_t>>{{1, 1}, {1, 3}, {3, 1}}) {
    std::vector<std::uint8_t> const file = flatBmp(width, height, 9);
    auto const image = decodeImage(std::as_bytes(std::span(file.data(), file.size())), "tex/thin.bmp");
    REQUIRE(image.has_value());
    CHECK(image->width == width);
    CHECK(image->height == height);
    CHECK(image->pixels.size() == std::size_t{width} * height * 4);
  }
}

TEST_CASE("a_bmp_gives_the_same_picture_whether_its_rows_are_stored_from_the_top_or_the_bottom") {
  // Every pixel different, and heights odd and even: a row that is not where it belongs shows.
  auto const pixel = [](std::uint32_t x, std::uint32_t y) {
    return std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(x * 70), static_cast<std::uint8_t>(y * 40), static_cast<std::uint8_t>(x + y * 3)};
  };
  for (std::uint32_t const height : {1u, 2u, 3u, 4u, 5u}) {
    // `bmp24` stores the rows from the top (a negative height). The usual kind has a positive height and the picture's last row first.
    std::vector<std::uint8_t> bottomUp = support::bmp24(3, height, [&](std::uint32_t x, std::uint32_t row) { return pixel(x, height - 1 - row); });
    for (std::size_t i = 0; i < 4; ++i) {
      bottomUp[22 + i] = static_cast<std::uint8_t>(height >> (8 * i));
    }
    for (std::vector<std::uint8_t> const &file : {support::bmp24(3, height, pixel), bottomUp}) {
      std::vector<std::uint8_t> const before = file;
      auto const image = decodeImage(std::as_bytes(std::span(file.data(), file.size())), "tex/order.bmp");
      REQUIRE(image.has_value());
      CHECK(file == before);
      CHECK(image->width == 3);
      CHECK(image->height == height);
      REQUIRE(image->pixels.size() == std::size_t{3} * height * 4);
      for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < 3; ++x) {
          auto const expected = pixel(x, y);
          CHECK(image->pixels[(y * 3 + x) * 4 + 0] == expected[0]);
          CHECK(image->pixels[(y * 3 + x) * 4 + 1] == expected[1]);
          CHECK(image->pixels[(y * 3 + x) * 4 + 2] == expected[2]);
        }
      }
    }
  }
}

TEST_CASE("a_top_down_bmp_of_the_most_rows_is_decoded_and_one_row_more_is_refused") {
  auto const pixel = [](std::uint32_t, std::uint32_t y) { return std::array<std::uint8_t, 3>{static_cast<std::uint8_t>(y), static_cast<std::uint8_t>(y >> 8), 7}; };
  std::vector<std::uint8_t> const most = support::bmp24(1, maxDimension, pixel);
  auto const image = decodeImage(std::as_bytes(std::span(most.data(), most.size())), "tex/tall.bmp");
  REQUIRE(image.has_value());
  REQUIRE(image->height == maxDimension);
  CHECK(image->pixels[0] == 0);
  CHECK(image->pixels[std::size_t{maxDimension - 1} * 4 + 0] == 255);
  CHECK(image->pixels[std::size_t{maxDimension - 1} * 4 + 1] == 63);

  std::vector<std::uint8_t> const over = support::bmp24(1, maxDimension + 1, pixel);
  auto const refused = decodeImage(std::as_bytes(std::span(over.data(), over.size())), "tex/over.bmp");
  REQUIRE_FALSE(refused.has_value());
  CHECK(contains(refused.error(), "tex/over.bmp"));
  CHECK(contains(refused.error(), "16385"));
}

TEST_CASE("every_problem_of_a_sidecar_or_an_array_file_is_reported_one_to_a_line_and_the_warnings_of_an_array_are_logged") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  support::MemoryFiles files;
  files.set("tex/two.bmp.meta", R"({"srgb": 3, "mips": "yes"})");
  putFile(files, "tiles/a.bmp", flatBmp(2, 2, 1));
  files.files.rescan();

  assets::ImportContext sidecar = contextFor(files, "tex/two.bmp", toBytes(flatBmp(2, 2, 1)));
  REQUIRE(sidecar.loadSidecar().has_value());
  auto const sidecarResult = TextureImporter{}.import(sidecar);
  REQUIRE_FALSE(sidecarResult.has_value());
  CHECK(std::ranges::count(sidecarResult.error(), '\n') == 1);
  CHECK(contains(sidecarResult.error(), "srgb"));
  CHECK(contains(sidecarResult.error(), "mips"));

  assets::ImportContext both = contextFor(files, "x.texarray.json", bytesOf(R"({"tiles": ["tiles/a.bmp"], "srgb": 3, "mips": "yes"})"));
  auto const bothResult = TextureArrayImporter{}.import(both);
  REQUIRE_FALSE(bothResult.has_value());
  CHECK(std::ranges::count(bothResult.error(), '\n') == 1);

  assets::ImportContext warned = contextFor(files, "w.texarray.json", bytesOf(R"({"tiles": ["tiles/a.bmp"], "gamma": 2.2})"));
  CHECK(TextureArrayImporter{}.import(warned).has_value());
  CHECK(warningsAbout(sink, "render.textures", "gamma") == 1);
}

TEST_CASE("a_tile_that_differs_in_only_one_side_is_refused") {
  support::MemoryFiles files;
  putFile(files, "tiles/a.bmp", flatBmp(2, 2, 10));
  putFile(files, "tiles/wide.bmp", flatBmp(4, 2, 10));
  putFile(files, "tiles/tall.bmp", flatBmp(2, 4, 10));
  files.files.rescan();
  for (char const *odd : {"tiles/wide.bmp", "tiles/tall.bmp"}) {
    assets::ImportContext context = contextFor(files, "x.texarray.json", bytesOf(std::format(R"({{"tiles": ["tiles/a.bmp", "{}"]}})", odd)));
    auto const result = TextureArrayImporter{}.import(context);
    INFO(odd);
    REQUIRE_FALSE(result.has_value());
    CHECK(contains(result.error(), odd));
    CHECK(contains(result.error(), "all one size"));
  }
}

TEST_CASE("an_array_of_exactly_the_most_tiles_is_made") {
  support::MemoryFiles files;
  putFile(files, "tiles/a.bmp", flatBmp(1, 1, 7));
  files.files.rescan();
  std::string list = R"({"tiles": [)";
  for (int i = 0; i < 2048; ++i) {
    list += i == 0 ? "\"tiles/a.bmp\"" : ",\"tiles/a.bmp\"";
  }
  list += "]}";
  assets::ImportContext context = contextFor(files, "all.texarray.json", bytesOf(list));
  auto const cooked = TextureArrayImporter{}.import(context);
  std::string const why = cooked ? std::string() : cooked.error();
  INFO(why);
  REQUIRE(cooked.has_value());
  auto const texture = decodeCooked(*cooked, "all.texarray.json");
  REQUIRE(texture.has_value());
  CHECK(texture->layers == 2048);
}

TEST_CASE("a_texture_array_has_a_layer_for_each_tile_and_a_dependency_on_each") {
  support::MemoryFiles files;
  putFile(files, "tiles/a.bmp", flatBmp(2, 2, 10));
  putFile(files, "tiles/b.bmp", flatBmp(2, 2, 100));
  putFile(files, "tiles/c.bmp", flatBmp(2, 2, 250));
  files.files.rescan();
  assets::ImportContext context =
      contextFor(files, "blocks.texarray.json", bytesOf(R"({"tiles": ["tiles/a.bmp", "tiles/b.bmp", "tiles/c.bmp"]})"));
  auto const cooked = TextureArrayImporter{}.import(context);
  REQUIRE(cooked.has_value());
  auto const texture = decodeCooked(*cooked, "blocks.texarray.json");
  REQUIRE(texture.has_value());
  CHECK(texture->kind == TextureKind::Array2D);
  CHECK(texture->filter == TextureFilter::Nearest);
  CHECK(texture->layers == 3);
  CHECK(texture->mips == 2);
  std::span<std::uint8_t const> const level0 = levelOf(*texture, 0);
  CHECK(level0[0] == 10);
  CHECK(level0[16] == 100);
  CHECK(level0[32] == 250);
  std::span<std::uint8_t const> const level1 = levelOf(*texture, 1);
  REQUIRE(level1.size() == 12);
  CHECK(level1[0] == 10);
  CHECK(level1[4] == 100);
  CHECK(level1[8] == 250);

  REQUIRE(context.dependencies().size() == 3);
  CHECK(context.dependencies()[0].path == "tiles/a.bmp");
  CHECK(context.dependencies()[1].path == "tiles/b.bmp");
  CHECK(context.dependencies()[2].path == "tiles/c.bmp");
}

TEST_CASE("a_texture_array_that_cannot_be_made_says_which_tile_and_why") {
  support::MemoryFiles files;
  putFile(files, "tiles/a.bmp", flatBmp(2, 2, 10));
  putFile(files, "tiles/big.bmp", flatBmp(4, 4, 10));
  putFile(files, "tiles/bad.bmp", {1, 2, 3});
  files.files.rescan();

  auto importList = [&files](std::string_view json) {
    assets::ImportContext context = contextFor(files, "x.texarray.json", bytesOf(json));
    return TextureArrayImporter{}.import(context);
  };

  auto const empty = importList(R"({"tiles": []})");
  REQUIRE_FALSE(empty.has_value());
  CHECK(contains(empty.error(), "1 to 2048 tiles"));

  auto const missing = importList(R"({"tiles": ["tiles/a.bmp", "tiles/none.bmp"]})");
  REQUIRE_FALSE(missing.has_value());
  CHECK(contains(missing.error(), "tiles/none.bmp"));

  auto const escaping = importList(R"({"tiles": ["../secret.bmp"]})");
  REQUIRE_FALSE(escaping.has_value());
  CHECK(contains(escaping.error(), "../secret.bmp"));
  CHECK(contains(escaping.error(), "not a path"));

  auto const sizes = importList(R"({"tiles": ["tiles/a.bmp", "tiles/big.bmp"]})");
  REQUIRE_FALSE(sizes.has_value());
  CHECK(contains(sizes.error(), "tiles/big.bmp"));
  CHECK(contains(sizes.error(), "4 x 4"));
  CHECK(contains(sizes.error(), "2 x 2"));

  auto const broken = importList(R"({"tiles": ["tiles/bad.bmp"]})");
  REQUIRE_FALSE(broken.has_value());
  CHECK(contains(broken.error(), "tiles/bad.bmp"));

  auto const syntax = importList("{\n  \"tiles\": [\n");
  REQUIRE_FALSE(syntax.has_value());
  CHECK(contains(syntax.error(), "x.texarray.json:"));

  auto const wrongType = importList(R"({"tiles": "tiles/a.bmp"})");
  REQUIRE_FALSE(wrongType.has_value());
  CHECK(contains(wrongType.error(), "x.texarray.json"));

  std::string many = R"({"tiles": [)";
  for (int i = 0; i < 2049; ++i) {
    many += i == 0 ? "\"tiles/a.bmp\"" : ",\"tiles/a.bmp\"";
  }
  many += "]}";
  auto const tooMany = importList(many);
  REQUIRE_FALSE(tooMany.has_value());
  CHECK(contains(tooMany.error(), "2049"));
}

TEST_CASE("a_texture_array_can_be_cooked_for_data_and_without_a_chain") {
  support::MemoryFiles files;
  putFile(files, "tiles/a.bmp", flatBmp(4, 4, 10));
  files.files.rescan();
  assets::ImportContext context =
      contextFor(files, "d.texarray.json", bytesOf(R"({"tiles": ["tiles/a.bmp"], "srgb": false, "mips": false, "filter": "linear"})"));
  auto const cooked = TextureArrayImporter{}.import(context);
  REQUIRE(cooked.has_value());
  auto const texture = decodeCooked(*cooked, "d.texarray.json");
  REQUIRE(texture.has_value());
  CHECK(texture->kind == TextureKind::Array2D);
  CHECK(texture->layers == 1);
  CHECK(texture->format == TextureFormat::R8G8B8A8Unorm);
  CHECK(texture->filter == TextureFilter::Linear);
  CHECK(texture->mips == 1);
}
