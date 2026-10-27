#include "Models/ModelBinary.hpp"

#include <bit>
#include <cmath>
#include <cstring>
#include <format>

#include "Serialization/Binary.hpp"

namespace models {

static_assert(std::endian::native == std::endian::little, "the blobs of a cooked model are little-endian floats and integers as they lie in memory");

namespace {

bool finite(glm::vec3 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool finite(glm::vec4 const &v) noexcept { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }

std::expected<void, std::string> validateTexture(ModelTexture const &texture, char const *what, std::size_t material, std::size_t imageCount) {
  if (texture.image < -1 || (texture.image >= 0 && static_cast<std::size_t>(texture.image) >= imageCount)) {
    return std::unexpected(std::format("material {}: the {} texture is image {}, and the model has {} images", material, what, texture.image, imageCount));
  }
  return {};
}

std::expected<void, std::string> validatePrimitive(ModelPrimitive const &primitive, std::size_t mesh, std::size_t index, std::size_t materialCount) {
  std::string const where = std::format("mesh {} primitive {}", mesh, index);
  if (primitive.material < -1 || (primitive.material >= 0 && static_cast<std::size_t>(primitive.material) >= materialCount)) {
    return std::unexpected(std::format("{}: material {}, and the model has {} materials", where, primitive.material, materialCount));
  }
  if (primitive.vertexCount == 0 || primitive.indexCount == 0 || primitive.indexCount % 3 != 0) {
    return std::unexpected(std::format("{}: {} vertices and {} indices (it needs some, and three for each triangle)", where, primitive.vertexCount,
                                       primitive.indexCount));
  }
  if (primitive.vertices.size() != std::uint64_t{primitive.vertexCount} * vertexBytes) {
    return std::unexpected(std::format("{}: {} vertices are {} bytes, this has {}", where, primitive.vertexCount,
                                       std::uint64_t{primitive.vertexCount} * vertexBytes, primitive.vertices.size()));
  }
  if (primitive.indices.size() != std::uint64_t{primitive.indexCount} * indexBytes) {
    return std::unexpected(std::format("{}: {} indices are {} bytes, this has {}", where, primitive.indexCount,
                                       std::uint64_t{primitive.indexCount} * indexBytes, primitive.indices.size()));
  }
  if (!finite(primitive.boundsMin) || !finite(primitive.boundsMax) || primitive.boundsMin.x > primitive.boundsMax.x ||
      primitive.boundsMin.y > primitive.boundsMax.y || primitive.boundsMin.z > primitive.boundsMax.z) {
    return std::unexpected(std::format("{}: the bounds are not a box of finite numbers", where));
  }
  for (std::uint32_t i = 0; i < primitive.indexCount; ++i) {
    std::uint32_t value = 0;
    std::memcpy(&value, primitive.indices.data() + std::size_t{i} * indexBytes, indexBytes);
    if (value >= primitive.vertexCount) {
      return std::unexpected(std::format("{}: index {} is {}, and there are {} vertices", where, i, value, primitive.vertexCount));
    }
  }
  for (std::uint32_t v = 0; v < primitive.vertexCount; ++v) {
    ModelVertex vertex;
    std::memcpy(&vertex, primitive.vertices.data() + std::size_t{v} * vertexBytes, vertexBytes);
    for (int axis = 0; axis < 3; ++axis) {
      float const p = vertex.position[axis];
      if (!std::isfinite(p) || !std::isfinite(vertex.normal[axis])) {
        return std::unexpected(std::format("{}: vertex {} has a number that is not finite", where, v));
      }
      if (p < primitive.boundsMin[axis] || p > primitive.boundsMax[axis]) {
        return std::unexpected(std::format("{}: vertex {} lies outside the bounds", where, v));
      }
    }
    if (!std::isfinite(vertex.texcoord[0]) || !std::isfinite(vertex.texcoord[1])) {
      return std::unexpected(std::format("{}: vertex {} has a number that is not finite", where, v));
    }
  }
  return {};
}

} // namespace

std::uint64_t payloadBytes(ModelBinary const &model) noexcept {
  std::uint64_t total = 0;
  for (ModelMesh const &mesh : model.meshes) {
    for (ModelPrimitive const &primitive : mesh.primitives) {
      total += primitive.vertices.size() + primitive.indices.size();
    }
  }
  for (ModelImage const &image : model.images) {
    total += image.texture.bytes.size();
  }
  return total;
}

std::expected<void, std::string> validate(ModelBinary const &model) {
  if (model.nodes.size() > maxNodes || model.meshes.size() > maxMeshes || model.materials.size() > maxMaterials || model.images.size() > maxImages) {
    return std::unexpected(std::format("a model has at most {} nodes, {} meshes, {} materials and {} images, this has {}, {}, {} and {}", maxNodes,
                                       maxMeshes, maxMaterials, maxImages, model.nodes.size(), model.meshes.size(), model.materials.size(),
                                       model.images.size()));
  }
  std::uint64_t primitives = 0;
  for (ModelMesh const &mesh : model.meshes) {
    primitives += mesh.primitives.size();
  }
  if (primitives > maxPrimitives) {
    return std::unexpected(std::format("a model has at most {} primitives, this has {}", maxPrimitives, primitives));
  }
  for (std::size_t i = 0; i < model.nodes.size(); ++i) {
    ModelNode const &node = model.nodes[i];
    if (node.parent < -1 || (node.parent >= 0 && static_cast<std::size_t>(node.parent) >= i)) {
      return std::unexpected(std::format("node {}: its parent is {}, which is not an earlier node", i, node.parent));
    }
    if (node.mesh < -1 || (node.mesh >= 0 && static_cast<std::size_t>(node.mesh) >= model.meshes.size())) {
      return std::unexpected(std::format("node {}: mesh {}, and the model has {} meshes", i, node.mesh, model.meshes.size()));
    }
    float const length = node.rotation.x * node.rotation.x + node.rotation.y * node.rotation.y + node.rotation.z * node.rotation.z +
                         node.rotation.w * node.rotation.w;
    if (!finite(node.translation) || !finite(node.scale) || !std::isfinite(length) || length < 0.99f || length > 1.01f) {
      return std::unexpected(std::format("node {}: the transform is not made of finite numbers and a unit rotation", i));
    }
  }
  for (std::size_t m = 0; m < model.meshes.size(); ++m) {
    for (std::size_t p = 0; p < model.meshes[m].primitives.size(); ++p) {
      if (std::expected<void, std::string> const valid = validatePrimitive(model.meshes[m].primitives[p], m, p, model.materials.size()); !valid) {
        return valid;
      }
    }
  }
  for (std::size_t m = 0; m < model.materials.size(); ++m) {
    ModelMaterial const &material = model.materials[m];
    if (!finite(material.baseColor) || !finite(material.emissive) || !std::isfinite(material.metallic) || !std::isfinite(material.roughness) ||
        !std::isfinite(material.normalScale) || !std::isfinite(material.occlusionStrength) || !std::isfinite(material.alphaCutoff)) {
      return std::unexpected(std::format("material {}: a factor is not finite", m));
    }
    struct Use {
      ModelTexture const &texture;
      char const *what;
    };
    for (Use const &use : {Use{material.baseColorTexture, "base colour"}, Use{material.metallicRoughnessTexture, "metallic-roughness"},
                           Use{material.normalTexture, "normal"}, Use{material.occlusionTexture, "occlusion"},
                           Use{material.emissiveTexture, "emissive"}}) {
      if (std::expected<void, std::string> const valid = validateTexture(use.texture, use.what, m, model.images.size()); !valid) {
        return valid;
      }
    }
  }
  for (std::size_t i = 0; i < model.images.size(); ++i) {
    if (std::expected<void, std::string> const valid = textures::validate(model.images[i].texture); !valid) {
      return std::unexpected(std::format("image {}: {}", i, valid.error()));
    }
  }
  if (std::uint64_t const bytes = payloadBytes(model); bytes > maxCookedBytes) {
    return std::unexpected(std::format("a model of {} bytes of vertices, indices and images is over the limit of {}", bytes, maxCookedBytes));
  }
  return {};
}

assets::Decoder<ModelBinary> modelDecoder() {
  return [](std::span<std::byte const> cooked, std::string_view path) -> std::expected<ModelBinary, std::string> {
    ModelBinary model;
    std::span<std::uint8_t const> const bytes{reinterpret_cast<std::uint8_t const *>(cooked.data()), cooked.size()};
    std::expected<serialization::ReadReport, serialization::Issue> const loaded =
        serialization::loadBinary(bytes, model, serialization::BinaryLimits::trusted());
    if (!loaded) {
      return std::unexpected(serialization::formatBinary(loaded.error(), path));
    }
    if (std::expected<void, std::string> const valid = validate(model); !valid) {
      return std::unexpected(std::format("{}: {}", path, valid.error()));
    }
    return model;
  };
}

} // namespace models
