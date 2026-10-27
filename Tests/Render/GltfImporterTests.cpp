#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <memory_resource>
#include <random>
#include <span>
#include <string>
#include <type_traits>
#include <vector>

#include <doctest/doctest.h>

#include "Assets/Importer.hpp"
#include "Logging/Log.hpp"
#include "Math/Hash.hpp"
#include "Models/GltfImporter.hpp"
#include "Serialization/Base64.hpp"
#include "Serialization/Binary.hpp"
#include "Support/GltfBuilders.hpp"
#include "Support/ImageBuilders.hpp"
#include "Support/MemoryFiles.hpp"

using namespace models;

namespace {

using support::BinBuffer;
using support::GltfParts;
using support::toBytes;

std::pmr::memory_resource &heap() { return *std::pmr::get_default_resource(); }

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

/** Whether the text has any of the parts, which are separated by `|` (tinygltf checks some ranges before this importer does). */
bool containsAny(std::string_view text, std::string_view parts) {
  while (true) {
    std::size_t const bar = parts.find('|');
    if (contains(text, parts.substr(0, bar))) {
      return true;
    }
    if (bar == std::string_view::npos) {
      return false;
    }
    parts.remove_prefix(bar + 1);
  }
}

bool sameBytes(std::vector<std::uint8_t> const &a, std::vector<std::uint8_t> const &b) { return a == b; }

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

assets::ImportContext contextFor(support::MemoryFiles &files, std::string path, std::vector<std::uint8_t> const &source) {
  return assets::ImportContext(files.files, heap(), std::move(path), toBytes(source));
}

/** Cook a file with no other files around it. */
std::expected<ModelBinary, std::string> cook(std::vector<std::uint8_t> const &bytes, std::string const &path = "models/m.glb") {
  support::MemoryFiles files;
  assets::ImportContext context = contextFor(files, path, bytes);
  return cookModel(context);
}

std::expected<ModelBinary, std::string> cookParts(GltfParts const &parts, BinBuffer const &bin) {
  return cook(support::glb(support::gltfJson(parts), bin.bytes));
}

/** The standard triangle, ready to cook. */
std::expected<ModelBinary, std::string> cookTriangle() { return cookParts(support::triangleParts(), support::triangleBin()); }

ModelVertex vertexOf(ModelPrimitive const &primitive, std::size_t index) {
  ModelVertex vertex;
  std::memcpy(&vertex, primitive.vertices.data() + index * vertexBytes, vertexBytes);
  return vertex;
}

std::uint32_t indexOf(ModelPrimitive const &primitive, std::size_t index) {
  std::uint32_t value;
  std::memcpy(&value, primitive.indices.data() + index * indexBytes, indexBytes);
  return value;
}

std::vector<std::uint8_t> encoded(ModelBinary const &model) {
  auto const bytes = serialization::toBinary(model);
  REQUIRE(bytes.has_value());
  return *bytes;
}

std::uint64_t hashOf(std::vector<std::uint8_t> const &bytes) {
  math::Hasher64 hasher;
  hasher.update(bytes.data(), bytes.size());
  return hasher.digest();
}

} // namespace

// ---------------------------------------------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_triangle_is_cooked_with_its_vertices_indices_and_bounds_exactly") {
  auto const model = cookTriangle();
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == 1);
  CHECK(model->nodes[0].parent == -1);
  CHECK(model->nodes[0].mesh == 0);
  REQUIRE(model->meshes.size() == 1);
  CHECK(model->meshes[0].name == "tri");
  REQUIRE(model->meshes[0].primitives.size() == 1);
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  CHECK(primitive.material == -1);
  CHECK(primitive.vertexCount == 3);
  CHECK(primitive.indexCount == 3);
  ModelVertex const second = vertexOf(primitive, 1);
  CHECK(second.position[0] == 1.0f);
  CHECK(second.position[1] == 0.0f);
  CHECK(second.normal[2] == 1.0f);
  CHECK(second.texcoord[0] == 1.0f);
  CHECK(second.texcoord[1] == 0.0f);
  CHECK(indexOf(primitive, 0) == 0);
  CHECK(indexOf(primitive, 1) == 1);
  CHECK(indexOf(primitive, 2) == 2);
  CHECK(primitive.boundsMin == glm::vec3(0, 0, 0));
  CHECK(primitive.boundsMax == glm::vec3(1, 1, 0));
  CHECK(validate(*model).has_value());
}

TEST_CASE("the_cooked_bytes_decode_and_encode_to_the_same_bytes") {
  auto const model = cookTriangle();
  REQUIRE(model.has_value());
  std::vector<std::uint8_t> const bytes = encoded(*model);
  auto const decoded = modelDecoder()(std::as_bytes(std::span(bytes.data(), bytes.size())), "m.glb");
  REQUIRE(decoded.has_value());
  CHECK(sameBytes(encoded(*decoded), bytes));
}

TEST_CASE("without_normals_a_primitive_is_shaded_flat_with_a_vertex_for_each_corner") {
  // A quad of two triangles sharing two vertices, in the XY plane, counter-clockwise: every normal is +Z, and the six corners are six vertices.
  BinBuffer bin;
  bin.floats({0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0});
  bin.u16s({0, 1, 2, 0, 2, 3});
  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0},"indices":1}]}])";
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5123,"count":6,"type":"SCALAR"}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  CHECK(primitive.vertexCount == 6);
  CHECK(primitive.indexCount == 6);
  for (std::size_t v = 0; v < 6; ++v) {
    CHECK(vertexOf(primitive, v).normal[0] == 0.0f);
    CHECK(vertexOf(primitive, v).normal[1] == 0.0f);
    CHECK(vertexOf(primitive, v).normal[2] == 1.0f);
    CHECK(indexOf(primitive, v) == v);
  }
  // The second triangle is (0,0) (1,1) (0,1).
  CHECK(vertexOf(primitive, 4).position[0] == 1.0f);
  CHECK(vertexOf(primitive, 4).position[1] == 1.0f);
  CHECK(vertexOf(primitive, 5).position[0] == 0.0f);
  CHECK(vertexOf(primitive, 5).position[1] == 1.0f);
}

TEST_CASE("a_degenerate_triangle_without_normals_gets_a_normal_that_is_a_number") {
  BinBuffer bin;
  bin.floats({1, 1, 1, 1, 1, 1, 1, 1, 1});
  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0}}]}])";
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":36}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  ModelVertex const vertex = vertexOf(model->meshes[0].primitives[0], 0);
  CHECK(vertex.normal[0] == 0.0f);
  CHECK(vertex.normal[1] == 1.0f);
  CHECK(vertex.normal[2] == 0.0f);
}

TEST_CASE("a_primitive_without_indices_draws_its_vertices_in_order_and_without_texture_coordinates_has_zeros") {
  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1}}]}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  REQUIRE(primitive.indexCount == 3);
  CHECK(indexOf(primitive, 0) == 0);
  CHECK(indexOf(primitive, 1) == 1);
  CHECK(indexOf(primitive, 2) == 2);
  CHECK(vertexOf(primitive, 2).texcoord[0] == 0.0f);
  CHECK(vertexOf(primitive, 2).texcoord[1] == 0.0f);
}

namespace {

/** Four vertices with normals and no indices, drawn in `mode`. */
std::expected<ModelBinary, std::string> cookFour(int mode) {
  BinBuffer bin;
  bin.floats({0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0});
  bin.floats({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1});
  GltfParts parts = support::triangleParts();
  parts.meshes = std::format(R"([{{"primitives":[{{"attributes":{{"POSITION":0,"NORMAL":1}},"mode":{}}}]}}])", mode);
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":48}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC3"}])";
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

} // namespace

TEST_CASE("a_triangle_strip_and_a_fan_become_lists_with_the_winding_kept") {
  auto const strip = cookFour(5);
  REQUIRE(strip.has_value());
  ModelPrimitive const &s = strip->meshes[0].primitives[0];
  REQUIRE(s.indexCount == 6);
  std::array<std::uint32_t, 6> const wantedStrip{0, 1, 2, 2, 1, 3};
  for (std::size_t i = 0; i < 6; ++i) {
    CHECK(indexOf(s, i) == wantedStrip[i]);
  }
  auto const fan = cookFour(6);
  REQUIRE(fan.has_value());
  ModelPrimitive const &f = fan->meshes[0].primitives[0];
  REQUIRE(f.indexCount == 6);
  std::array<std::uint32_t, 6> const wantedFan{0, 1, 2, 0, 2, 3};
  for (std::size_t i = 0; i < 6; ++i) {
    CHECK(indexOf(f, i) == wantedFan[i]);
  }
}

TEST_CASE("points_and_lines_are_left_out_with_one_warning_and_the_mesh_keeps_its_triangles") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0},"mode":0},{"attributes":{"POSITION":0,"NORMAL":1},"indices":3},{"attributes":{"POSITION":0},"mode":1}]}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  CHECK(model->meshes[0].primitives.size() == 1);
  CHECK(warningsAbout(sink, "render.models", "2 primitives that are points or lines") == 1);
}

TEST_CASE("an_attribute_the_engine_does_not_use_is_named_in_the_warning_and_a_quantized_one_is_read")  {
  // Positions as normalized shorts (KHR_mesh_quantization): 32767 is 1.0 and -32767 is -1.0, the specification's formula.
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  BinBuffer bin;
  bin.u16s({0, 0, 0, 0, 32767, 0, 0, 0, 0xFFFF, 0, 0, 0});
  GltfParts parts = support::triangleParts();
  parts.extra = R"("extensionsUsed":["KHR_mesh_quantization"],"extensionsRequired":["KHR_mesh_quantization"],)";
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"COLOR_0":0}}]}])";
  // Three VEC3 of unsigned shorts, each element padded to 8 bytes by a stride of 8.
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":24,"byteStride":8}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5123,"normalized":true,"count":3,"type":"VEC3"}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  CHECK(vertexOf(primitive, 0).position[0] == 0.0f);
  // The stride is 8 bytes, so element 1 starts at the fifth short: 32767 of 65535.
  CHECK(vertexOf(primitive, 1).position[0] == 32767.0f / 65535.0f);
  CHECK(warningsAbout(sink, "render.models", "COLOR_0") == 1);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Nodes
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("nodes_come_out_parents_first_in_the_order_of_a_depth_first_walk_and_a_shared_mesh_is_cooked_once") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  GltfParts parts = support::triangleParts();
  parts.nodes = R"([{"name":"root","children":[2,1]},{"name":"b","mesh":0},{"name":"a","mesh":0,"children":[3]},{"name":"c"},{"name":"lost","mesh":0}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == 4);
  std::array<std::string, 4> const names{"root", "a", "c", "b"};
  std::array<std::int32_t, 4> const parents{-1, 0, 1, 0};
  std::array<std::int32_t, 4> const meshes{-1, 0, -1, 0};
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(model->nodes[i].name == names[i]);
    CHECK(model->nodes[i].parent == parents[i]);
    CHECK(model->nodes[i].mesh == meshes[i]);
  }
  CHECK(model->meshes.size() == 1);
  CHECK(warningsAbout(sink, "render.models", "1 nodes outside the scene") == 1);
}

TEST_CASE("the_default_scene_is_the_one_a_file_names_and_a_file_with_no_scenes_uses_its_nodes_without_a_parent") {
  GltfParts parts = support::triangleParts();
  parts.scenes = R"([{"nodes":[0]},{"nodes":[1]}])";
  parts.scene = "1";
  parts.nodes = R"([{"name":"zero","mesh":0},{"name":"one","children":[2]},{"name":"two"}])";
  auto const second = cookParts(parts, support::triangleBin());
  REQUIRE(second.has_value());
  REQUIRE(second->nodes.size() == 2);
  CHECK(second->nodes[0].name == "one");
  CHECK(second->nodes[1].name == "two");

  parts.scenes.clear();
  auto const none = cookParts(parts, support::triangleBin());
  REQUIRE(none.has_value());
  REQUIRE(none->nodes.size() == 3);
  CHECK(none->nodes[0].name == "zero");
  CHECK(none->nodes[1].name == "one");
  CHECK(none->nodes[2].name == "two");
  CHECK(none->nodes[2].parent == 1);
}

TEST_CASE("a_translation_a_rotation_and_a_scale_are_kept_and_the_rotation_is_made_a_unit_quaternion") {
  GltfParts parts = support::triangleParts();
  parts.nodes = R"([{"mesh":0,"translation":[1,2,3],"rotation":[0,0,2,2],"scale":[4,5,6]}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  ModelNode const &node = model->nodes[0];
  CHECK(node.translation == glm::vec3(1, 2, 3));
  CHECK(node.scale == glm::vec3(4, 5, 6));
  float const half = static_cast<float>(1.0 / std::sqrt(2.0));
  CHECK(node.rotation.x == 0.0f);
  CHECK(node.rotation.z == doctest::Approx(half).epsilon(1e-6));
  CHECK(node.rotation.w == doctest::Approx(half).epsilon(1e-6));
}

