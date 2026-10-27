#pragma once

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "Assets/Importer.hpp"
#include "Models/ModelBinary.hpp"

/**
 * @file
 * glTF models as assets (Docs/adr/010-drawing-a-scene.md, section D): `.glb` and `.gltf` are read by tinygltf version 3 (a C parser
 * that builds the file's tables and loads its buffers) and cooked into a `ModelBinary`.
 *
 * What the parser does not do, this does: tinygltf v3 reads no accessor and no image, so every number goes through a reader with its
 * own bounds checks (the buffer view's range inside the buffer, the accessor's range inside the view, the stride, the component
 * type, the count against the limits), every index in the buffers is checked against the vertex count, and every image is found
 * (a slice of a buffer, a data URI or a file read as a dependency) and decoded by the engine's one `stb_image`.
 *
 * **Left out with a warning:** skins, morph targets, animations, cameras, lights, nodes outside the scene, points and lines, and
 * every attribute but POSITION, NORMAL and TEXCOORD_0. **An error:** sparse accessors, an extension the file requires (apart from
 * `KHR_mesh_quantization`, whose integer attributes the reader takes), a node reached twice, a texture coordinate set other than 0 is
 * a warning and the texture is dropped.
 */
namespace models {

/** @brief Numbers handed to tinygltf, and the largest cooked model; **[P]**, proposals until a real mod's models say otherwise. */
inline constexpr std::uint64_t gltfMemoryBudget = std::uint64_t{1} << 30;
inline constexpr std::uint64_t gltfMaxSingleAllocation = std::uint64_t{256} << 20;
inline constexpr std::uint64_t gltfMaxExternalFile = std::uint64_t{128} << 20;
/** @brief The most vertices one primitive may have. */
inline constexpr std::uint64_t maxPrimitiveVertices = std::uint64_t{1} << 24;

/** @brief The decoded value of a percent-encoded URI (`my%20file.png`), or an error for a bad escape or a NUL. */
std::expected<std::string, std::string> decodePercent(std::string_view uri);

class GltfImporter final : public assets::Importer {
public:
  std::string_view name() const noexcept override { return "gltf"; }
  /** @brief 1: raise it when the layout of a vertex, the normals, the colour spaces or the order of the nodes change. */
  std::uint32_t version() const noexcept override { return 1; }
  std::vector<std::string> suffixes() const override { return {".glb", ".gltf"}; }
  std::expected<assets::Bytes, std::string> import(assets::ImportContext &context) const override;
};

/** @brief The cooked model: what `import` makes before it is written in the binary format. */
std::expected<ModelBinary, std::string> cookModel(assets::ImportContext &context);

} // namespace models
