#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <expected>
#include <functional>
#include <limits>
#include <span>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Models/ModelBinary.hpp"
#include "Serialization/Binary.hpp"

using namespace models;

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

void setVertex(ModelPrimitive &primitive, std::size_t index, ModelVertex const &vertex) {
  std::memcpy(primitive.vertices.data() + index * vertexBytes, &vertex, vertexBytes);
}

void setIndex(ModelPrimitive &primitive, std::size_t index, std::uint32_t value) {
  std::memcpy(primitive.indices.data() + index * indexBytes, &value, indexBytes);
}

/** A model that passes: a root, a child that holds a mesh of one triangle, one material and the one image it uses. */
ModelBinary validModel() {
  ModelBinary model;
  ModelNode root;
  root.name = "root";
  ModelNode child;
  child.name = "child";
  child.parent = 0;
  child.mesh = 0;
  child.translation = glm::vec3(1, 2, 3);
  model.nodes = {root, child};

  ModelPrimitive primitive;
  primitive.material = 0;
  primitive.vertexCount = 3;
  primitive.indexCount = 3;
  primitive.vertices.resize(3 * vertexBytes);
  primitive.indices.resize(3 * indexBytes);
  setVertex(primitive, 0, ModelVertex{{0, 0, 0}, {0, 0, 1}, {0, 0}});
  setVertex(primitive, 1, ModelVertex{{1, 0, 0}, {0, 0, 1}, {1, 0}});
  setVertex(primitive, 2, ModelVertex{{0, 1, 0}, {0, 0, 1}, {0, 1}});
  for (std::uint32_t i = 0; i < 3; ++i) {
    setIndex(primitive, i, i);
  }
  primitive.boundsMin = glm::vec3(0, 0, 0);
  primitive.boundsMax = glm::vec3(1, 1, 0);
  ModelMesh mesh;
  mesh.name = "mesh";
  mesh.primitives = {primitive};
  model.meshes = {mesh};

  ModelMaterial material;
  material.baseColorTexture.image = 0;
  model.materials = {material};

  ModelImage image;
  image.name = "image";
  image.texture.width = 1;
  image.texture.height = 1;
  image.texture.bytes = {1, 2, 3, 4};
  model.images = {image};
  return model;
}

std::vector<std::uint8_t> encoded(ModelBinary const &model) {
  auto const bytes = serialization::toBinary(model);
  REQUIRE(bytes.has_value());
  return *bytes;
}

std::expected<ModelBinary, std::string> decode(std::vector<std::uint8_t> const &bytes) {
  return modelDecoder()(std::as_bytes(std::span(bytes.data(), bytes.size())), "models/m.glb");
}

} // namespace

TEST_CASE("a_vertex_is_thirty_two_bytes_and_an_index_four") {
  CHECK(vertexBytes == 32);
  CHECK(sizeof(ModelVertex) == 32);
  CHECK(offsetof(ModelVertex, position) == 0);
  CHECK(offsetof(ModelVertex, normal) == 12);
  CHECK(offsetof(ModelVertex, texcoord) == 24);
  CHECK(indexBytes == 4);
}

TEST_CASE("a_model_that_agrees_with_itself_is_valid_and_an_empty_one_too") {
  CHECK(validate(validModel()).has_value());
  CHECK(validate(ModelBinary{}).has_value());
}