TEST_CASE("a_matrix_is_taken_apart_into_a_translation_a_rotation_and_a_scale_and_a_mirror_makes_the_x_scale_negative") {
  GltfParts parts = support::triangleParts();
  // Column-major: a quarter turn about Z, a scale of 2, a move of (1, 2, 3).
  parts.nodes = R"([{"mesh":0,"matrix":[0,2,0,0, -2,0,0,0, 0,0,2,0, 1,2,3,1]},{"mesh":0,"matrix":[-1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]}])";
  parts.scenes = R"([{"nodes":[0,1]}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == 2);
  float const half = static_cast<float>(1.0 / std::sqrt(2.0));
  ModelNode const &turned = model->nodes[0];
  CHECK(turned.translation == glm::vec3(1, 2, 3));
  CHECK(turned.scale.x == doctest::Approx(2.0f).epsilon(1e-6));
  CHECK(turned.scale.y == doctest::Approx(2.0f).epsilon(1e-6));
  CHECK(turned.scale.z == doctest::Approx(2.0f).epsilon(1e-6));
  CHECK(turned.rotation.z == doctest::Approx(half).epsilon(1e-6));
  CHECK(turned.rotation.w == doctest::Approx(half).epsilon(1e-6));
  ModelNode const &mirrored = model->nodes[1];
  CHECK(mirrored.scale.x == doctest::Approx(-1.0f).epsilon(1e-6));
  CHECK(mirrored.scale.y == doctest::Approx(1.0f).epsilon(1e-6));
  CHECK(mirrored.rotation.w == doctest::Approx(1.0f).epsilon(1e-6));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Materials and images
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

std::vector<std::uint8_t> checkerPng(std::uint32_t size) {
  std::vector<std::uint8_t> pixels(std::size_t{size} * size * 4);
  for (std::uint32_t y = 0; y < size; ++y) {
    for (std::uint32_t x = 0; x < size; ++x) {
      std::size_t const at = (std::size_t{y} * size + x) * 4;
      pixels[at] = static_cast<std::uint8_t>(x * 40);
      pixels[at + 1] = static_cast<std::uint8_t>(y * 40);
      pixels[at + 2] = static_cast<std::uint8_t>((x + y) * 20);
      pixels[at + 3] = 255;
    }
  }
  return support::png(size, size, pixels);
}

/** The triangle with a PNG in its buffer as buffer view 4, and a material that uses it in every way the importer reads. */
std::pair<GltfParts, BinBuffer> texturedTriangle() {
  BinBuffer bin = support::triangleBin();
  std::vector<std::uint8_t> const png = checkerPng(4);
  std::size_t const offset = bin.addBytes(png);
  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"name":"tri","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
  parts.bufferViews.pop_back();
  parts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":{}}}])", offset, png.size());
  parts.images = R"([{"bufferView":4,"mimeType":"image/png","name":"checker"}])";
  parts.samplers = R"([{"magFilter":9728,"wrapS":33071,"wrapT":33648}])";
  parts.textures = R"([{"source":0,"sampler":0}])";
  parts.materials =
      R"([{"name":"m","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,1,0.5],"metallicFactor":0.2,"roughnessFactor":0.7,)"
      R"("baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0}},"normalTexture":{"index":0,"scale":0.5},)"
      R"("emissiveFactor":[1,0,0],"alphaMode":"MASK","alphaCutoff":0.3,"doubleSided":true}])";
  parts.bufferLength = bin.paddedSize();
  return {parts, bin};
}

} // namespace

TEST_CASE("a_material_keeps_its_factors_and_an_image_used_as_colour_and_as_data_is_cooked_twice") {
  auto [parts, bin] = texturedTriangle();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  REQUIRE(model->materials.size() == 1);
  ModelMaterial const &material = model->materials[0];
  CHECK(material.name == "m");
  CHECK(material.baseColor == glm::vec4(0.5f, 0.25f, 1.0f, 0.5f));
  CHECK(material.metallic == 0.2f);
  CHECK(material.roughness == 0.7f);
  CHECK(material.emissive == glm::vec3(1, 0, 0));
  CHECK(material.normalScale == 0.5f);
  CHECK(material.occlusionStrength == 1.0f);
  CHECK(material.alphaMode == AlphaMode::Mask);
  CHECK(material.alphaCutoff == 0.3f);
  CHECK(material.doubleSided);
  CHECK(model->meshes[0].primitives[0].material == 0);

  // Base colour is sRGB; metallic-roughness and normal are data and share one linear image.
  REQUIRE(model->images.size() == 2);
  CHECK(model->images[0].texture.format == textures::TextureFormat::R8G8B8A8Srgb);
  CHECK(model->images[1].texture.format == textures::TextureFormat::R8G8B8A8Unorm);
  CHECK(model->images[0].name == "checker");
  CHECK(model->images[0].texture.mips == 3);
  CHECK(material.baseColorTexture.image == 0);
  CHECK(material.metallicRoughnessTexture.image == 1);
  CHECK(material.normalTexture.image == 1);
  CHECK(material.occlusionTexture.image == -1);
  // The sampler of the file: nearest, clamped in u and mirrored in v.
  CHECK(material.baseColorTexture.nearest);
  CHECK(material.baseColorTexture.wrapU == Wrap::Clamp);
  CHECK(material.baseColorTexture.wrapV == Wrap::Mirror);
  CHECK(validate(*model).has_value());
}

TEST_CASE("a_primitive_with_no_material_has_none_and_an_empty_material_has_the_gltf_defaults") {
  auto const plain = cookTriangle();
  REQUIRE(plain.has_value());
  CHECK(plain->meshes[0].primitives[0].material == -1);
  CHECK(plain->materials.empty());

  GltfParts parts = support::triangleParts();
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
  parts.materials = "[{}]";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->materials.size() == 1);
  ModelMaterial const &material = model->materials[0];
  CHECK(model->meshes[0].primitives[0].material == 0);
  CHECK(material.baseColor == glm::vec4(1));
  CHECK(material.metallic == 1.0f);
  CHECK(material.roughness == 1.0f);
  CHECK(material.emissive == glm::vec3(0));
  CHECK(material.normalScale == 1.0f);
  CHECK(material.occlusionStrength == 1.0f);
  CHECK(material.alphaMode == AlphaMode::Opaque);
  CHECK(material.alphaCutoff == 0.5f);
  CHECK_FALSE(material.doubleSided);
  CHECK(material.baseColorTexture.image == -1);
  CHECK(model->images.empty());
}

TEST_CASE("a_material_no_primitive_uses_and_an_image_no_material_uses_are_not_cooked") {
  auto [parts, bin] = texturedTriangle();
  parts.materials = parts.materials.substr(0, parts.materials.size() - 1) +
                    R"(,{"name":"unused","pbrMetallicRoughness":{"baseColorTexture":{"index":1}}}])";
  parts.textures = R"([{"source":0},{"source":1}])";
  parts.images = R"([{"bufferView":4,"mimeType":"image/png"},{"bufferView":4,"mimeType":"image/png"}])";
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  CHECK(model->materials.size() == 1);
  CHECK(model->images.size() == 2);
}

TEST_CASE("a_texture_on_another_coordinate_set_is_dropped_with_a_warning") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  auto [parts, bin] = texturedTriangle();
  parts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":1}}}])";
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  CHECK(model->materials[0].baseColorTexture.image == -1);
  CHECK(model->images.empty());
  CHECK(warningsAbout(sink, "render.models", "texture coordinate set other than 0") == 1);
}

TEST_CASE("an_image_in_a_data_uri_of_a_gltf_and_a_buffer_in_a_data_uri_are_read") {
  auto [parts, bin] = texturedTriangle();
  std::vector<std::uint8_t> const png = checkerPng(4);
  parts.images = std::format(R"([{{"uri":"data:image/png;base64,{}","name":"checker"}}])", serialization::encodeBase64(png));
  parts.bufferUri = "data:application/octet-stream;base64," + serialization::encodeBase64(bin.bytes);
  std::string const json = support::gltfJson(parts);
  auto const fromText = cook(std::vector<std::uint8_t>(json.begin(), json.end()), "models/m.gltf");
  REQUIRE(fromText.has_value());

  // The same model as a GLB gives the same cooked bytes.
  auto const [glbParts, glbBin] = texturedTriangle();
  auto const fromGlb = cookParts(glbParts, glbBin);
  REQUIRE(fromGlb.has_value());
  CHECK(sameBytes(encoded(*fromText), encoded(*fromGlb)));
}

TEST_CASE("files_a_gltf_names_are_dependencies_and_a_percent_encoded_name_is_found") {
  support::MemoryFiles files;
  auto [parts, bin] = texturedTriangle();
  std::vector<std::uint8_t> const png = checkerPng(4);
  parts.images = R"([{"uri":"my%20tex.png"}])";
  parts.bufferUri = "m.bin";
  std::string const json = support::gltfJson(parts);
  putFile(files, "models/a/m.bin", bin.bytes);
  putFile(files, "models/a/my tex.png", png);
  files.files.rescan();
  assets::ImportContext context = contextFor(files, "models/a/m.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
  auto const model = cookModel(context);
  REQUIRE(model.has_value());
  CHECK(model->images.size() == 2);
  std::vector<std::string> paths;
  for (assets::Dependency const &dependency : context.dependencies()) {
    paths.push_back(dependency.path);
  }
  CHECK(std::find(paths.begin(), paths.end(), "models/a/m.bin") != paths.end());
  CHECK(std::find(paths.begin(), paths.end(), "models/a/my tex.png") != paths.end());
}

TEST_CASE("a_file_name_that_leaves_the_folder_or_the_virtual_files_is_refused_not_read") {
  for (std::string const uri : {"../secret.png", "..%2Fsecret.png", "a%5Cb.png", "C:/x.png", "/etc/x.png", "x%00.png"}) {
    support::MemoryFiles files;
    auto [parts, bin] = texturedTriangle();
    parts.images = std::format(R"([{{"uri":"{}"}}])", uri);
    putFile(files, "secret.png", checkerPng(2));
    files.files.rescan();
    std::string const json = support::gltfJson(parts);
    std::vector<std::uint8_t> const file = support::glb(json, bin.bytes);
    assets::ImportContext context = contextFor(files, "models/m.glb", file);
    auto const model = cookModel(context);
    INFO(uri);
    CHECK_FALSE(model.has_value());
    for (assets::Dependency const &dependency : context.dependencies()) {
      CHECK(dependency.path != "secret.png");
    }
  }
}

TEST_CASE("a_missing_external_buffer_or_image_names_the_file") {
  support::MemoryFiles files;
  {
    GltfParts parts = support::triangleParts();
    parts.bufferUri = "missing.bin";
    std::string const json = support::gltfJson(parts);
    assets::ImportContext context = contextFor(files, "models/m.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
    auto const model = cookModel(context);
    REQUIRE_FALSE(model.has_value());
    CHECK(contains(model.error(), "no file 'models/missing.bin'"));
  }
  {
    auto [parts, bin] = texturedTriangle();
    parts.images = R"([{"uri":"gone.png"}])";
    std::vector<std::uint8_t> const file = support::glb(support::gltfJson(parts), bin.bytes);
    assets::ImportContext context = contextFor(files, "models/m.glb", file);
    auto const model = cookModel(context);
    REQUIRE_FALSE(model.has_value());
    CHECK(contains(model.error(), "no file 'models/gone.png'"));
  }
}

TEST_CASE("percent_escapes_are_decoded_and_a_bad_one_or_a_nul_is_refused") {
  CHECK(decodePercent("plain.png").value() == "plain.png");
  CHECK(decodePercent("a%20b%2Fc").value() == "a b/c");
  CHECK(decodePercent("%C3%A9.png").value() == "\xC3\xA9.png");
  CHECK(decodePercent("%4a%4A").value() == "JJ");
  CHECK_FALSE(decodePercent("100%").has_value());
  CHECK_FALSE(decodePercent("100%2").has_value());
  CHECK_FALSE(decodePercent("%zz").has_value());
  CHECK_FALSE(decodePercent("%0g").has_value());
  CHECK_FALSE(decodePercent("%00").has_value());
  CHECK_FALSE(decodePercent(std::string_view("a\0b", 3)).has_value());
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Files that are wrong
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

struct Hostile {
  char const *name;
  std::function<void(GltfParts &, BinBuffer &)> edit;
  char const *expect;
};

} // namespace

TEST_CASE("a_file_that_is_wrong_is_an_error_that_says_what_and_never_a_crash_or_an_out_of_range_read") {
  std::vector<Hostile> const cases{
      {"a view past the end of its buffer", [](GltfParts &p, BinBuffer &) { p.bufferViews = support::replaced(p.bufferViews, "\"byteLength\":36,\"target\":34962}", "\"byteLength\":4000,\"target\":34962}"); }, "exceeds|past"},
      {"an accessor past the end of its view", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"count\":3,\"type\":\"VEC3\",\"min\"", "\"count\":30,\"type\":\"VEC3\",\"min\""); }, "exceeds|past"},
      {"a billion vertices", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"count\":3,\"type\":\"VEC3\",\"min\"", "\"count\":1000000000,\"type\":\"VEC3\",\"min\""); }, "exceeds|limit"},
      {"an index past the vertices", [](GltfParts &p, BinBuffer &b) { b.bytes[96] = 9; (void)p; }, "index 0 is 9"},
      {"a position that is not a number", [](GltfParts &, BinBuffer &b) { float const nan = std::numeric_limits<float>::quiet_NaN(); std::memcpy(b.bytes.data() + 4, &nan, 4); }, "not a finite number"},
      {"a position that is infinite", [](GltfParts &, BinBuffer &b) { float const inf = std::numeric_limits<float>::infinity(); std::memcpy(b.bytes.data(), &inf, 4); }, "not a finite number"},
      {"a node that is its own child", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"mesh":0,"children":[0]}])"; }, "reached twice"},
      {"a cycle of nodes", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"mesh":0,"children":[1]},{"children":[0]}])"; }, "reached twice"},
      {"a node with two parents", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"children":[1,2]},{"children":[3]},{"children":[3]},{"mesh":0}])"; }, "reached twice"},
      {"a scene that lists a node twice", [](GltfParts &p, BinBuffer &) { p.scenes = R"([{"nodes":[0,0]}])"; }, "reached twice"},
      {"a scene with no nodes", [](GltfParts &p, BinBuffer &) { p.scenes = R"([{"nodes":[]}])"; }, "no nodes"},
      {"an extension the file requires", [](GltfParts &p, BinBuffer &) { p.extra = R"("extensionsUsed":["KHR_draco_mesh_compression"],"extensionsRequired":["KHR_draco_mesh_compression"],)"; }, "KHR_draco_mesh_compression"},
      {"a sparse accessor", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"min\":[0,0,0]", "\"sparse\":{\"count\":1,\"indices\":{\"bufferView\":3,\"componentType\":5123},\"values\":{\"bufferView\":0}},\"min\":[0,0,0]"); }, "sparse"},
      {"a stride smaller than an element", [](GltfParts &p, BinBuffer &) { p.bufferViews = support::replaced(p.bufferViews, "\"byteLength\":36,\"target\":34962}", "\"byteLength\":36,\"byteStride\":4,\"target\":34962}"); }, "stride"},
      {"no position", [](GltfParts &p, BinBuffer &) { p.meshes = R"([{"primitives":[{"attributes":{"NORMAL":1}}]}])"; }, "POSITION"},
      {"indices that are floats", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"componentType\":5123", "\"componentType\":5126"); }, "exceeds|component type"},
      {"a vector in place of a position", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"count\":3,\"type\":\"VEC3\",\"min\"", "\"count\":3,\"type\":\"VEC2\",\"min\""); }, "numbers in each element"},
      {"a list of triangles that is not a multiple of three", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "\"count\":3,\"type\":\"SCALAR\"", "\"count\":2,\"type\":\"SCALAR\""); }, "multiple of 3"},
      {"a normal accessor of another length", [](GltfParts &p, BinBuffer &) { p.accessors = support::replaced(p.accessors, "{\"bufferView\":1,\"componentType\":5126,\"count\":3", "{\"bufferView\":1,\"componentType\":5126,\"count\":2"); }, "NORMAL has 2"},
      {"a matrix with a scale of zero", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"mesh":0,"matrix":[0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,1]}])"; }, "scale of 0"},
      {"a matrix that is not affine", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"mesh":0,"matrix":[1,0,0,1, 0,1,0,0, 0,0,1,0, 0,0,0,1]}])"; }, "affine"},
      {"a rotation of zero length", [](GltfParts &p, BinBuffer &) { p.nodes = R"([{"mesh":0,"rotation":[0,0,0,0]}])"; }, "rotation"},
      {"an alpha mode nobody knows", [](GltfParts &p, BinBuffer &) { p.materials = R"([{"alphaMode":"WEIRD"}])"; p.meshes = R"([{"primitives":[{"attributes":{"POSITION":0},"material":0}]}])"; }, "alpha mode"},
      {"a buffer that is shorter than it says", [](GltfParts &p, BinBuffer &) { p.bufferLength = 100000; }, ""},
  };
  for (Hostile const &hostile : cases) {
    GltfParts parts = support::triangleParts();
    BinBuffer bin = support::triangleBin();
    hostile.edit(parts, bin);
    auto const model = cookParts(parts, bin);
    INFO(hostile.name);
    REQUIRE_FALSE(model.has_value());
    if (hostile.expect[0] != '\0') {
      INFO(model.error());
      CHECK(containsAny(model.error(), hostile.expect));
    }
  }
}

