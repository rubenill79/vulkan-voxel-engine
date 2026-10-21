#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Serialization/Binary.hpp"
#include "Shaders/ShaderBinary.hpp"

using namespace shaders;

namespace {

/** The five words of a SPIR-V header and nothing else: not a program, but a module as far as the decoder looks. */
std::vector<std::uint8_t> header(std::uint32_t magic = 0x07230203) {
  std::vector<std::uint8_t> bytes(20, 0);
  std::memcpy(bytes.data(), &magic, sizeof magic);
  return bytes;
}

std::vector<std::uint8_t> encode(ShaderBinary const &binary) {
  auto encoded = serialization::toBinary(binary);
  REQUIRE(encoded.has_value());
  return std::move(*encoded);
}

std::span<std::byte const> asBytes(std::vector<std::uint8_t> const &bytes) {
  return {reinterpret_cast<std::byte const *>(bytes.data()), bytes.size()};
}

} // namespace

TEST_CASE("a_shader_binary_goes_through_the_binary_format_and_the_decoder_unchanged") {
  ShaderBinary original;
  original.spirv = header();
  original.spirv.insert(original.spirv.end(), {1, 2, 3, 4});
  original.entries = {ShaderEntry{"vertexMain", 1}, ShaderEntry{"fragmentMain", 16}};

  auto const decoded = shaderDecoder()(asBytes(encode(original)), "shaders/x.slang");
  REQUIRE(decoded.has_value());
  CHECK(decoded->spirv == original.spirv);
  REQUIRE(decoded->entries.size() == 2);
  CHECK(decoded->entries[0].name == "vertexMain");
  CHECK(decoded->entries[0].stage == 1);
  CHECK(decoded->entries[1].name == "fragmentMain");
  CHECK(decoded->entries[1].stage == 16);
}

TEST_CASE("the_decoder_refuses_what_is_not_spirv_and_says_which_file_it_was") {
  ShaderBinary wrongMagic;
  wrongMagic.spirv = header(0x12345678);
  auto const magic = shaderDecoder()(asBytes(encode(wrongMagic)), "shaders/a.slang");
  REQUIRE_FALSE(magic.has_value());
  CHECK(magic.error().contains("shaders/a.slang"));
  CHECK(magic.error().contains("0x12345678"));

  ShaderBinary notWords;
  notWords.spirv = header();
  notWords.spirv.push_back(0);
  CHECK_FALSE(shaderDecoder()(asBytes(encode(notWords)), "shaders/b.slang").has_value());

  ShaderBinary tooShort;
  tooShort.spirv = {3, 2, 35, 7};
  CHECK_FALSE(shaderDecoder()(asBytes(encode(tooShort)), "shaders/c.slang").has_value());

  // Four words with the right first one are still not a header (five words).
  ShaderBinary fourWords;
  fourWords.spirv = header();
  fourWords.spirv.resize(16);
  CHECK_FALSE(shaderDecoder()(asBytes(encode(fourWords)), "shaders/c4.slang").has_value());

  ShaderBinary empty;
  CHECK_FALSE(shaderDecoder()(asBytes(encode(empty)), "shaders/d.slang").has_value());

  std::vector<std::uint8_t> const garbage{'n', 'o', 't', ' ', 'b', 'i', 'n', 'a', 'r', 'y'};
  auto const damaged = shaderDecoder()(asBytes(garbage), "shaders/e.slang");
  REQUIRE_FALSE(damaged.has_value());
  CHECK(damaged.error().contains("shaders/e.slang"));
}

TEST_CASE("an_entry_point_is_found_by_its_name") {
  ShaderBinary binary;
  binary.entries = {ShaderEntry{"vertexMain", 1}, ShaderEntry{"fragmentMain", 16}};
  REQUIRE(binary.find("fragmentMain") != nullptr);
  CHECK(binary.find("fragmentMain")->stage == 16);
  CHECK(binary.find("vertexMain")->stage == 1);
  CHECK(binary.find("computeMain") == nullptr);
  CHECK(binary.find("") == nullptr);
}

TEST_CASE("a_module_larger_than_the_limit_for_files_from_outside_is_decoded_because_the_cache_is_the_programs_own") {
  // The cooked cache is written by this program, so the decoder reads it with the trusted limits: a big module (a ray tracing
  // shader with everything inlined can pass 16 MiB) is not refused as if it were a mod's file.
  ShaderBinary big;
  big.spirv = header();
  big.spirv.resize(std::size_t{17} << 20, 0);
  big.entries.push_back(ShaderEntry{"main", 1});
  auto const decoded = shaderDecoder()(asBytes(encode(big)), "shaders/big.slang");
  REQUIRE_MESSAGE(decoded.has_value(), decoded.error());
  CHECK(decoded->spirv.size() == (std::size_t{17} << 20));
  CHECK(decoded->entries.size() == 1);
}
