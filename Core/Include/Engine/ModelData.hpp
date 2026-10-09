#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include <glm/glm.hpp>

/**
 * @brief One vertex of a glTF model, as the model renderer draws it (the model's own space: Z up, in blocks).
 */
struct ModelVertex {
  glm::vec3 position;
  glm::vec3 normal;
  glm::vec2 texCoord;
};

/**
 * @brief A picture a model's materials use, decoded to 8-bit RGBA, row by row from the top.
 */
struct ModelImage {
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint8_t> rgba;
};

/**
 * @brief A glTF material (metallic-roughness): the factors and the pictures they are multiplied with.
 *
 * Each picture is an index into ModelData::images, or -1 for none (then the factor alone is the value). The base color and the
 * emissive pictures hold colors (sRGB); the others hold numbers (linear): the metallic-roughness picture has the roughness in its
 * green and the metalness in its blue, the occlusion picture its occlusion in the red, and the normal picture the tangent-space
 * normal in its red, green and blue.
 */
struct ModelMaterial {
  std::string name;
  glm::vec4 baseColor{1.0f};
  float metallic = 1.0f;
  float roughness = 1.0f;
  glm::vec3 emissive{0.0f};
  float normalScale = 1.0f;
  float occlusionStrength = 1.0f;
  /** @brief True for glTF's alphaMode MASK (and BLEND, which is drawn the same): pixels under alphaCutoff are left out. */
  bool alphaMask = false;
  float alphaCutoff = 0.5f;
  bool doubleSided = false;
  int baseColorImage = -1;
  int metallicRoughnessImage = -1;
  int normalImage = -1;
  int occlusionImage = -1;
  int emissiveImage = -1;
};

/**
 * @brief The triangles of a model that are drawn with one material: a run of ModelData::indices.
 */
struct ModelPrimitive {
  uint32_t firstIndex = 0;
  uint32_t indexCount = 0;
  uint32_t material = 0;
};

/**
 * @brief A model read from a glTF file, ready to be turned into a GPU model (see Renderer::createModel()).
 *
 * glTF is Y up and in meters; the game is Z up and in blocks, a block a meter: the loader turns every position and normal so that the
 * model stands on the ground the way it was made (its front, glTF's +Z, looks toward the game's -Y). The nodes' transforms are
 * applied, so a model that was made of several meshes is one.
 */
struct ModelData {
  std::string name;
  std::vector<ModelVertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<ModelPrimitive> primitives;
  std::vector<ModelMaterial> materials;
  std::vector<ModelImage> images;
  /** @brief The corners of the box that holds every vertex. */
  glm::vec3 boundsMin{0.0f};
  glm::vec3 boundsMax{0.0f};
};

/**
 * @brief Read a glTF file (.gltf with its .bin and pictures beside it, or a single .glb).
 *
 * The file is read by tinygltf (the way the "Loading glTF" chapter of the engine tutorial does: LoadBinaryFromFile for a .glb, LoadASCIIFromFile for a .gltf, by the
 * file's extension), which parses the JSON, loads the buffers and decodes the pictures; the loader turns the result into a ModelData.
 *
 * Supported: triangle meshes (lists, strips, fans) with positions, normals and one set of texture coordinates, node transforms,
 * the metallic-roughness material with its five pictures, MASK and BLEND alpha (both as a cut-out), double-sided materials and
 * KHR_materials_emissive_strength. Not supported (and ignored): animations, skins, cameras, lights, sparse accessors, vertex colors
 * and texture transforms, and a picture that a material reads with the second set of texture coordinates (the factor alone is used for it). A file that needs
 * an extension that changes how the data is stored (Draco, meshopt, KTX2) is refused.
 * @param file The path of the file.
 * @return The model.
 * @throws std::runtime_error With a message that says what is wrong with the file.
 */
ModelData loadGltf(std::filesystem::path const &file);