TEST_CASE("a_file_that_is_not_a_glTF_at_all_is_an_error") {
  auto text = [](std::string_view s) { return std::vector<std::uint8_t>(s.begin(), s.end()); };
  CHECK_FALSE(cook(text("")).has_value());
  CHECK_FALSE(cook(text("{not json")).has_value());
  CHECK_FALSE(cook(text("[]")).has_value());
  CHECK_FALSE(cook(text("{}")).has_value());
  CHECK_FALSE(cook(text(R"({"asset":{"version":"2.0"}})")).has_value());
  CHECK_FALSE(cook(text("glTF")).has_value());
  CHECK_FALSE(cook(std::vector<std::uint8_t>(64, 0xFF)).has_value());
}

TEST_CASE("a_glb_cut_off_anywhere_is_an_error_and_never_a_crash") {
  std::vector<std::uint8_t> const whole = support::glb(support::gltfJson(support::triangleParts()), support::triangleBin().bytes);
  REQUIRE(cook(whole).has_value());
  for (std::size_t length = 0; length + 1 < whole.size(); length += 7) {
    std::vector<std::uint8_t> const cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length));
    INFO(length);
    CHECK_FALSE(cook(cut).has_value());
  }
}

TEST_CASE("a_glb_with_any_one_byte_changed_is_cooked_or_refused_and_never_a_crash") {
  std::vector<std::uint8_t> const whole = support::glb(support::gltfJson(support::triangleParts()), support::triangleBin().bytes);
  std::size_t cooked = 0;
  std::size_t refused = 0;
  for (std::size_t at = 0; at < whole.size(); ++at) {
    for (std::uint8_t const value : {std::uint8_t{0x00}, std::uint8_t{0xFF}, std::uint8_t{0x7F}}) {
      std::vector<std::uint8_t> changed = whole;
      changed[at] = value;
      auto const model = cook(changed);
      if (model) {
        // Whatever comes out must be a model the decoder accepts.
        CHECK(validate(*model).has_value());
        ++cooked;
      } else {
        CHECK_FALSE(model.error().empty());
        ++refused;
      }
    }
  }
  CHECK(cooked > 0);
  CHECK(refused > 0);
}

TEST_CASE("a_picture_in_a_model_that_cannot_be_decoded_is_an_error_naming_the_image") {
  // Forty bytes that are no picture, named by an image that a material uses.
  BinBuffer broken = support::triangleBin();
  std::vector<std::uint8_t> bad(40, 0x42);
  std::size_t const offset = broken.addBytes(bad);
  GltfParts badParts = support::triangleParts();
  badParts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1},"indices":3,"material":0}]}])";
  badParts.bufferViews.pop_back();
  badParts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":40}}])", offset);
  badParts.images = R"([{"bufferView":4,"mimeType":"image/png","name":"broken"}])";
  badParts.textures = R"([{"source":0}])";
  badParts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])";
  badParts.bufferLength = broken.paddedSize();
  auto const model = cookParts(badParts, broken);
  REQUIRE_FALSE(model.has_value());
  CHECK(contains(model.error(), "image 0 (broken)"));
}

TEST_CASE("json_nested_a_hundred_thousand_deep_is_an_error_and_not_a_stack_overflow") {
  std::string deep(100000, '[');
  deep += std::string(100000, ']');
  std::string json = R"({"asset":{"version":"2.0"},"extras":)" + deep + "}";
  CHECK_FALSE(cook(std::vector<std::uint8_t>(json.begin(), json.end()), "models/m.gltf").has_value());
  std::string objects;
  for (int i = 0; i < 50000; ++i) {
    objects += "{\"a\":";
  }
  objects += "1";
  objects += std::string(50000, '}');
  json = R"({"asset":{"version":"2.0"},"extras":)" + objects + "}";
  CHECK_FALSE(cook(std::vector<std::uint8_t>(json.begin(), json.end()), "models/m.gltf").has_value());
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The importer
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("the_importer_names_itself_takes_glb_and_gltf_and_writes_what_the_decoder_reads") {
  GltfImporter const importer;
  CHECK(importer.name() == "gltf");
  CHECK(importer.version() == 1);
  CHECK(importer.suffixes() == std::vector<std::string>{".glb", ".gltf"});

  support::MemoryFiles files;
  std::vector<std::uint8_t> const file = support::glb(support::gltfJson(support::triangleParts()), support::triangleBin().bytes);
  assets::ImportContext context = contextFor(files, "models/m.glb", file);
  auto const cooked = importer.import(context);
  REQUIRE(cooked.has_value());
  auto const model = modelDecoder()(std::span<std::byte const>(cooked->data(), cooked->size()), "models/m.glb");
  REQUIRE(model.has_value());
  CHECK(model->meshes[0].primitives[0].vertexCount == 3);

  assets::ImportContext broken = contextFor(files, "models/bad.glb", std::vector<std::uint8_t>{1, 2, 3});
  auto const failed = importer.import(broken);
  REQUIRE_FALSE(failed.has_value());
  CHECK(contains(failed.error(), "models/bad.glb"));
}

TEST_CASE("the_same_model_gives_the_same_bytes_every_time_and_they_are_pinned") {
  auto [parts, bin] = texturedTriangle();
  parts.nodes = R"([{"name":"root","children":[1,2],"translation":[1,2,3]},{"name":"a","mesh":0,"matrix":[0,2,0,0, -2,0,0,0, 0,0,2,0, 1,2,3,1]},{"name":"b","mesh":0,"rotation":[0,0.3826834,0,0.9238795]}])";
  auto const first = cookParts(parts, bin);
  auto const second = cookParts(parts, bin);
  REQUIRE(first.has_value());
  REQUIRE(second.has_value());
  std::vector<std::uint8_t> const bytes = encoded(*first);
  CHECK(sameBytes(bytes, encoded(*second)));
  // A golden of this code's own output, not a proof: it changes only with a stated reason (the vertex layout, the colour spaces, the
  // mips or the order of the nodes), and it must be the same on Windows and Linux.
  CHECK(hashOf(bytes) == 0xd9c774be54cd08efull);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Numbers: every component type, every index width, rotations from matrices (added after the mutation pass)
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

/** Three VEC3 positions of `values` in the given component type, each element padded to a multiple of 4 bytes by a stride. */
template <class T> std::expected<ModelBinary, std::string> cookPositions(int componentType, bool normalized, std::array<T, 9> const &values) {
  BinBuffer bin;
  std::size_t const element = sizeof(T) * 3;
  std::size_t const stride = (element + 3) / 4 * 4;
  std::vector<std::uint8_t> bytes(stride * 3, 0);
  for (std::size_t vertex = 0; vertex < 3; ++vertex) {
    std::memcpy(bytes.data() + vertex * stride, values.data() + vertex * 3, element);
  }
  bin.addBytes(bytes);
  GltfParts parts;
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0}}]}])";
  parts.bufferViews = std::format(R"([{{"buffer":0,"byteOffset":0,"byteLength":{},"byteStride":{}}}])", bytes.size(), stride);
  parts.accessors = std::format(R"([{{"bufferView":0,"componentType":{},"normalized":{},"count":3,"type":"VEC3"}}])", componentType,
                                normalized ? "true" : "false");
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

/** The specification's formula for a normalized integer: the value over the largest, and a signed one never below -1. */
float normalizedValue(double value, double largest, bool isSigned) {
  float const scaled = static_cast<float>(value) / static_cast<float>(largest);
  return isSigned ? std::max(scaled, -1.0f) : scaled;
}

template <class T>
void checkPositions(int componentType, bool normalized, std::array<T, 9> const &values, double largest, char const *name) {
  auto const model = cookPositions<T>(componentType, normalized, values);
  std::string const why = model ? std::string() : model.error();
  INFO(name << (normalized ? " normalized: " : ": ") << why);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  REQUIRE(primitive.vertexCount == 3);
  for (std::size_t vertex = 0; vertex < 3; ++vertex) {
    for (std::size_t axis = 0; axis < 3; ++axis) {
      double const raw = static_cast<double>(values[vertex * 3 + axis]);
      float const expected = normalized ? normalizedValue(raw, largest, std::is_signed_v<T>) : static_cast<float>(raw);
      INFO("vertex " << vertex << " axis " << axis);
      CHECK(vertexOf(primitive, vertex).position[axis] == expected);
    }
  }
}

} // namespace

