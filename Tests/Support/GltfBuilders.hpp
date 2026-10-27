#pragma once

#include <cstdint>
#include <cstring>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Support/ImageBuilders.hpp"

/**
 * @file
 * glTF files made by the tests themselves, so that the importer's tests need no files: a binary buffer that grows in 4-byte aligned
 * parts, a GLB container around a JSON text and a buffer, and a one-triangle model (positions, normals, texture coordinates and
 * 16-bit indices) whose parts a test changes before it packs them. The JSON is plain text, so a hostile variant is a text
 * replacement.
 */
namespace support {

/** @brief A binary buffer whose parts start on 4-byte boundaries, as glTF wants. */
struct BinBuffer {
  std::vector<std::uint8_t> bytes;

  /** @brief Add raw bytes; returns the offset they start at. */
  std::size_t addBytes(std::span<std::uint8_t const> part) {
    while (bytes.size() % 4 != 0) {
      bytes.push_back(0);
    }
    std::size_t const offset = bytes.size();
    bytes.insert(bytes.end(), part.begin(), part.end());
    return offset;
  }

  template <class T> std::size_t add(std::span<T const> values) {
    return addBytes(std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(values.data()), values.size_bytes()));
  }

  std::size_t floats(std::initializer_list<float> values) { return add(std::span<float const>(values.begin(), values.size())); }
  std::size_t u16s(std::initializer_list<std::uint16_t> values) { return add(std::span<std::uint16_t const>(values.begin(), values.size())); }
  std::size_t u32s(std::initializer_list<std::uint32_t> values) { return add(std::span<std::uint32_t const>(values.begin(), values.size())); }

  /** @brief The size the buffer is padded to when it is packed. */
  std::size_t paddedSize() const { return (bytes.size() + 3) / 4 * 4; }
};

/** @brief A GLB container: the JSON chunk (padded with spaces) and, when `bin` is not empty, the binary chunk (padded with zeros). */
inline std::vector<std::uint8_t> glb(std::string json, std::vector<std::uint8_t> bin) {
  while (json.size() % 4 != 0) {
    json.push_back(' ');
  }
  while (bin.size() % 4 != 0) {
    bin.push_back(0);
  }
  std::uint32_t const length = static_cast<std::uint32_t>(12 + 8 + json.size() + (bin.empty() ? 0 : 8 + bin.size()));
  std::vector<std::uint8_t> out{'g', 'l', 'T', 'F'};
  putLe32(out, 2);
  putLe32(out, length);
  putLe32(out, static_cast<std::uint32_t>(json.size()));
  putLe32(out, 0x4E4F534Au);
  out.insert(out.end(), json.begin(), json.end());
  if (!bin.empty()) {
    putLe32(out, static_cast<std::uint32_t>(bin.size()));
    putLe32(out, 0x004E4942u);
    out.insert(out.end(), bin.begin(), bin.end());
  }
  return out;
}

/** @brief The parts of a glTF document, each a piece of JSON text (an empty one leaves the member out). */
struct GltfParts {
  std::string scene = "0";
  std::string scenes = R"([{"nodes":[0]}])";
  std::string nodes = R"([{"mesh":0}])";
  std::string meshes;
  std::string materials;
  std::string textures;
  std::string images;
  std::string samplers;
  std::string accessors;
  std::string bufferViews;
  /** Members of the document's root object written as they are, each ending with a comma: `"extensionsRequired":["X"],`. */
  std::string extra;
  /** The buffer's declared length. */
  std::size_t bufferLength = 0;
  /** The buffer's URI; empty is the GLB's binary chunk. */
  std::string bufferUri;
};

inline std::string gltfJson(GltfParts const &parts) {
  std::string json = R"({"asset":{"version":"2.0"},)";
  json += parts.extra;
  auto member = [&json](char const *name, std::string const &value) {
    if (!value.empty()) {
      json += std::format("\"{}\":{},", name, value);
    }
  };
  if (!parts.scene.empty() && !parts.scenes.empty()) {
    member("scene", parts.scene);
  }
  member("scenes", parts.scenes);
  member("nodes", parts.nodes);
  member("meshes", parts.meshes);
  member("materials", parts.materials);
  member("textures", parts.textures);
  member("images", parts.images);
  member("samplers", parts.samplers);
  member("accessors", parts.accessors);
  member("bufferViews", parts.bufferViews);
  if (parts.bufferUri.empty()) {
    json += std::format(R"("buffers":[{{"byteLength":{}}}])", parts.bufferLength);
  } else {
    json += std::format(R"("buffers":[{{"byteLength":{},"uri":"{}"}}])", parts.bufferLength, parts.bufferUri);
  }
  json += "}";
  return json;
}

/** @brief The standard triangle: where its parts lie in the binary buffer. */
struct TriangleLayout {
  std::size_t positions = 0;
  std::size_t normals = 36;
  std::size_t texcoords = 72;
  std::size_t indices = 96;
  std::size_t total = 104;
};

inline BinBuffer triangleBin() {
  BinBuffer bin;
  bin.floats({0, 0, 0, 1, 0, 0, 0, 1, 0});
  bin.floats({0, 0, 1, 0, 0, 1, 0, 0, 1});
  bin.floats({0, 0, 1, 0, 0, 1});
  bin.u16s({0, 1, 2});
  return bin;
}

/** @brief One mesh of one triangle, with normals, texture coordinates and indices; the node, the scene and the mesh are 0. */
inline GltfParts triangleParts() {
  TriangleLayout const at;
  GltfParts parts;
  parts.meshes = R"([{"name":"tri","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3}]}])";
  parts.bufferViews = std::format(
      R"([{{"buffer":0,"byteOffset":{},"byteLength":36,"target":34962}},{{"buffer":0,"byteOffset":{},"byteLength":36,"target":34962}},)"
      R"({{"buffer":0,"byteOffset":{},"byteLength":24,"target":34962}},{{"buffer":0,"byteOffset":{},"byteLength":6,"target":34963}}])",
      at.positions, at.normals, at.texcoords, at.indices);
  parts.accessors =
      R"([{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},)"
      R"({"bufferView":1,"componentType":5126,"count":3,"type":"VEC3"},)"
      R"({"bufferView":2,"componentType":5126,"count":3,"type":"VEC2"},)"
      R"({"bufferView":3,"componentType":5123,"count":3,"type":"SCALAR"}])";
  parts.bufferLength = at.total;
  return parts;
}

/** @brief Replace the one occurrence of `from` in `text` (the test fails to compile its meaning if it is not there: it returns `text` unchanged). */
inline std::string replaced(std::string text, std::string_view from, std::string_view to) {
  std::size_t const at = text.find(from);
  if (at != std::string::npos) {
    text.replace(at, from.size(), to);
  }
  return text;
}

} // namespace support
