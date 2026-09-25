#include "Engine/ModelLoader.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtx/hash.hpp>

#define TINYOBJLOADER_IMPLEMENTATION
#include <tiny_obj_loader.h>

namespace {

struct VertexHash {
  size_t operator()(Vertex const &vertex) const noexcept {
    size_t hash = vertex.texCoord;
    for (int16_t coordinate : vertex.position) {
      hash = hash * 31 + static_cast<size_t>(static_cast<uint16_t>(coordinate));
    }
    for (int8_t value : vertex.lighting) {
      hash = hash * 31 + static_cast<size_t>(static_cast<uint8_t>(value));
    }
    return hash;
  }
};

} // namespace

MeshData loadObj(std::filesystem::path const &file) {
  tinyobj::attrib_t attrib;
  std::vector<tinyobj::shape_t> shapes;
  std::vector<tinyobj::material_t> materials;
  std::string warn, err;

  if (!tinyobj::LoadObj(&attrib, &shapes, &materials, &warn, &err, file.string().c_str())) {
    throw std::runtime_error(warn + err);
  }

  MeshData data;
  std::unordered_map<Vertex, uint32_t, VertexHash> uniqueVertices{};

  // Vertices hold positions as whole numbers of a unit that is the same all over the mesh: the finest that keeps the
  // farthest vertex in range.
  float farthest = 1e-6f;
  for (float coordinate : attrib.vertices) {
    farthest = std::max(farthest, std::abs(coordinate));
  }
  data.positionUnit = std::max(1.0f, std::floor(32000.0f / farthest));

  for (const auto &shape : shapes) {
    for (const auto &index : shape.mesh.indices) {
      glm::vec3 position{attrib.vertices[3 * index.vertex_index + 0], attrib.vertices[3 * index.vertex_index + 1],
                         attrib.vertices[3 * index.vertex_index + 2]};

      // Texture coordinates are kept in eighths of a tile, which is coarse for a detailed texture (the voxel game's
      // textures are tiles a few pixels across, which is what the vertex format is made for).
      glm::vec2 texCoord{attrib.texcoords[2 * index.texcoord_index + 0],
                         1.0f - attrib.texcoords[2 * index.texcoord_index + 1]};

      // Models without normals are left unlit.
      std::array<int8_t, 4> lighting = {0, 0, 0, 0};
      if (index.normal_index >= 0) {
        glm::vec3 normal{attrib.normals[3 * index.normal_index + 0], attrib.normals[3 * index.normal_index + 1],
                         attrib.normals[3 * index.normal_index + 2]};
        lighting = Vertex::packLighting(normal, 1.0f);
      }
      Vertex vertex = Vertex::make(position, data.positionUnit, {1.0f, 1.0f, 1.0f}, texCoord, 0, lighting);

      auto [it, inserted] = uniqueVertices.insert({vertex, static_cast<uint32_t>(data.vertices.size())});
      if (inserted) {
        data.vertices.push_back(vertex);
      }

      data.indices.push_back(it->second);
    }
  }

  return data;
}