TEST_CASE("a_number_is_read_in_every_component_type_as_the_specification_says_with_and_without_normalizing") {
  std::array<std::int8_t, 9> const bytes{127, -127, -128, 0, 64, -64, 1, -1, 100};
  checkPositions<std::int8_t>(5120, false, bytes, 127.0, "byte");
  checkPositions<std::int8_t>(5120, true, bytes, 127.0, "byte");
  std::array<std::uint8_t, 9> const unsignedBytes{0, 255, 128, 1, 2, 3, 100, 200, 254};
  checkPositions<std::uint8_t>(5121, false, unsignedBytes, 255.0, "unsigned byte");
  checkPositions<std::uint8_t>(5121, true, unsignedBytes, 255.0, "unsigned byte");
  std::array<std::int16_t, 9> const shorts{32767, -32767, -32768, 0, 16384, -16384, 1, -1, 1000};
  checkPositions<std::int16_t>(5122, false, shorts, 32767.0, "short");
  checkPositions<std::int16_t>(5122, true, shorts, 32767.0, "short");
  std::array<std::uint16_t, 9> const unsignedShorts{0, 65535, 32768, 1, 2, 3, 1000, 40000, 65534};
  checkPositions<std::uint16_t>(5123, false, unsignedShorts, 65535.0, "unsigned short");
  checkPositions<std::uint16_t>(5123, true, unsignedShorts, 65535.0, "unsigned short");
  // A signed 32-bit integer (5124) is not a glTF component type: tinygltf refuses the file before this importer sees it.
  std::array<std::uint32_t, 9> const unsignedInts{0, 1, 70000, 16777216, 5, 6, 7, 8, 4000000000u};
  checkPositions<std::uint32_t>(5125, false, unsignedInts, 1.0, "unsigned int");
  std::array<float, 9> const floats{0.5f, -0.25f, 1e10f, 3.0f, -7.5f, 1e-10f, 0.0f, 2.0f, -2.0f};
  checkPositions<float>(5126, false, floats, 1.0, "float");
}

namespace {

/** The standard triangle with its indices replaced by `indices` of the given width, as a fifth buffer view and a fourth accessor. */
template <class T> std::expected<ModelBinary, std::string> cookWithIndices(int componentType, std::array<T, 3> const &indices) {
  BinBuffer bin = support::triangleBin();
  std::size_t const offset = bin.add(std::span<T const>(indices.data(), indices.size()));
  GltfParts parts = support::triangleParts();
  parts.bufferViews.pop_back();
  parts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":{},"target":34963}}])", offset, sizeof(T) * 3);
  parts.accessors.pop_back();
  parts.accessors += std::format(R"(,{{"bufferView":4,"componentType":{},"count":3,"type":"SCALAR"}}])", componentType);
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":4}]}])";
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

} // namespace

TEST_CASE("indices_of_every_width_are_read_and_a_type_that_is_not_an_unsigned_integer_is_refused") {
  auto const asBytes = cookWithIndices<std::uint8_t>(5121, {2, 0, 1});
  REQUIRE(asBytes.has_value());
  auto const asShorts = cookWithIndices<std::uint16_t>(5123, {2, 0, 1});
  REQUIRE(asShorts.has_value());
  auto const asInts = cookWithIndices<std::uint32_t>(5125, {2, 0, 1});
  REQUIRE(asInts.has_value());
  for (auto const *model : {&asBytes, &asShorts, &asInts}) {
    ModelPrimitive const &primitive = (*model)->meshes[0].primitives[0];
    CHECK(indexOf(primitive, 0) == 2);
    CHECK(indexOf(primitive, 1) == 0);
    CHECK(indexOf(primitive, 2) == 1);
  }
  // A short or a float is not an index.
  auto const signedShorts = cookWithIndices<std::int16_t>(5122, {2, 0, 1});
  REQUIRE_FALSE(signedShorts.has_value());
  CHECK(contains(signedShorts.error(), "an index is an unsigned byte, short or int"));
  auto const floats = cookWithIndices<float>(5126, {2.0f, 0.0f, 1.0f});
  REQUIRE_FALSE(floats.has_value());
  CHECK(contains(floats.error(), "an index is an unsigned byte, short or int"));
  auto const signedBytes = cookWithIndices<std::int8_t>(5120, {2, 0, 1});
  REQUIRE_FALSE(signedBytes.has_value());
  CHECK(contains(signedBytes.error(), "an index is an unsigned byte, short or int"));
}

namespace {

struct Rotation {
  double x, y, z, w;
};

/** The column-major matrix of translation * rotation * scale as the JSON text of a node's `matrix`. */
std::string matrixText(Rotation q, std::array<double, 3> const &scale, std::array<double, 3> const &move) {
  double const length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  q = {q.x / length, q.y / length, q.z / length, q.w / length};
  double const r[3][3] = {{1 - 2 * (q.y * q.y + q.z * q.z), 2 * (q.x * q.y - q.z * q.w), 2 * (q.x * q.z + q.y * q.w)},
                          {2 * (q.x * q.y + q.z * q.w), 1 - 2 * (q.x * q.x + q.z * q.z), 2 * (q.y * q.z - q.x * q.w)},
                          {2 * (q.x * q.z - q.y * q.w), 2 * (q.y * q.z + q.x * q.w), 1 - 2 * (q.x * q.x + q.y * q.y)}};
  std::string text = "[";
  for (int column = 0; column < 3; ++column) {
    for (int row = 0; row < 3; ++row) {
      text += std::format("{},", r[row][column] * scale[column]);
    }
    text += "0,";
  }
  text += std::format("{},{},{},1]", move[0], move[1], move[2]);
  return text;
}

} // namespace

TEST_CASE("a_matrix_gives_back_the_rotation_it_was_made_from_in_each_of_the_four_ways_of_taking_it_apart") {
  // The ways: the trace is positive (|w| > 1/2) or x, y or z is the largest of the diagonal. Half turns about an axis (w = 0) make a
  // wrong way divide by zero; the others are the rotations in between. The random ones are from a fixed generator.
  std::vector<Rotation> rotations{{0, 0, 0, 1},       {1, 0, 0, 0},         {0, 1, 0, 0},         {0, 0, 1, 0},          {1, 1, 0, 0},
                                  {1, 0, 1, 0},       {0, 1, 1, 0},         {1, 1, 1, 0},         {0.5, 0.5, 0.5, 0.5},  {0.5, 0.5, -0.5, 0.5},
                                  {0.5, -0.5, 0.5, 0.5}, {-0.5, 0.5, 0.5, 0.5}, {0.5, 0.5, 0.5, -0.5}, {0.7071067811865476, 0, 0, 0.7071067811865476},
                                  {0, 0.7071067811865476, 0, 0.7071067811865476}, {0, 0, 0.7071067811865476, 0.7071067811865476},
                                  {0.1, 0.7, -0.3, 0.64}, {0.8, -0.1, 0.2, 0.1}, {-0.2, 0.9, 0.1, 0.05}, {0.1, -0.2, 0.95, 0.05}};
  std::mt19937_64 generator(20261022);
  auto unit = [&generator] { return static_cast<double>(generator() >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0; };
  for (int i = 0; i < 60; ++i) {
    rotations.push_back({unit(), unit(), unit(), unit()});
  }
  GltfParts parts = support::triangleParts();
  std::string nodes = "[";
  std::string roots = "[";
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    double const mirror = i % 5 == 4 ? -1.0 : 1.0;
    std::array<double, 3> const scale{mirror * (1.0 + static_cast<double>(i % 3)), 2.0, 0.5 + static_cast<double>(i % 2)};
    std::array<double, 3> const move{static_cast<double>(i), -static_cast<double>(i), 2.0 * static_cast<double>(i)};
    nodes += std::format(R"({}{{"mesh":0,"matrix":{}}})", i == 0 ? "" : ",", matrixText(rotations[i], scale, move));
    roots += std::format("{}{}", i == 0 ? "" : ",", i);
  }
  parts.nodes = nodes + "]";
  parts.scenes = std::format(R"([{{"nodes":{}]}}])", roots);
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == rotations.size());
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    Rotation q = rotations[i];
    double const length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    q = {q.x / length, q.y / length, q.z / length, q.w / length};
    ModelNode const &node = model->nodes[i];
    INFO("rotation " << i);
    // A quaternion and its negative are one rotation.
    double const dot = q.x * node.rotation.x + q.y * node.rotation.y + q.z * node.rotation.z + q.w * node.rotation.w;
    CHECK(std::abs(dot) > 1.0 - 1e-5);
    double const mirror = i % 5 == 4 ? -1.0 : 1.0;
    CHECK(node.scale.x == doctest::Approx(mirror * (1.0 + static_cast<double>(i % 3))).epsilon(1e-6));
    CHECK(node.scale.y == doctest::Approx(2.0).epsilon(1e-6));
    CHECK(node.scale.z == doctest::Approx(0.5 + static_cast<double>(i % 2)).epsilon(1e-6));
    CHECK(node.translation == glm::vec3(static_cast<float>(i), -static_cast<float>(i), 2.0f * static_cast<float>(i)));
  }
}

TEST_CASE("a_rotation_is_made_a_unit_quaternion_and_one_with_no_length_is_refused") {
  struct Case {
    char const *rotation;
    bool accepted;
    glm::vec4 expected; // x, y, z, w
  };
  float const third = static_cast<float>(1.0 / std::sqrt(30.0));
  std::vector<Case> const cases{
      {"[0,0,0,0]", false, {}},
      {"[0,0,0,1e-13]", false, {}},
      {"[0,0,0,5e-12]", true, {0, 0, 0, 1}},
      {"[0,0,3,4]", true, {0, 0, 0.6f, 0.8f}},
      {"[1,2,3,4]", true, {third, 2 * third, 3 * third, 4 * third}},
      {"[-1,2,-3,4]", true, {-third, 2 * third, -3 * third, 4 * third}},
  };
  for (Case const &c : cases) {
    GltfParts parts = support::triangleParts();
    parts.nodes = std::format(R"([{{"mesh":0,"rotation":{}}}])", c.rotation);
    auto const model = cookParts(parts, support::triangleBin());
    INFO(c.rotation);
    REQUIRE(model.has_value() == c.accepted);
    if (!c.accepted) {
      CHECK(contains(model.error(), "node 0: the rotation is not a quaternion that can be normalized"));
      continue;
    }
    glm::quat const rotation = model->nodes[0].rotation;
    CHECK(rotation.x == doctest::Approx(c.expected.x).epsilon(1e-6));
    CHECK(rotation.y == doctest::Approx(c.expected.y).epsilon(1e-6));
    CHECK(rotation.z == doctest::Approx(c.expected.z).epsilon(1e-6));
    CHECK(rotation.w == doctest::Approx(c.expected.w).epsilon(1e-6));
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Geometry, scenes, limits, materials (added after the mutation pass)
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("without_normals_every_corner_gets_the_normal_of_its_face_and_its_own_texture_coordinates") {
  BinBuffer bin;
  bin.floats({0, 0, 0, 2, 0, 1, 1, 3, 0.5f, -1, 2, 2});
  bin.floats({0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f});
  bin.u16s({0, 1, 2, 2, 1, 3});
  GltfParts parts;
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"indices":2}]}])";
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},{"buffer":0,"byteOffset":80,"byteLength":12}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3"},{"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},)"
                    R"({"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  REQUIRE(primitive.vertexCount == 6);
  REQUIRE(primitive.indexCount == 6);
  double const position[4][3] = {{0, 0, 0}, {2, 0, 1}, {1, 3, 0.5}, {-1, 2, 2}};
  float const texcoord[4][2] = {{0.1f, 0.2f}, {0.3f, 0.4f}, {0.5f, 0.6f}, {0.7f, 0.8f}};
  std::size_t const corners[6] = {0, 1, 2, 2, 1, 3};
  for (std::size_t triangle = 0; triangle < 2; ++triangle) {
    double const *const p0 = position[corners[triangle * 3]];
    double const *const p1 = position[corners[triangle * 3 + 1]];
    double const *const p2 = position[corners[triangle * 3 + 2]];
    double const e1[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
    double const e2[3] = {p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2]};
    double normal[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
    double const length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
    for (double &component : normal) {
      component /= length;
    }
    for (std::size_t corner = 0; corner < 3; ++corner) {
      std::size_t const out = triangle * 3 + corner;
      std::size_t const source = corners[out];
      ModelVertex const vertex = vertexOf(primitive, out);
      INFO("triangle " << triangle << " corner " << corner);
      for (std::size_t axis = 0; axis < 3; ++axis) {
        CHECK(vertex.position[axis] == static_cast<float>(position[source][axis]));
        CHECK(vertex.normal[axis] == doctest::Approx(normal[axis]).epsilon(1e-6));
      }
      CHECK(vertex.texcoord[0] == texcoord[source][0]);
      CHECK(vertex.texcoord[1] == texcoord[source][1]);
      CHECK(indexOf(primitive, out) == out);
    }
  }
}

TEST_CASE("a_face_with_no_area_gets_the_normal_up_with_no_negative_zeros") {
  // Three points on a line: the cross product is zero (and has a minus zero in it in these two); the normal is (0, 1, 0), exactly.
  std::array<float, 9> const alongZ{1, 1, 1, 1, 1, 6, 1, 1, -2};
  std::array<float, 9> const alongX{1, 1, 1, -4, 1, 1, 4, 1, 1};
  std::array<float, 9> const aPoint{1, 1, 1, 1, 1, 1, 1, 1, 1};
  for (auto const &positions : {alongZ, alongX, aPoint}) {
    auto const model = cookPositions<float>(5126, false, positions);
    REQUIRE(model.has_value());
    ModelVertex const vertex = vertexOf(model->meshes[0].primitives[0], 0);
    CHECK(vertex.normal[0] == 0.0f);
    CHECK(vertex.normal[1] == 1.0f);
    CHECK(vertex.normal[2] == 0.0f);
    CHECK_FALSE(std::signbit(vertex.normal[0]));
    CHECK_FALSE(std::signbit(vertex.normal[2]));
  }
}

