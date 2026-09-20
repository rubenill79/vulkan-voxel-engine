#include "Engine/ModelLoader.hpp"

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
    return ((std::hash<glm::vec3>()(vertex.pos) ^ (std::hash<glm::vec3>()(vertex.color) << 1)) >> 1) ^
           (std::hash<glm::vec2>()(vertex.texCoord) << 1);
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

  for (const auto &shape : shapes) {
    for (const auto &index : shape.mesh.indices) {
      Vertex vertex{};

      vertex.pos = {attrib.vertices[3 * index.vertex_index + 0], attrib.vertices[3 * index.vertex_index + 1],
                    attrib.vertices[3 * index.vertex_index + 2]};

      vertex.texCoord = {attrib.texcoords[2 * index.texcoord_index + 0],
                         1.0f - attrib.texcoords[2 * index.texcoord_index + 1]};

      vertex.color = {1.0f, 1.0f, 1.0f};

      // Models without normals are left unlit.
      if (index.normal_index >= 0) {
        glm::vec3 normal{attrib.normals[3 * index.normal_index + 0], attrib.normals[3 * index.normal_index + 1],
                         attrib.normals[3 * index.normal_index + 2]};
        vertex.lighting = Vertex::packLighting(normal, 1.0f);
      }

      auto [it, inserted] = uniqueVertices.insert({vertex, static_cast<uint32_t>(data.vertices.size())});
      if (inserted) {
        data.vertices.push_back(vertex);
      }

      data.indices.push_back(it->second);
    }
  }

  return data;
}
