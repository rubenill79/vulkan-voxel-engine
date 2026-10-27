#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

#include "Assets/AssetResources.hpp"
#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"
#include "Textures/TextureBinary.hpp"

/**
 * @file
 * The cooked form of a model (Docs/adr/010-drawing-a-scene.md, section D): a tree of nodes, the meshes they point at, the
 * materials and the images, all in one described type written with the binary format. The vertices and the indices are blobs of raw
 * little-endian bytes (a mesh is megabytes of numbers, and a descriptor for each would cost more than the copy to the GPU), in the
 * layout of `ModelVertex` and of `uint32`; the images are decoded and mipped `TextureBinary` values inside the same blob, so a model
 * is one asset and a re-import of any of its files replaces all of it.
 *
 * **Nodes come parents first:** a node's parent is an earlier node or none, so a pass over the array composes the transforms with no
 * recursion. A node's transform is a translation, a rotation and a scale, as the file has them (a file that gave a matrix has it
 * taken apart); an animated part of a block entity is found by the name of its node.
 */
namespace models {

/** @brief What one vertex of a model is in memory: 32 bytes of full-precision floats. A model's `vertices` blob is an array of these. */
struct ModelVertex {
  float position[3];
  float normal[3];
  float texcoord[2];
};
static_assert(sizeof(ModelVertex) == 32);

inline constexpr std::size_t vertexBytes = sizeof(ModelVertex);
/** @brief Indices are always `uint32`; the smaller `uint16` would halve a mesh's index memory and is a later, measured change. */
inline constexpr std::size_t indexBytes = 4;

/** @brief The most of each thing in one model, and the most bytes of all the vertices, indices and images together. **[P]** */
inline constexpr std::uint32_t maxNodes = 65536;
inline constexpr std::uint32_t maxMeshes = 65536;
inline constexpr std::uint32_t maxPrimitives = 262144;
inline constexpr std::uint32_t maxMaterials = 65536;
inline constexpr std::uint32_t maxImages = 4096;
inline constexpr std::uint64_t maxCookedBytes = std::uint64_t{512} << 20;

enum class AlphaMode : std::uint8_t { Opaque, Mask, Blend };
ENGINE_ENUM(AlphaMode, "render.AlphaMode", ENGINE_ENUMERATOR(Opaque), ENGINE_ENUMERATOR(Mask), ENGINE_ENUMERATOR(Blend))

enum class Wrap : std::uint8_t { Repeat, Clamp, Mirror };
ENGINE_ENUM(Wrap, "render.Wrap", ENGINE_ENUMERATOR(Repeat), ENGINE_ENUMERATOR(Clamp), ENGINE_ENUMERATOR(Mirror))

/** @brief A material's use of an image and the sampler it asks for. */
struct ModelTexture {
  /** An index into `ModelBinary::images`, or -1 for none. */
  std::int32_t image = -1;
  Wrap wrapU = Wrap::Repeat;
  Wrap wrapV = Wrap::Repeat;
  /** Take the nearest texel instead of blending (the file's sampler asked for it). */
  bool nearest = false;
};
ENGINE_TYPE(ModelTexture, "render.ModelTexture", 1, ENGINE_FIELD(image), ENGINE_FIELD(wrapU), ENGINE_FIELD(wrapV), ENGINE_FIELD(nearest))

/** @brief The metallic-roughness subset of glTF's materials. Colour textures are sRGB images and the others are linear data. */
struct ModelMaterial {
  std::string name;
  glm::vec4 baseColor = glm::vec4(1.0f);
  float metallic = 1.0f;
  float roughness = 1.0f;
  glm::vec3 emissive = glm::vec3(0.0f);
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  AlphaMode alphaMode = AlphaMode::Opaque;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  ModelTexture baseColorTexture;
  ModelTexture metallicRoughnessTexture;
  ModelTexture normalTexture;
  ModelTexture occlusionTexture;
  ModelTexture emissiveTexture;
};
ENGINE_TYPE(ModelMaterial, "render.ModelMaterial", 1, ENGINE_FIELD(name), ENGINE_FIELD(baseColor), ENGINE_FIELD(metallic),
            ENGINE_FIELD(roughness), ENGINE_FIELD(emissive), ENGINE_FIELD(normalScale), ENGINE_FIELD(occlusionStrength),
            ENGINE_FIELD(alphaMode), ENGINE_FIELD(alphaCutoff), ENGINE_FIELD(doubleSided), ENGINE_FIELD(baseColorTexture),
            ENGINE_FIELD(metallicRoughnessTexture), ENGINE_FIELD(normalTexture), ENGINE_FIELD(occlusionTexture),
            ENGINE_FIELD(emissiveTexture))

struct ModelImage {
  std::string name;
  textures::TextureBinary texture;
};
ENGINE_TYPE(ModelImage, "render.ModelImage", 1, ENGINE_FIELD(name), ENGINE_FIELD(texture))

/** @brief The triangles of a mesh that one material draws. */
struct ModelPrimitive {
  /** An index into `ModelBinary::materials`, or -1 for the default (a white, rough, opaque material). */
  std::int32_t material = -1;
  std::uint32_t vertexCount = 0;
  std::uint32_t indexCount = 0;
  /** The box that holds every position, in the mesh's own space. */
  glm::vec3 boundsMin = glm::vec3(0.0f);
  glm::vec3 boundsMax = glm::vec3(0.0f);
  /** `vertexCount` `ModelVertex` values (a blob). */
  std::vector<std::uint8_t> vertices;
  /** `indexCount` `uint32` values, three for each triangle, each below `vertexCount` (a blob). */
  std::vector<std::uint8_t> indices;
};
ENGINE_TYPE(ModelPrimitive, "render.ModelPrimitive", 1, ENGINE_FIELD(material), ENGINE_FIELD(vertexCount), ENGINE_FIELD(indexCount),
            ENGINE_FIELD(boundsMin), ENGINE_FIELD(boundsMax), ENGINE_FIELD(vertices), ENGINE_FIELD(indices))

struct ModelMesh {
  std::string name;
  std::vector<ModelPrimitive> primitives;
};
ENGINE_TYPE(ModelMesh, "render.ModelMesh", 1, ENGINE_FIELD(name), ENGINE_FIELD(primitives))

struct ModelNode {
  std::string name;
  /** An earlier node, or -1 for a root. */
  std::int32_t parent = -1;
  /** An index into `ModelBinary::meshes`, or -1 for a node that only holds a place. */
  std::int32_t mesh = -1;
  glm::vec3 translation = glm::vec3(0.0f);
  /** A unit quaternion, `[x, y, z, w]`. */
  glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
  glm::vec3 scale = glm::vec3(1.0f);
};
ENGINE_TYPE(ModelNode, "render.ModelNode", 1, ENGINE_FIELD(name), ENGINE_FIELD(parent), ENGINE_FIELD(mesh), ENGINE_FIELD(translation),
            ENGINE_FIELD(rotation), ENGINE_FIELD(scale))

struct ModelBinary {
  std::vector<ModelNode> nodes;
  std::vector<ModelMesh> meshes;
  std::vector<ModelMaterial> materials;
  std::vector<ModelImage> images;
};
ENGINE_TYPE(ModelBinary, "render.ModelBinary", 1, ENGINE_FIELD(nodes), ENGINE_FIELD(meshes), ENGINE_FIELD(materials), ENGINE_FIELD(images))

/**
 * @brief Whether the parts agree: counts within the limits, nodes parents first, every index in range, the blobs the size their counts
 * say, three indices a triangle and each below the vertex count, every number finite, bounds that hold the positions, and valid images.
 * The reason is a sentence without the file's name.
 */
std::expected<void, std::string> validate(ModelBinary const &model);

/** @brief The bytes of all the vertices, indices and images of a model (what `maxCookedBytes` limits). */
std::uint64_t payloadBytes(ModelBinary const &model) noexcept;

/** @brief The decoder that goes with `GltfImporter`: the binary format into a `ModelBinary`, validated. */
assets::Decoder<ModelBinary> modelDecoder();

} // namespace models