TEST_CASE("the_bounds_are_the_box_of_the_positions_wherever_it_lies") {
  std::array<float, 9> const positions{1, 2, 3, 4, 5, 6, 2, 9, 4};
  auto const model = cookPositions<float>(5126, false, positions);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  CHECK(primitive.boundsMin == glm::vec3(1, 2, 3));
  CHECK(primitive.boundsMax == glm::vec3(4, 9, 6));
}

namespace {

/** The standard triangle's positions with a list of 16-bit indices of the caller's as its indices. */
std::expected<ModelBinary, std::string> cookIndexList(std::vector<std::uint16_t> const &indices) {
  BinBuffer bin = support::triangleBin();
  std::size_t const offset = bin.add(std::span<std::uint16_t const>(indices.data(), indices.size()));
  GltfParts parts = support::triangleParts();
  parts.bufferViews.pop_back();
  parts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":{},"target":34963}}])", offset, indices.size() * 2);
  parts.accessors.pop_back();
  parts.accessors += std::format(R"(,{{"bufferView":4,"componentType":5123,"count":{},"type":"SCALAR"}}])", indices.size());
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":4}]}])";
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

} // namespace

TEST_CASE("a_triangle_list_is_three_indices_for_each_triangle_and_an_index_is_inside_the_vertices") {
  auto const four = cookIndexList({0, 1, 2, 0});
  REQUIRE_FALSE(four.has_value());
  CHECK(contains(four.error(), "a triangle list has a multiple of 3 indices, this has 4"));
  auto const two = cookIndexList({0, 1});
  REQUIRE_FALSE(two.has_value());
  CHECK(contains(two.error(), "a triangle list has a multiple of 3 indices, this has 2"));
  auto const first = cookIndexList({3, 1, 2});
  REQUIRE_FALSE(first.has_value());
  CHECK(contains(first.error(), "index 0 is 3, and there are 3 vertices"));
  auto const last = cookIndexList({0, 1, 3});
  REQUIRE_FALSE(last.has_value());
  CHECK(contains(last.error(), "index 2 is 3, and there are 3 vertices"));
  auto const six = cookIndexList({0, 1, 2, 2, 1, 0});
  REQUIRE(six.has_value());
  CHECK(six->meshes[0].primitives[0].indexCount == 6);
}

TEST_CASE("the_indices_may_be_the_first_accessor_and_an_unused_attribute_may_be_the_first_attribute") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  BinBuffer bin;
  bin.u16s({2, 0, 1});
  bin.floats({0, 0, 0, 1, 0, 0, 0, 1, 0});
  GltfParts parts;
  parts.meshes = R"([{"primitives":[{"attributes":{"COLOR_0":1,"POSITION":1,"NORMAL":1},"indices":0}]}])";
  parts.bufferViews = R"([{"buffer":0,"byteOffset":0,"byteLength":6},{"buffer":0,"byteOffset":8,"byteLength":36}])";
  parts.accessors = R"([{"bufferView":0,"componentType":5123,"count":3,"type":"SCALAR"},{"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  CHECK(indexOf(primitive, 0) == 2);
  CHECK(indexOf(primitive, 1) == 0);
  CHECK(indexOf(primitive, 2) == 1);
  CHECK(warningsAbout(sink, "render.models", "COLOR_0") == 1);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Scenes and nodes
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_file_with_two_scenes_and_none_chosen_uses_the_first_and_one_chosen_uses_that_one") {
  for (std::string const chosen : {"", "0", "1"}) {
    GltfParts parts = support::triangleParts();
    parts.scene = chosen;
    parts.nodes = R"([{"mesh":0,"name":"a"},{"mesh":0,"name":"b"}])";
    parts.scenes = R"([{"nodes":[0]},{"nodes":[1]}])";
    auto const model = cookParts(parts, support::triangleBin());
    INFO("scene " << chosen);
    REQUIRE(model.has_value());
    REQUIRE(model->nodes.size() == 1);
    CHECK(model->nodes[0].name == (chosen == "1" ? "b" : "a"));
  }
}

TEST_CASE("a_file_with_no_scenes_uses_every_node_that_has_no_parent_the_first_one_included") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  GltfParts parts = support::triangleParts();
  parts.scenes = "";
  parts.nodes = R"([{"mesh":0,"name":"first"},{"mesh":0,"name":"second","children":[2]},{"name":"child"},{"name":"other"}])";
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == 4);
  CHECK(model->nodes[0].name == "first");
  CHECK(model->nodes[1].name == "second");
  CHECK(model->nodes[2].name == "child");
  CHECK(model->nodes[2].parent == 1);
  CHECK(model->nodes[3].name == "other");
  CHECK(model->nodes[3].parent == -1);
  CHECK(warningsAbout(sink, "render.models", "outside the scene") == 0);
}

TEST_CASE("a_scene_of_exactly_the_most_nodes_is_cooked_and_one_more_is_refused_by_the_walk") {
  for (std::size_t const count : {maxNodes, maxNodes + 1}) {
    GltfParts parts = support::triangleParts();
    std::string nodes = R"([{"mesh":0,"children":[)";
    for (std::size_t i = 1; i < count; ++i) {
      nodes += i == 1 ? "1" : "," + std::to_string(i);
    }
    nodes += "]}";
    for (std::size_t i = 1; i < count; ++i) {
      nodes += ",{}";
    }
    parts.nodes = nodes + "]";
    auto const model = cookParts(parts, support::triangleBin());
    INFO(count);
    if (count == maxNodes) {
      REQUIRE(model.has_value());
      CHECK(model->nodes.size() == maxNodes);
    } else {
      REQUIRE_FALSE(model.has_value());
      CHECK(contains(model.error(), "the scene has more than 65536 nodes"));
    }
  }
}

TEST_CASE("what_a_file_has_that_the_engine_leaves_out_is_counted_in_one_warning_and_a_plain_file_says_nothing") {
  auto const sink = std::make_shared<logging::MemorySink>();
  logging::ScopedSink const scoped(sink);
  REQUIRE(cookTriangle().has_value());
  CHECK(warningsAbout(sink, "render.models", "left out") == 0);

  auto [parts, bin] = texturedTriangle();
  parts.extra = R"("skins":[{"joints":[0]}],"animations":[{"samplers":[],"channels":[]}],)";
  parts.nodes = R"([{"mesh":0,"skin":0},{"name":"unused"}])";
  parts.meshes = R"([{"name":"tri","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2,"JOINTS_0":2,"COLOR_0":1},"indices":3,"material":0,)"
                 R"("targets":[{"POSITION":0}]},{"attributes":{"POSITION":0},"mode":0}]}])";
  parts.textures = R"([{"source":0},{}])";
  parts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0,"texCoord":1}},"normalTexture":{"index":1}}])";
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  CHECK(warningsAbout(sink, "render.models",
                      "left out: 1 skinned nodes drawn without their skin, 1 animations, 1 primitives with morph targets drawn without them, "
                      "1 primitives that are points or lines, 1 textures on a texture coordinate set other than 0, 1 textures without an image, "
                      "1 nodes outside the scene, the attributes COLOR_0 JOINTS_0") == 1);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Materials and images
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_material_keeps_each_of_its_five_textures_in_its_own_place_with_its_own_sampler_and_colour_space") {
  auto [parts, bin] = texturedTriangle();
  parts.materials =
      R"([{"name":"full","pbrMetallicRoughness":{"baseColorFactor":[0.1,0.2,0.3,0.4],"metallicFactor":0.8,"roughnessFactor":0.9,)"
      R"("baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1}},"normalTexture":{"index":2,"scale":1.5},)"
      R"("occlusionTexture":{"index":3,"strength":0.25},"emissiveTexture":{"index":4},"emissiveFactor":[0.5,0.6,0.7],)"
      R"("alphaMode":"BLEND","alphaCutoff":0.75,"doubleSided":true}])";
  parts.textures = R"([{"source":0,"sampler":0},{"source":0,"sampler":1},{"source":0,"sampler":2},{"source":0,"sampler":3},{"source":0,"sampler":4}])";
  parts.samplers = R"([{"magFilter":9728,"wrapS":33071,"wrapT":33648},{"magFilter":9729,"wrapS":33648,"wrapT":33071},)"
                   R"({"magFilter":9728,"wrapS":10497,"wrapT":33071},{"magFilter":9729,"wrapS":33071,"wrapT":10497},)"
                   R"({"magFilter":9728,"wrapS":33648,"wrapT":10497}])";
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  REQUIRE(model->materials.size() == 1);
  ModelMaterial const &material = model->materials[0];
  CHECK(material.name == "full");
  CHECK(material.baseColor == glm::vec4(0.1f, 0.2f, 0.3f, 0.4f));
  CHECK(material.metallic == 0.8f);
  CHECK(material.roughness == 0.9f);
  CHECK(material.normalScale == 1.5f);
  CHECK(material.occlusionStrength == 0.25f);
  CHECK(material.emissive == glm::vec3(0.5f, 0.6f, 0.7f));
  CHECK(material.alphaMode == AlphaMode::Blend);
  CHECK(material.alphaCutoff == 0.75f);
  CHECK(material.doubleSided);

  // Colour and emissive are one cooked picture with the curve, the other three are one without it.
  REQUIRE(model->images.size() == 2);
  CHECK(model->images[0].texture.format == textures::TextureFormat::R8G8B8A8Srgb);
  CHECK(model->images[1].texture.format == textures::TextureFormat::R8G8B8A8Unorm);
  CHECK(material.baseColorTexture.image == 0);
  CHECK(material.emissiveTexture.image == 0);
  CHECK(material.metallicRoughnessTexture.image == 1);
  CHECK(material.normalTexture.image == 1);
  CHECK(material.occlusionTexture.image == 1);

  auto const same = [](ModelTexture const &texture, Wrap u, Wrap v, bool nearest) {
    return texture.wrapU == u && texture.wrapV == v && texture.nearest == nearest;
  };
  CHECK(same(material.baseColorTexture, Wrap::Clamp, Wrap::Mirror, true));
  CHECK(same(material.metallicRoughnessTexture, Wrap::Mirror, Wrap::Clamp, false));
  CHECK(same(material.normalTexture, Wrap::Repeat, Wrap::Clamp, true));
  CHECK(same(material.occlusionTexture, Wrap::Clamp, Wrap::Repeat, false));
  CHECK(same(material.emissiveTexture, Wrap::Mirror, Wrap::Repeat, true));
}

TEST_CASE("the_alpha_modes_are_read_and_one_that_is_not_a_mode_is_refused") {
  struct Case {
    char const *member;
    AlphaMode expected;
  };
  for (Case const &c : {Case{"", AlphaMode::Opaque}, Case{R"("alphaMode":"OPAQUE",)", AlphaMode::Opaque}, Case{R"("alphaMode":"MASK",)", AlphaMode::Mask},
                        Case{R"("alphaMode":"BLEND",)", AlphaMode::Blend}}) {
    auto [parts, bin] = texturedTriangle();
    parts.materials = std::format(R"([{{{}"doubleSided":false}}])", c.member);
    auto const model = cookParts(parts, bin);
    INFO(c.member);
    REQUIRE(model.has_value());
    CHECK(model->materials[0].alphaMode == c.expected);
  }
  auto [parts, bin] = texturedTriangle();
  parts.materials = R"([{"alphaMode":"FOO"}])";
  auto const model = cookParts(parts, bin);
  REQUIRE_FALSE(model.has_value());
  CHECK(contains(model.error(), "material 0: the alpha mode \"FOO\" is none of OPAQUE, MASK and BLEND"));
}

TEST_CASE("a_factor_that_a_float_cannot_hold_is_refused_by_name_and_the_largest_float_is_not") {
  struct Case {
    char const *material;
    char const *expect;
  };
  std::vector<Case> const cases{
      {R"({"pbrMetallicRoughness":{"baseColorFactor":[1,1,1,3.5e38]}})", "material 0: the base colour is not a number a float can hold"},
      {R"({"pbrMetallicRoughness":{"baseColorFactor":[3.5e38,1,1,1]}})", "material 0: the base colour is not a number a float can hold"},
      {R"({"emissiveFactor":[0,0,3.5e38]})", "material 0: the emissive factor is not a number a float can hold"},
      {R"({"emissiveFactor":[3.5e38,0,0]})", "material 0: the emissive factor is not a number a float can hold"},
      {R"({"pbrMetallicRoughness":{"metallicFactor":3.5e38}})", "material 0: the metallic factor is not a number a float can hold"},
      {R"({"pbrMetallicRoughness":{"roughnessFactor":-3.5e38}})", "material 0: the roughness factor is not a number a float can hold"},
      {R"({"normalTexture":{"index":0,"scale":3.5e38}})", "material 0: the normal scale is not a number a float can hold"},
      {R"({"occlusionTexture":{"index":0,"strength":3.5e38}})", "material 0: the occlusion strength is not a number a float can hold"},
      {R"({"alphaCutoff":3.5e38})", "material 0: the alpha cutoff is not a number a float can hold"},
  };
  for (Case const &c : cases) {
    auto [parts, bin] = texturedTriangle();
    parts.materials = std::format("[{}]", c.material);
    auto const model = cookParts(parts, bin);
    INFO(c.material);
    REQUIRE_FALSE(model.has_value());
    CHECK(contains(model.error(), c.expect));
  }
  auto [parts, bin] = texturedTriangle();
  parts.materials = R"([{"pbrMetallicRoughness":{"roughnessFactor":3.4028234663852886e38},"emissiveFactor":[0.1,0.2,0.3]}])";
  auto const model = cookParts(parts, bin);
  REQUIRE(model.has_value());
  CHECK(model->materials[0].roughness == std::numeric_limits<float>::max());
  CHECK(model->materials[0].emissive == glm::vec3(0.1f, 0.2f, 0.3f));
}