TEST_CASE("a_model_whose_parts_disagree_is_refused_and_the_reason_says_which_part") {
  struct Case {
    char const *name;
    std::function<void(ModelBinary &)> edit;
    char const *expect;
  };
  static constexpr float nan = std::numeric_limits<float>::quiet_NaN();
  std::vector<Case> const cases{
      {"a parent that is not earlier", [](ModelBinary &m) { m.nodes[0].parent = 1; }, "node 0: its parent is 1"},
      {"a parent that is itself", [](ModelBinary &m) { m.nodes[1].parent = 1; }, "node 1: its parent is 1"},
      {"a parent below -1", [](ModelBinary &m) { m.nodes[1].parent = -2; }, "node 1: its parent is -2"},
      {"a mesh past the meshes", [](ModelBinary &m) { m.nodes[1].mesh = 1; }, "node 1: mesh 1"},
      {"a translation that is not a number", [](ModelBinary &m) { m.nodes[1].translation.y = nan; }, "node 1: the transform"},
      {"a scale that is infinite", [](ModelBinary &m) { m.nodes[0].scale.z = std::numeric_limits<float>::infinity(); }, "node 0: the transform"},
      {"a rotation that is not a unit", [](ModelBinary &m) { m.nodes[1].rotation = glm::quat(2.0f, 0.0f, 0.0f, 0.0f); }, "node 1: the transform"},
      {"a material past the materials", [](ModelBinary &m) { m.meshes[0].primitives[0].material = 1; }, "mesh 0 primitive 0: material 1"},
      {"no triangles", [](ModelBinary &m) { m.meshes[0].primitives[0].indexCount = 0; }, "mesh 0 primitive 0: 3 vertices and 0 indices"},
      {"indices that are not three for a triangle", [](ModelBinary &m) {
         m.meshes[0].primitives[0].indexCount = 2;
         m.meshes[0].primitives[0].indices.resize(2 * indexBytes);
       }, "and three for each triangle"},
      {"a vertex blob of the wrong size", [](ModelBinary &m) { m.meshes[0].primitives[0].vertices.pop_back(); }, "3 vertices are 96 bytes, this has 95"},
      {"an index blob of the wrong size", [](ModelBinary &m) { m.meshes[0].primitives[0].indices.push_back(0); }, "3 indices are 12 bytes, this has 13"},
      {"an index past the vertices", [](ModelBinary &m) { setIndex(m.meshes[0].primitives[0], 2, 3); }, "index 2 is 3, and there are 3 vertices"},
      {"bounds that are upside down", [](ModelBinary &m) { m.meshes[0].primitives[0].boundsMin.x = 5; }, "the bounds are not a box"},
      {"bounds that are not a number", [](ModelBinary &m) { m.meshes[0].primitives[0].boundsMax.y = nan; }, "the bounds are not a box"},
      {"a vertex outside its bounds", [](ModelBinary &m) { m.meshes[0].primitives[0].boundsMax.x = 0.5f; }, "vertex 1 lies outside the bounds"},
      {"a position that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 0, ModelVertex{{nan, 0, 0}, {0, 0, 1}, {0, 0}}); }, "vertex 0 has a number that is not finite"},
      {"a normal that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 2, ModelVertex{{0, 1, 0}, {0, nan, 1}, {0, 1}}); }, "vertex 2 has a number that is not finite"},
      {"a texture coordinate that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 1, ModelVertex{{1, 0, 0}, {0, 0, 1}, {nan, 0}}); }, "vertex 1 has a number that is not finite"},
      {"a factor that is not a number", [](ModelBinary &m) { m.materials[0].roughness = nan; }, "material 0: a factor is not finite"},
      {"an emissive colour that is infinite", [](ModelBinary &m) { m.materials[0].emissive.x = std::numeric_limits<float>::infinity(); }, "material 0: a factor"},
      {"an image past the images", [](ModelBinary &m) { m.materials[0].normalTexture.image = 1; }, "material 0: the normal texture is image 1"},
      {"an emissive image below -1", [](ModelBinary &m) { m.materials[0].emissiveTexture.image = -2; }, "material 0: the emissive texture is image -2"},
      {"an occlusion image past the images", [](ModelBinary &m) { m.materials[0].occlusionTexture.image = 7; }, "the occlusion texture is image 7"},
      {"a metallic-roughness image past the images", [](ModelBinary &m) { m.materials[0].metallicRoughnessTexture.image = 7; }, "the metallic-roughness texture is image 7"},
      {"a base colour image past the images", [](ModelBinary &m) { m.materials[0].baseColorTexture.image = 7; }, "the base colour texture is image 7"},
      {"an image whose bytes are not its size", [](ModelBinary &m) { m.images[0].texture.bytes.push_back(0); }, "image 0: a 1 x 1 texture"},
      {"more nodes than the limit", [](ModelBinary &m) { m.nodes.resize(maxNodes + 1); }, "at most 65536 nodes"},
      {"a first node that is its own parent", [](ModelBinary &m) { m.nodes[0].parent = 0; }, "node 0: its parent is 0"},
      {"a mesh when there are none", [](ModelBinary &m) { m.meshes.clear(); }, "node 1: mesh 0, and the model has 0 meshes"},
      {"a mesh below -1", [](ModelBinary &m) { m.nodes[1].mesh = -2; }, "node 1: mesh -2"},
      {"a material when there are none", [](ModelBinary &m) { m.materials.clear(); }, "mesh 0 primitive 0: material 0, and the model has 0 materials"},
      {"a material below -1", [](ModelBinary &m) { m.meshes[0].primitives[0].material = -2; }, "mesh 0 primitive 0: material -2"},
      {"an image when there are none", [](ModelBinary &m) { m.images.clear(); }, "material 0: the base colour texture is image 0, and the model has 0 images"},
      {"no vertices", [](ModelBinary &m) { m.meshes[0].primitives[0].vertexCount = 0; }, "mesh 0 primitive 0: 0 vertices and 3 indices"},
      {"the first index past the vertices", [](ModelBinary &m) { setIndex(m.meshes[0].primitives[0], 0, 3); }, "index 0 is 3, and there are 3 vertices"},
      {"a position's z that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 1, ModelVertex{{1, 0, nan}, {0, 0, 1}, {1, 0}}); }, "vertex 1 has a number that is not finite"},
      {"a normal's z that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 2, ModelVertex{{0, 1, 0}, {0, 0, nan}, {0, 1}}); }, "vertex 2 has a number that is not finite"},
      {"a texture coordinate's v that is not a number", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 2, ModelVertex{{0, 1, 0}, {0, 0, 1}, {0, nan}}); }, "vertex 2 has a number that is not finite"},
      {"a vertex outside its bounds in z", [](ModelBinary &m) { setVertex(m.meshes[0].primitives[0], 0, ModelVertex{{0, 0, 5}, {0, 0, 1}, {0, 0}}); }, "vertex 0 lies outside the bounds"},
  };
  for (Case const &c : cases) {
    ModelBinary model = validModel();
    c.edit(model);
    auto const valid = validate(model);
    INFO(c.name);
    REQUIRE_FALSE(valid.has_value());
    CHECK(contains(valid.error(), c.expect));
  }
}

TEST_CASE("a_model_with_exactly_the_most_of_each_part_is_valid_and_one_more_is_not") {
  auto const checkCount = [](std::function<void(ModelBinary &, std::size_t)> const &fill, std::size_t most, char const *expect) {
    ModelBinary model;
    fill(model, most);
    INFO(expect);
    CHECK(validate(model).has_value());
    fill(model, most + 1);
    auto const over = validate(model);
    REQUIRE_FALSE(over.has_value());
    CHECK(contains(over.error(), expect));
  };
  checkCount([](ModelBinary &m, std::size_t n) { m.nodes.resize(n); }, maxNodes, "at most 65536 nodes");
  checkCount([](ModelBinary &m, std::size_t n) { m.meshes.resize(n); }, maxMeshes, "65536 meshes");
  checkCount([](ModelBinary &m, std::size_t n) { m.materials.resize(n); }, maxMaterials, "65536 materials");
  checkCount(
      [](ModelBinary &m, std::size_t n) {
        ModelImage image;
        image.texture.width = 1;
        image.texture.height = 1;
        image.texture.bytes = {0, 0, 0, 0};
        m.images.assign(n, image);
      },
      maxImages, "4096 images");
  // The primitives are counted over all the meshes together.
  ModelBinary donor = validModel();
  ModelPrimitive const primitive = donor.meshes[0].primitives[0];
  checkCount(
      [&](ModelBinary &m, std::size_t n) {
        m.materials.resize(1);
        m.meshes.assign(1, ModelMesh{});
        m.meshes[0].primitives.assign(n, primitive);
      },
      maxPrimitives, "at most 262144 primitives");
}

TEST_CASE("the_limits_of_a_model_are_the_ones_the_record_names") {
  CHECK(maxNodes == 65536);
  CHECK(maxMeshes == 65536);
  CHECK(maxPrimitives == 262144);
  CHECK(maxMaterials == 65536);
  CHECK(maxImages == 4096);
  CHECK(maxCookedBytes == (std::uint64_t{512} << 20));
}

TEST_CASE("a_part_made_with_nothing_said_is_what_a_gltf_file_with_nothing_said_means") {
  ModelNode const node;
  CHECK(node.parent == -1);
  CHECK(node.mesh == -1);
  CHECK(node.translation == glm::vec3(0));
  CHECK(node.rotation == glm::quat(1.0f, 0.0f, 0.0f, 0.0f));
  CHECK(node.scale == glm::vec3(1));
  ModelMaterial const material;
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
  CHECK(material.baseColorTexture.wrapU == Wrap::Repeat);
  CHECK(material.baseColorTexture.wrapV == Wrap::Repeat);
  CHECK_FALSE(material.baseColorTexture.nearest);
  ModelPrimitive const primitive;
  CHECK(primitive.material == -1);
  CHECK(primitive.vertexCount == 0);
  CHECK(primitive.indexCount == 0);
}

TEST_CASE("the_payload_is_the_vertices_the_indices_and_the_images") {
  CHECK(payloadBytes(ModelBinary{}) == 0);
  CHECK(payloadBytes(validModel()) == 3 * 32 + 3 * 4 + 4);
}

TEST_CASE("a_model_goes_through_the_binary_format_and_the_decoder_unchanged") {
  ModelBinary original = validModel();
  original.nodes[1].rotation = glm::quat(0.5f, 0.5f, 0.5f, 0.5f);
  original.materials[0].alphaMode = AlphaMode::Blend;
  original.materials[0].baseColorTexture.wrapU = Wrap::Mirror;
  original.materials[0].baseColorTexture.nearest = true;
  std::vector<std::uint8_t> const bytes = encoded(original);
  auto const decoded = decode(bytes);
  REQUIRE(decoded.has_value());
  CHECK(decoded->nodes[1].name == "child");
  CHECK(decoded->nodes[1].translation == glm::vec3(1, 2, 3));
  CHECK(decoded->nodes[1].rotation == glm::quat(0.5f, 0.5f, 0.5f, 0.5f));
  CHECK(decoded->materials[0].alphaMode == AlphaMode::Blend);
  CHECK(decoded->materials[0].baseColorTexture.wrapU == Wrap::Mirror);
  CHECK(decoded->materials[0].baseColorTexture.nearest);
  CHECK(decoded->meshes[0].primitives[0].vertices == original.meshes[0].primitives[0].vertices);
  CHECK(decoded->images[0].texture.bytes == original.images[0].texture.bytes);
  CHECK(encoded(*decoded) == bytes);
}

TEST_CASE("the_decoder_refuses_bytes_that_are_not_a_model_and_a_model_that_does_not_agree_with_itself_with_the_file_name") {
  auto const garbage = decode({1, 2, 3, 4});
  REQUIRE_FALSE(garbage.has_value());
  CHECK(contains(garbage.error(), "models/m.glb"));
  CHECK_FALSE(decode({}).has_value());

  ModelBinary broken = validModel();
  broken.meshes[0].primitives[0].material = 9;
  auto const refused = decode(encoded(broken));
  REQUIRE_FALSE(refused.has_value());
  CHECK(contains(refused.error(), "models/m.glb: mesh 0 primitive 0: material 9"));

  // Every cut of a good file is refused, and none crashes.
  std::vector<std::uint8_t> const good = encoded(validModel());
  for (std::size_t length = 0; length < good.size(); ++length) {
    CHECK_FALSE(decode(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length))).has_value());
  }
}