TEST_CASE("an_image_may_be_the_first_buffer_view") {
  auto [parts, bin] = texturedTriangle();
  // Move the picture's view to the front: every accessor's view number goes up by one.
  std::size_t const pictureOffset = [&] {
    std::size_t const at = parts.bufferViews.rfind('{');
    std::size_t const key = parts.bufferViews.find("\"byteOffset\":", at) + 13;
    return static_cast<std::size_t>(std::stoul(parts.bufferViews.substr(key)));
  }();
  std::size_t const pictureEnd = parts.bufferViews.find('}', parts.bufferViews.rfind('{'));
  std::string const picture = parts.bufferViews.substr(parts.bufferViews.rfind('{'), pictureEnd - parts.bufferViews.rfind('{') + 1);
  (void)pictureOffset;
  parts.bufferViews = "[" + picture + "," + parts.bufferViews.substr(1, parts.bufferViews.rfind(",{") - 1) + "]";
  for (int view = 3; view >= 0; --view) {
    parts.accessors = support::replaced(parts.accessors, std::format("\"bufferView\":{}", view), std::format("\"bufferView\":{}", view + 1));
  }
  parts.images = R"([{"bufferView":0,"mimeType":"image/png"}])";
  auto const model = cookParts(parts, bin);
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  // The material uses the picture as colour and as data, so it is cooked twice.
  CHECK(model->images.size() == 2);
}

TEST_CASE("a_model_of_exactly_the_most_images_is_cooked_and_one_more_is_refused") {
  for (std::size_t const count : {maxImages, maxImages + 1}) {
    BinBuffer bin = support::triangleBin();
    std::vector<std::uint8_t> const png = support::png(1, 1, std::vector<std::uint8_t>{10, 20, 30, 255});
    std::size_t const offset = bin.addBytes(png);
    GltfParts parts = support::triangleParts();
    parts.bufferViews.pop_back();
    parts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":{}}}])", offset, png.size());
    std::string images = "[";
    std::string textures = "[";
    std::string materials = "[";
    std::string primitives = "[{\"primitives\":[";
    for (std::size_t i = 0; i < count; ++i) {
      std::string const comma = i == 0 ? "" : ",";
      images += comma + R"({"bufferView":4,"mimeType":"image/png"})";
      textures += comma + std::format(R"({{"source":{}}})", i);
      materials += comma + std::format(R"({{"pbrMetallicRoughness":{{"baseColorTexture":{{"index":{}}}}}}})", i);
      primitives += comma + std::format(R"({{"attributes":{{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2}},"indices":3,"material":{}}})", i);
    }
    parts.images = images + "]";
    parts.textures = textures + "]";
    parts.materials = materials + "]";
    parts.meshes = primitives + "]}]";
    parts.bufferLength = bin.paddedSize();
    auto const model = cookParts(parts, bin);
    INFO(count);
    if (count == maxImages) {
      std::string const why = model ? std::string() : model.error();
      INFO(why);
      REQUIRE(model.has_value());
      CHECK(model->images.size() == maxImages);
    } else {
      REQUIRE_FALSE(model.has_value());
      CHECK(contains(model.error(), "the model has more than 4096 images"));
    }
  }
}

TEST_CASE("a_buffer_named_by_a_path_that_is_not_a_path_is_refused_with_the_reason") {
  struct Case {
    char const *uri;
    char const *expect;
  };
  // tinygltf refuses the plain forms itself ("External URI rejected"); the escaped ones reach this importer's own callback.
  for (Case const &c : {Case{"../x.bin", "External URI rejected|is not a path"}, Case{"%2e%2e/x.bin", "is not a path"}, Case{"a%5Cb.bin", "is not a path"},
                        Case{"C:/x.bin", "External URI rejected|is not a path"}, Case{"a%00b.bin", "escaped NUL"},
                        Case{"a%zz.bin", "two hexadecimal digits"}}) {
    support::MemoryFiles files;
    putFile(files, "x.bin", std::vector<std::uint8_t>(104, 0));
    files.files.rescan();
    GltfParts parts = support::triangleParts();
    parts.bufferUri = c.uri;
    std::string const json = support::gltfJson(parts);
    assets::ImportContext context = contextFor(files, "models/m.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
    auto const model = cookModel(context);
    INFO(std::string(c.uri));
    REQUIRE_FALSE(model.has_value());
    INFO(model.error());
    CHECK(containsAny(model.error(), c.expect));
  }
}

namespace {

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
  support::putBe32(out, 0);
  std::vector<std::uint8_t> const idat{'I', 'D', 'A', 'T'};
  out.insert(out.end(), idat.begin(), idat.end());
  support::putBe32(out, support::crc32Of(idat));
  return out;
}

} // namespace

TEST_CASE("a_picture_in_a_model_is_refused_for_the_size_of_its_whole_chain_from_its_header") {
  // 8192 x 8192 is 256 MiB in level 0, exactly the limit, and a model's pictures keep every level: over, whatever the pixels are.
  BinBuffer bin = support::triangleBin();
  std::vector<std::uint8_t> const header = pngHeaderOnly(8192, 8192);
  std::size_t const offset = bin.addBytes(header);
  GltfParts parts = support::triangleParts();
  parts.bufferViews.pop_back();
  parts.bufferViews += std::format(R"(,{{"buffer":0,"byteOffset":{},"byteLength":{}}}])", offset, header.size());
  parts.images = R"([{"bufferView":4,"mimeType":"image/png"}])";
  parts.textures = R"([{"source":0}])";
  parts.materials = R"([{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}}}])";
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}])";
  parts.bufferLength = bin.paddedSize();
  auto const model = cookParts(parts, bin);
  REQUIRE_FALSE(model.has_value());
  CHECK(contains(model.error(), "over the limit"));
  CHECK(contains(model.error(), "1 layers and 14 levels"));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Files a model names, URIs and the way errors are reported
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("percent_escapes_are_decoded_in_both_cases_and_a_broken_escape_is_refused_with_the_reason") {
  CHECK(decodePercent("plain/name.bin").value() == "plain/name.bin");
  CHECK(decodePercent("my%20tex.png").value() == "my tex.png");
  CHECK(decodePercent("%41").value() == "A");
  CHECK(decodePercent("%0a%0A").value() == "\n\n");
  CHECK(decodePercent("%7e%7E").value() == "~~");
  CHECK(decodePercent("").value().empty());
  // Every byte but zero, in the three ways of spelling its digits.
  for (unsigned value = 1; value < 256; ++value) {
    std::string const lower = std::format("%{:02x}", value);
    std::string const upper = std::format("%{:02X}", value);
    INFO(lower);
    CHECK(decodePercent(lower).value() == std::string(1, static_cast<char>(value)));
    CHECK(decodePercent(upper).value() == std::string(1, static_cast<char>(value)));
  }
  for (char const *broken : {"%", "a%", "a%4", "%4"}) {
    auto const result = decodePercent(broken);
    INFO(broken);
    REQUIRE_FALSE(result.has_value());
    CHECK(contains(result.error(), "ends in the middle of a % escape"));
  }
  // The characters just beside the ranges of the digits, in each place.
  for (char const *notHex : {"%/0", "%:0", "%@0", "%G0", "%`0", "%g0", "%0/", "%0:", "%0@", "%0G", "%0`", "%0g", "%zz", "%-1"}) {
    auto const result = decodePercent(notHex);
    INFO(notHex);
    REQUIRE_FALSE(result.has_value());
    CHECK(contains(result.error(), "not followed by two hexadecimal digits"));
  }
  for (char const *nul : {"%00", "a%00b"}) {
    auto const result = decodePercent(nul);
    REQUIRE_FALSE(result.has_value());
    CHECK(contains(result.error(), "an escaped NUL"));
  }
  auto const raw = decodePercent(std::string_view("a\0b", 3));
  REQUIRE_FALSE(raw.has_value());
  CHECK(contains(raw.error(), "a NUL in it"));
}

TEST_CASE("a_data_uri_is_read_only_when_it_is_base64_and_its_bytes_are_a_picture") {
  struct Case {
    std::string uri;
    char const *expect;
  };
  std::vector<std::uint8_t> const png = support::png(1, 1, std::vector<std::uint8_t>{10, 20, 30, 255});
  for (Case const &c : {Case{"data:image/png,abc", "read only when it is base64"}, Case{"data:image/png;base64", "read only when it is base64"},
                        Case{"data:image/png;base64,@@@@", "the data URI is not base64"},
                        Case{"data:image/png;base64," + serialization::encodeBase64(std::span<std::uint8_t const>(png.data(), 40)), "not a PNG, JPEG, TGA or BMP picture"}}) {
    auto [parts, bin] = texturedTriangle();
    parts.images = std::format(R"([{{"uri":"{}"}}])", c.uri);
    std::vector<std::uint8_t> const file = support::glb(support::gltfJson(parts), bin.bytes);
    support::MemoryFiles files;
    assets::ImportContext context = contextFor(files, "models/gltf.glb", file);
    auto const model = cookModel(context);
    INFO(c.uri);
    REQUIRE_FALSE(model.has_value());
    INFO(model.error());
    CHECK(contains(model.error(), c.expect));
  }
}

TEST_CASE("an_error_of_the_parser_says_where_it_is_and_only_the_first_five_are_listed") {
  auto const one = [](std::string const &accessors) {
    GltfParts parts = support::triangleParts();
    parts.accessors = accessors;
    return cookParts(parts, support::triangleBin());
  };
  std::string firstBad = support::triangleParts().accessors;
  firstBad.replace(firstBad.find("5126"), 4, "5124");
  auto const single = one(firstBad);
  REQUIRE_FALSE(single.has_value());
  INFO(single.error());
  CHECK(contains(single.error(), "componentType 5124 is invalid (at /accessors)"));
  CHECK_FALSE(contains(single.error(), "more errors follow"));

  std::string many = "[";
  for (int i = 0; i < 8; ++i) {
    many += (i == 0 ? "" : ",") + std::string(R"({"bufferView":0,"componentType":5124,"count":3,"type":"VEC3"})");
  }
  auto const lots = one(many + "]");
  REQUIRE_FALSE(lots.has_value());
  std::size_t listed = 0;
  for (std::size_t at = lots.error().find("5124 is invalid"); at != std::string::npos; at = lots.error().find("5124 is invalid", at + 1)) {
    ++listed;
  }
  INFO(lots.error());
  CHECK(listed == 5);
  CHECK(contains(lots.error(), "(more errors follow)"));
}

TEST_CASE("a_file_a_model_names_may_be_exactly_the_most_bytes_and_not_one_more") {
  // 128 MiB of zeros, once as the buffer and once as the picture: not a model and not a picture, but past the size check.
  std::uint64_t const most = gltfMaxExternalFile;
  for (std::uint64_t const extra : {std::uint64_t{0}, std::uint64_t{1}}) {
    for (bool const asImage : {false, true}) {
      support::MemoryFiles files;
      putFile(files, "models/big.bin", std::vector<std::uint8_t>(most + extra, 0));
      files.files.rescan();
      std::string json;
      if (asImage) {
        auto [parts, bin] = texturedTriangle();
        parts.images = R"([{"uri":"big.bin"}])";
        std::vector<std::uint8_t> const file = support::glb(support::gltfJson(parts), bin.bytes);
        json.assign(file.begin(), file.end());
      } else {
        GltfParts parts = support::triangleParts();
        parts.bufferUri = "big.bin";
        json = support::gltfJson(parts);
      }
      assets::ImportContext context = contextFor(files, asImage ? "models/m.glb" : "models/m.gltf", std::vector<std::uint8_t>(json.begin(), json.end()));
      auto const model = cookModel(context);
      INFO("extra " << extra << (asImage ? " image" : " buffer"));
      if (extra == 0) {
        if (!model.has_value()) {
          CHECK_FALSE(contains(model.error(), "over the limit"));
        }
      } else {
        REQUIRE_FALSE(model.has_value());
        CHECK(contains(model.error(), "over the limit of 134217728"));
        CHECK(contains(model.error(), "134217729 bytes"));
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Where an accessor lies, and rotations with a part that is exactly zero (added after the second mutation pass)
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_matrix_of_a_rotation_with_one_part_exactly_zero_is_taken_apart_without_dividing_by_zero") {
  // A wrong way of taking a matrix apart divides by the part that is zero (the part of the way it picks); one exact zero among x, y, z
  // and w, the other three on a grid, reaches every such case.
  std::vector<Rotation> rotations;
  double const grid[11] = {-1, -0.8, -0.6, -0.4, -0.2, 0, 0.2, 0.4, 0.6, 0.8, 1};
  for (int zeroed = 0; zeroed < 4; ++zeroed) {
    for (double const a : grid) {
      for (double const b : grid) {
        for (double const c : grid) {
          if (a == 0 && b == 0 && c == 0) {
            continue;
          }
          double values[4];
          double const given[3] = {a, b, c};
          for (int part = 0, next = 0; part < 4; ++part) {
            values[part] = part == zeroed ? 0.0 : given[next++];
          }
          rotations.push_back({values[0], values[1], values[2], values[3]});
        }
      }
    }
  }
  GltfParts parts = support::triangleParts();
  std::string nodes = "[";
  std::string roots = "[";
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    nodes += std::format(R"({}{{"mesh":0,"matrix":{}}})", i == 0 ? "" : ",", matrixText(rotations[i], {1, 1, 1}, {0, 0, 0}));
    roots += std::format("{}{}", i == 0 ? "" : ",", i);
  }
  parts.nodes = nodes + "]";
  parts.scenes = std::format(R"([{{"nodes":{}]}}])", roots);
  auto const model = cookParts(parts, support::triangleBin());
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == rotations.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    Rotation q = rotations[i];
    double const length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    q = {q.x / length, q.y / length, q.z / length, q.w / length};
    ModelNode const &node = model->nodes[i];
    double const dot = q.x * node.rotation.x + q.y * node.rotation.y + q.z * node.rotation.z + q.w * node.rotation.w;
    if (!(std::abs(dot) > 1.0 - 1e-5)) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
}

namespace {

std::vector<std::uint8_t> bytesOfFloats(std::vector<float> const &values) {
  std::vector<std::uint8_t> out(values.size() * sizeof(float));
  std::memcpy(out.data(), values.data(), out.size());
  return out;
}

/** A mesh of one primitive that has only POSITION, over `floats`, with the members of its buffer view and of its accessor written out. */
std::expected<ModelBinary, std::string> cookPositionsOver(std::vector<float> const &floats, std::string const &view, std::string const &accessor) {
  BinBuffer bin;
  bin.addBytes(bytesOfFloats(floats));
  GltfParts parts;
  parts.meshes = R"([{"primitives":[{"attributes":{"POSITION":0}}]}])";
  parts.bufferViews = std::format(R"([{{"buffer":0,{}}}])", view);
  parts.accessors = std::format(R"([{{"bufferView":0,{}}}])", accessor);
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

void checkTriangleAt(std::expected<ModelBinary, std::string> const &model) {
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  ModelPrimitive const &primitive = model->meshes[0].primitives[0];
  REQUIRE(primitive.vertexCount == 3);
  CHECK(vertexOf(primitive, 0).position[0] == 0.0f);
  CHECK(vertexOf(primitive, 1).position[0] == 1.0f);
  CHECK(vertexOf(primitive, 1).position[1] == 0.0f);
  CHECK(vertexOf(primitive, 2).position[0] == 0.0f);
  CHECK(vertexOf(primitive, 2).position[1] == 1.0f);
}

} // namespace

TEST_CASE("an_accessor_may_end_exactly_where_its_buffer_view_ends_and_not_an_element_later") {
  std::vector<float> const triangle{0, 0, 0, 1, 0, 0, 0, 1, 0};
  std::string const view = R"("byteOffset":0,"byteLength":36)";
  checkTriangleAt(cookPositionsOver(triangle, view, R"("componentType":5126,"type":"VEC3","count":3)"));
  auto const longer = cookPositionsOver(triangle, view, R"("componentType":5126,"type":"VEC3","count":4)");
  REQUIRE_FALSE(longer.has_value());
  INFO(longer.error());
  // tinygltf checks an accessor against its view before this importer does, with the same arithmetic.
  CHECK(contains(longer.error(), "accessor byte range [0,48) exceeds bufferView length 36"));
}

TEST_CASE("an_accessor_and_its_buffer_view_may_both_start_inside_the_buffer") {
  // The accessor's own offset, then the view's offset and the accessor's together; each reads from where the sum says.
  checkTriangleAt(cookPositionsOver({9, 0, 0, 0, 1, 0, 0, 0, 1, 0}, R"("byteOffset":0,"byteLength":40)", R"("byteOffset":4,"componentType":5126,"type":"VEC3","count":3)"));
  checkTriangleAt(cookPositionsOver({7, 7, 9, 0, 0, 0, 1, 0, 0, 0, 1, 0}, R"("byteOffset":8,"byteLength":40)",
                                    R"("byteOffset":4,"componentType":5126,"type":"VEC3","count":3)"));
  auto const past = cookPositionsOver({9, 0, 0, 0, 1, 0, 0, 0, 1, 0}, R"("byteOffset":0,"byteLength":40)", R"("byteOffset":8,"componentType":5126,"type":"VEC3","count":3)");
  REQUIRE_FALSE(past.has_value());
  INFO(past.error());
  CHECK(contains(past.error(), "accessor byte range [8,44) exceeds bufferView length 40"));
}

TEST_CASE("elements_may_be_further_apart_than_they_are_long_and_not_closer") {
  // Three positions with a float of something else after each: a stride of 16 for elements of 12.
  std::vector<float> const interleaved{0, 0, 0, 99, 1, 0, 0, 99, 0, 1, 0, 99};
  checkTriangleAt(cookPositionsOver(interleaved, R"("byteOffset":0,"byteLength":44,"byteStride":16)", R"("componentType":5126,"type":"VEC3","count":3)"));
  auto const short_ = cookPositionsOver(interleaved, R"("byteOffset":0,"byteLength":43,"byteStride":16)", R"("componentType":5126,"type":"VEC3","count":3)");
  REQUIRE_FALSE(short_.has_value());
  INFO(short_.error());
  CHECK(contains(short_.error(), "accessor byte range [0,44) exceeds bufferView length 43"));
  auto const closer = cookPositionsOver(interleaved, R"("byteOffset":0,"byteLength":36,"byteStride":8)", R"("componentType":5126,"type":"VEC3","count":3)");
  REQUIRE_FALSE(closer.has_value());
  INFO(closer.error());
  CHECK(contains(closer.error(), "byte stride/count overflows"));
}

TEST_CASE("an_accessor_that_claims_more_than_its_view_holds_is_refused_at_the_most_elements_and_past_it_without_allocating_them") {
  std::vector<float> const triangle{0, 0, 0, 1, 0, 0, 0, 1, 0};
  std::string const view = R"("byteOffset":0,"byteLength":36)";
  // 2^24 vertices is the most: it passes the count and is then too long for the 36 bytes there are.
  auto const most = cookPositionsOver(triangle, view, R"("componentType":5126,"type":"VEC3","count":16777216)");
  REQUIRE_FALSE(most.has_value());
  INFO(most.error());
  CHECK(contains(most.error(), "exceeds bufferView length 36"));
  auto const more = cookPositionsOver(triangle, view, R"("componentType":5126,"type":"VEC3","count":16777217)");
  REQUIRE_FALSE(more.has_value());
  INFO(more.error());
  CHECK(contains(more.error(), "exceeds bufferView length 36"));

  // For indices the most is 2^27.
  for (std::uint64_t const count : {std::uint64_t{134217728}, std::uint64_t{134217729}}) {
    GltfParts parts = support::triangleParts();
    parts.accessors = support::replaced(parts.accessors, R"("componentType":5123,"count":3)", std::format(R"("componentType":5123,"count":{})", count));
    auto const model = cookParts(parts, support::triangleBin());
    INFO(count);
    REQUIRE_FALSE(model.has_value());
    INFO(model.error());
    CHECK(contains(model.error(), "exceeds bufferView length 6"));
  }
}

TEST_CASE("a_component_type_that_is_not_read_is_refused_by_name") {
  std::vector<float> const room(18, 0.0f);
  auto const model = cookPositionsOver(room, R"("byteOffset":0,"byteLength":72)", R"("componentType":5130,"type":"VEC3","count":3)");
  REQUIRE_FALSE(model.has_value());
  INFO(model.error());
  CHECK(contains(model.error(), "5130 is invalid"));
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Strips and fans, and the edges of what a matrix may be (added after the second mutation pass)
// ---------------------------------------------------------------------------------------------------------------------------------

namespace {

/** Five vertices at (0, 0, 0) to (4, 0, 0), so that the x of a corner says which vertex it is, drawn as `mode` over `indices`. */
std::expected<ModelBinary, std::string> cookMode(int mode, std::vector<std::uint16_t> const &indices) {
  BinBuffer bin;
  bin.floats({0, 0, 0, 1, 0, 0, 2, 0, 0, 3, 0, 0, 4, 0, 0});
  std::size_t const offset = bin.add(std::span<std::uint16_t const>(indices.data(), indices.size()));
  GltfParts parts;
  parts.meshes = std::format(R"([{{"primitives":[{{"attributes":{{"POSITION":0}},"indices":1,"mode":{}}}]}}])", mode);
  parts.bufferViews = std::format(R"([{{"buffer":0,"byteOffset":0,"byteLength":60}},{{"buffer":0,"byteOffset":{},"byteLength":{}}}])", offset, indices.size() * 2);
  parts.accessors = std::format(R"([{{"bufferView":0,"componentType":5126,"count":5,"type":"VEC3"}},)"
                                R"({{"bufferView":1,"componentType":5123,"count":{},"type":"SCALAR"}}])",
                                indices.size());
  parts.bufferLength = bin.paddedSize();
  return cookParts(parts, bin);
}

/** The vertex each corner of the cooked primitive stands for (the x of its position). */
std::vector<int> cornersOf(ModelBinary const &model) {
  ModelPrimitive const &primitive = model.meshes[0].primitives[0];
  std::vector<int> corners;
  for (std::size_t i = 0; i < primitive.indexCount; ++i) {
    corners.push_back(static_cast<int>(vertexOf(primitive, indexOf(primitive, i)).position[0]));
  }
  return corners;
}

} // namespace

TEST_CASE("a_strip_is_a_triangle_for_each_index_from_the_third_with_the_winding_turned_back_and_a_fan_turns_about_its_first") {
  struct Case {
    int mode;
    std::vector<std::uint16_t> indices;
    std::vector<int> expected;
  };
  // Mode 5 is a strip, mode 6 a fan, mode 4 a list.
  std::vector<Case> const cases{
      {5, {0, 1, 2}, {0, 1, 2}},
      {5, {0, 1, 2, 3}, {0, 1, 2, 2, 1, 3}},
      {5, {0, 1, 2, 3, 4}, {0, 1, 2, 2, 1, 3, 2, 3, 4}},
      {5, {4, 3, 2, 1, 0}, {4, 3, 2, 2, 3, 1, 2, 1, 0}},
      {6, {0, 1, 2}, {0, 1, 2}},
      {6, {0, 1, 2, 3}, {0, 1, 2, 0, 2, 3}},
      {6, {0, 1, 2, 3, 4}, {0, 1, 2, 0, 2, 3, 0, 3, 4}},
      {6, {2, 4, 1, 0}, {2, 4, 1, 2, 1, 0}},
      {4, {0, 1, 2, 2, 1, 3}, {0, 1, 2, 2, 1, 3}},
  };
  for (Case const &c : cases) {
    auto const model = cookMode(c.mode, c.indices);
    INFO("mode " << c.mode << " with " << c.indices.size() << " indices");
    std::string const why = model ? std::string() : model.error();
    INFO(why);
    REQUIRE(model.has_value());
    CHECK(cornersOf(*model) == c.expected);
  }
  for (int const mode : {5, 6}) {
    auto const two = cookMode(mode, {0, 1});
    REQUIRE_FALSE(two.has_value());
    CHECK(contains(two.error(), "a strip or a fan needs 3 indices, this has 2"));
    auto const one = cookMode(mode, {0});
    REQUIRE_FALSE(one.has_value());
    CHECK(contains(one.error(), "a strip or a fan needs 3 indices, this has 1"));
  }
}

namespace {

/** A node whose `matrix` is the identity except for the numbers `edits` put at the places they name (0 to 15, column-major). */
std::expected<ModelBinary, std::string> cookMatrix(std::initializer_list<std::pair<int, double>> edits) {
  double m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  for (auto const &[place, value] : edits) {
    m[place] = value;
  }
  std::string text = "[";
  for (int i = 0; i < 16; ++i) {
    text += std::format("{}{}", i == 0 ? "" : ",", m[i]);
  }
  GltfParts parts = support::triangleParts();
  parts.nodes = std::format(R"([{{"mesh":0,"matrix":{}]}}])", text);
  return cookParts(parts, support::triangleBin());
}

} // namespace

TEST_CASE("the_last_row_of_a_matrix_may_be_off_by_a_millionth_and_not_by_more") {
  for (int const place : {3, 7, 11}) {
    for (double const sign : {1.0, -1.0}) {
      INFO("place " << place << " sign " << sign);
      CHECK(cookMatrix({{place, sign * 5e-7}}).has_value());
      CHECK(cookMatrix({{place, sign * 1e-6}}).has_value());
      auto const over = cookMatrix({{place, sign * 1.5e-6}});
      REQUIRE_FALSE(over.has_value());
      CHECK(contains(over.error(), "the matrix is not an affine transform"));
      CHECK_FALSE(cookMatrix({{place, sign * 5e-6}}).has_value());
    }
  }
  for (double const sign : {1.0, -1.0}) {
    INFO("sign " << sign);
    CHECK(cookMatrix({{15, 1.0 + sign * 5e-7}}).has_value());
    CHECK_FALSE(cookMatrix({{15, 1.0 + sign * 1.5e-6}}).has_value());
    CHECK_FALSE(cookMatrix({{15, 1.0 + sign * 5e-6}}).has_value());
  }
}

TEST_CASE("a_matrix_column_of_almost_no_length_is_a_scale_of_zero_and_one_of_a_few_trillionths_is_not") {
  for (int const column : {0, 1, 2}) {
    INFO("column " << column);
    CHECK(cookMatrix({{column * 5, 5e-12}}).has_value());
    auto const tiny = cookMatrix({{column * 5, 5e-13}});
    REQUIRE_FALSE(tiny.has_value());
    CHECK(contains(tiny.error(), "node 0: the matrix has a scale of 0 and cannot be inverted"));
    double const edge = 1e-12;
    if (std::sqrt(edge * edge) == edge) {
      CHECK_FALSE(cookMatrix({{column * 5, edge}}).has_value());
    }
  }
  auto const kept = cookMatrix({{0, 5e-12}});
  REQUIRE(kept.has_value());
  CHECK(kept->nodes[0].scale.x == 5e-12f);
}

TEST_CASE("a_matrix_with_no_volume_keeps_a_scale_that_is_not_mirrored") {
  // The second column is the first: the determinant is zero, which is not a mirror.
  auto const flat = cookMatrix({{4, 1.0}, {5, 0.0}});
  REQUIRE(flat.has_value());
  CHECK(flat->nodes[0].scale.x == 1.0f);
  CHECK(flat->nodes[0].scale.y == 1.0f);
}

TEST_CASE("a_matrix_is_taken_apart_into_parts_that_make_it_again_whichever_axis_is_mirrored") {
  std::mt19937_64 generator(20261023);
  auto unit = [&generator] { return static_cast<double>(generator() >> 11) * (1.0 / 9007199254740992.0) * 2.0 - 1.0; };
  struct Wanted {
    double matrix[9];
    glm::vec3 move;
  };
  std::vector<Wanted> wanted;
  GltfParts parts = support::triangleParts();
  std::string nodes = "[";
  std::string roots = "[";
  for (std::size_t i = 0; i < 240; ++i) {
    Rotation q{unit(), unit(), unit(), unit()};
    if (std::abs(q.x) + std::abs(q.y) + std::abs(q.z) + std::abs(q.w) < 0.1) {
      q.w = 1;
    }
    // The mirror is on no axis, then on x, y and z in turn, with a scale for each axis between a quarter and 4.
    double const sign[3] = {i % 4 == 1 ? -1.0 : 1.0, i % 4 == 2 ? -1.0 : 1.0, i % 4 == 3 ? -1.0 : 1.0};
    std::array<double, 3> const scale{sign[0] * (0.25 + 3.75 * std::abs(unit())), sign[1] * (0.25 + 3.75 * std::abs(unit())),
                                      sign[2] * (0.25 + 3.75 * std::abs(unit()))};
    std::array<double, 3> const move{unit() * 10, unit() * 10, unit() * 10};
    std::string const text = matrixText(q, scale, move);
    nodes += std::format("{}{{\"mesh\":0,\"matrix\":{}}}", i == 0 ? "" : ",", text);
    roots += std::format("{}{}", i == 0 ? "" : ",", i);
    // The same matrix in numbers: read back from its own text.
    Wanted w{};
    std::size_t at = 1;
    double all[16];
    for (int k = 0; k < 16; ++k) {
      std::size_t used = 0;
      all[k] = std::stod(text.substr(at), &used);
      at += used + 1;
    }
    for (int column = 0; column < 3; ++column) {
      for (int row = 0; row < 3; ++row) {
        w.matrix[column * 3 + row] = all[column * 4 + row];
      }
    }
    w.move = glm::vec3(static_cast<float>(all[12]), static_cast<float>(all[13]), static_cast<float>(all[14]));
    wanted.push_back(w);
  }
  parts.nodes = nodes + "]";
  parts.scenes = std::format(R"([{{"nodes":{}]}}])", roots);
  auto const model = cookParts(parts, support::triangleBin());
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == wanted.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    ModelNode const &node = model->nodes[i];
    glm::mat3 const turn = glm::mat3_cast(node.rotation);
    bool same = node.translation == wanted[i].move;
    for (int column = 0; column < 3; ++column) {
      for (int row = 0; row < 3; ++row) {
        double const made = static_cast<double>(turn[column][row]) * static_cast<double>(node.scale[column]);
        double const asked = wanted[i].matrix[column * 3 + row];
        same = same && std::abs(made - asked) < 1e-4 * (1.0 + std::abs(asked));
      }
    }
    if (!same) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The sign of a matrix's determinant, a parent in a file with no scenes, the shortest quaternion, numbers that are not finite
// (added after the third mutation pass)
// ---------------------------------------------------------------------------------------------------------------------------------

TEST_CASE("a_matrix_whose_columns_are_the_axes_in_any_order_and_either_sign_is_taken_apart_into_a_turn_and_a_scale_that_make_it_again") {
  // 6 orders of the axes and 8 signs: 24 turns and 24 mirrors, whose determinant is exactly +1 or -1, so a wrong sign of it is a wrong
  // turn. The columns are scaled by 1, 2 and 3, so a column is told from another.
  int const orders[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
  std::vector<std::array<double, 9>> wanted;
  std::string nodes = "[";
  std::string roots = "[";
  for (int const (&order)[3] : orders) {
    for (int signs = 0; signs < 8; ++signs) {
      std::array<double, 9> columns{};
      for (int column = 0; column < 3; ++column) {
        double const sign = (signs >> column) & 1 ? -1.0 : 1.0;
        columns[static_cast<std::size_t>(column * 3 + order[column])] = sign * (column + 1);
      }
      wanted.push_back(columns);
      std::string text = "[";
      for (int column = 0; column < 3; ++column) {
        for (int row = 0; row < 3; ++row) {
          text += std::format("{},", columns[static_cast<std::size_t>(column * 3 + row)]);
        }
        text += "0,";
      }
      text += "0,0,0,1]";
      std::size_t const at = wanted.size() - 1;
      nodes += std::format("{}{{\"mesh\":0,\"matrix\":{}}}", at == 0 ? "" : ",", text);
      roots += std::format("{}{}", at == 0 ? "" : ",", at);
    }
  }
  GltfParts parts = support::triangleParts();
  parts.nodes = nodes + "]";
  parts.scenes = std::format(R"([{{"nodes":{}]}}])", roots);
  auto const model = cookParts(parts, support::triangleBin());
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == wanted.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    ModelNode const &node = model->nodes[i];
    glm::mat3 const turn = glm::mat3_cast(node.rotation);
    bool same = std::abs(std::abs(node.scale.x) - 1.0f) < 1e-5f && std::abs(node.scale.y - 2.0f) < 1e-5f && std::abs(node.scale.z - 3.0f) < 1e-5f;
    for (int column = 0; column < 3; ++column) {
      for (int row = 0; row < 3; ++row) {
        double const made = static_cast<double>(turn[column][row]) * static_cast<double>(node.scale[column]);
        same = same && std::abs(made - wanted[i][static_cast<std::size_t>(column * 3 + row)]) < 1e-5;
      }
    }
    if (!same) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
}

TEST_CASE("in_a_file_with_no_scenes_a_child_of_the_first_node_is_not_a_root") {
  GltfParts parts = support::triangleParts();
  parts.scene = "";
  parts.scenes = "";
  parts.nodes = R"([{"mesh":0,"children":[1]},{"mesh":0}])";
  auto const model = cookParts(parts, support::triangleBin());
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == 2);
  CHECK(model->nodes[0].parent == -1);
  CHECK(model->nodes[1].parent == 0);
}

TEST_CASE("a_quaternion_is_refused_below_a_length_of_a_trillionth_and_taken_at_it") {
  auto rotated = [](std::string const &quaternion) {
    GltfParts parts = support::triangleParts();
    parts.nodes = std::format(R"([{{"mesh":0,"rotation":{}}}])", quaternion);
    return cookParts(parts, support::triangleBin());
  };
  double const edge = 1e-12;
  if (std::sqrt(edge * edge) == edge) {
    auto const at = rotated("[1e-12,0,0,0]");
    std::string const why = at ? std::string() : at.error();
    INFO(why);
    REQUIRE(at.has_value());
    CHECK(at->nodes[0].rotation.x == 1.0f);
  }
  auto const below = rotated("[1e-13,0,0,0]");
  REQUIRE_FALSE(below.has_value());
  CHECK(contains(below.error(), "node 0: the rotation is not a quaternion that can be normalized"));
  auto const none = rotated("[0,0,0,0]");
  REQUIRE_FALSE(none.has_value());
  CHECK(contains(none.error(), "node 0: the rotation is not a quaternion that can be normalized"));
}

TEST_CASE("a_number_too_large_for_a_double_in_a_node_is_refused_by_the_parser_in_every_place_it_can_stand") {
  // The importer checks that a translation, a scale, a rotation and a matrix are finite, but tinygltf's parser refuses such a number first,
  // so those checks are defence in depth that no file can reach.
  auto cooked = [](std::string const &member) {
    GltfParts parts = support::triangleParts();
    parts.nodes = std::format(R"([{{"mesh":0,{}}}])", member);
    return cookParts(parts, support::triangleBin());
  };
  for (int place = 0; place < 3; ++place) {
    for (char const *const name : {"translation", "scale"}) {
      std::string numbers[3] = {name[0] == 't' ? "0" : "1", name[0] == 't' ? "0" : "1", name[0] == 't' ? "0" : "1"};
      numbers[place] = "1e999";
      auto const model = cooked(std::format(R"("{}":[{},{},{}])", name, numbers[0], numbers[1], numbers[2]));
      INFO(name << " at " << place);
      REQUIRE_FALSE(model.has_value());
      INFO(model.error());
      CHECK(contains(model.error(), "Failed to parse GLB JSON chunk"));
    }
  }
}

TEST_CASE("a_matrix_of_a_rotation_with_parts_of_every_size_is_taken_apart_without_losing_the_small_ones") {
  // A branch that divides by a part of 1e-11 (or by one that rounds to zero) loses every digit; the sizes below put each part, in turn,
  // where a wrong choice of the branch to take would divide by it.
  double const sizes[8] = {0.0, 1e-11, -1e-11, 1e-6, 0.5, -0.5, 1.0, -1.0};
  std::vector<Rotation> rotations;
  for (double const x : sizes) {
    for (double const y : sizes) {
      for (double const z : sizes) {
        for (double const w : sizes) {
          if (std::abs(x) < 1e-3 && std::abs(y) < 1e-3 && std::abs(z) < 1e-3 && std::abs(w) < 1e-3) {
            continue;
          }
          rotations.push_back({x, y, z, w});
        }
      }
    }
  }
  GltfParts parts = support::triangleParts();
  std::string nodes = "[";
  std::string roots = "[";
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    nodes += std::format(R"({}{{"mesh":0,"matrix":{}}})", i == 0 ? "" : ",", matrixText(rotations[i], {1, 1, 1}, {0, 0, 0}));
    roots += std::format("{}{}", i == 0 ? "" : ",", i);
  }
  parts.nodes = nodes + "]";
  parts.scenes = std::format(R"([{{"nodes":{}]}}])", roots);
  auto const model = cookParts(parts, support::triangleBin());
  std::string const why = model ? std::string() : model.error();
  INFO(why);
  REQUIRE(model.has_value());
  REQUIRE(model->nodes.size() == rotations.size());
  std::size_t wrong = 0;
  for (std::size_t i = 0; i < rotations.size(); ++i) {
    Rotation q = rotations[i];
    double const length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    q = {q.x / length, q.y / length, q.z / length, q.w / length};
    ModelNode const &node = model->nodes[i];
    double const dot = q.x * node.rotation.x + q.y * node.rotation.y + q.z * node.rotation.z + q.w * node.rotation.w;
    // A quaternion and its negative are one rotation. A dot product hides an error in a small part (it enters at the second order), so
    // each part is compared on its own, to what a float holds.
    double const sign = dot < 0 ? -1.0 : 1.0;
    double const worst = std::max({std::abs(q.x - sign * node.rotation.x), std::abs(q.y - sign * node.rotation.y), std::abs(q.z - sign * node.rotation.z),
                                   std::abs(q.w - sign * node.rotation.w)});
    if (!(worst < 2e-7)) {
      ++wrong;
    }
  }
  CHECK(wrong == 0);
}
