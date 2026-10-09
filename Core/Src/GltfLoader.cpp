#include "Engine/ModelData.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

#include <glm/gtc/matrix_inverse.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

// tinygltf reads the file (see the "Loading glTF" chapter of the engine tutorial): this file turns what it read into a ModelData. The pictures are decoded by the
// stb_image that Texture.cpp has the code of (so tinygltf does not bring a copy of its own), and nothing is written.
#include <stb_image.h>
#define TINYGLTF_NO_INCLUDE_STB_IMAGE
#define TINYGLTF_NO_STB_IMAGE_WRITE
#define TINYGLTF_IMPLEMENTATION
#include <tiny_gltf.h>

namespace {

[[noreturn]] void fail(std::string const &what) { throw std::runtime_error(what); }

// How big what the file asks for may be (a damaged or hostile file would otherwise ask for gigabytes).
constexpr std::size_t MAX_ELEMENTS = std::size_t{1} << 28;
constexpr int MAX_PICTURE_SIDE = 16384;
constexpr int MAX_NODE_DEPTH = 64;

std::string utf8(std::filesystem::path const &path) {
  auto const text = path.u8string();
  return std::string(reinterpret_cast<char const *>(text.data()), text.size());
}

// ---- The conversion of a tinygltf::Model. ----

class Converter {
public:
  Converter(tinygltf::Model const &gltf, std::filesystem::path const &file) : gltf(gltf) { model.name = file.stem().string(); }

  ModelData convert() {
    checkExtensions();
    if (gltf.nodes.empty()) {
      fail("the glTF file has no nodes");
    }
    // The scene to draw: the file's own, or the first, or (without scenes) every node that is nobody's child.
    std::vector<int> roots;
    int const sceneIndex = gltf.defaultScene >= 0 ? gltf.defaultScene : 0;
    if (!gltf.scenes.empty() && static_cast<std::size_t>(sceneIndex) < gltf.scenes.size()) {
      roots = gltf.scenes[static_cast<std::size_t>(sceneIndex)].nodes;
    } else {
      std::vector<bool> isChild(gltf.nodes.size(), false);
      for (tinygltf::Node const &node : gltf.nodes) {
        for (int child : node.children) {
          if (child >= 0 && static_cast<std::size_t>(child) < isChild.size()) {
            isChild[static_cast<std::size_t>(child)] = true;
          }
        }
      }
      for (std::size_t i = 0; i < isChild.size(); ++i) {
        if (!isChild[i]) {
          roots.push_back(static_cast<int>(i));
        }
      }
    }
    for (int node : roots) {
      visit(node, glm::mat4(1.0f), 0);
    }
    finish();
    return std::move(model);
  }

private:
  tinygltf::Model const &gltf;
  ModelData model;
  std::map<int, uint32_t> materialOf;                   // glTF material index (-1: none) -> index in model.materials
  std::map<int, int> pictureIndex;                      // glTF image index -> index in model.images
  std::vector<std::vector<uint32_t>> indicesOfMaterial; // by index in model.materials
  bool boundsStarted = false;

  void checkExtensions() const {
    // The extensions that change how the data is stored are not read; the ones that only add to a material are.
    static char const *const KNOWN[] = {"KHR_materials_emissive_strength", "KHR_texture_transform", "KHR_mesh_quantization"};
    for (std::string const &extension : gltf.extensionsRequired) {
      if (std::ranges::none_of(KNOWN, [&](char const *name) { return extension == name; })) {
        fail("the glTF file needs the extension " + extension + ", which is not supported");
      }
    }
  }

  template <typename T> static T const &at(std::vector<T> const &list, int index, char const *what) {
    if (index < 0 || static_cast<std::size_t>(index) >= list.size()) {
      fail(std::string("the glTF file refers to ") + what + "[" + std::to_string(index) + "], which is not there");
    }
    return list[static_cast<std::size_t>(index)];
  }

  // ---- Accessors: where the numbers of a mesh are. ----

  struct Elements {
    uint8_t const *data = nullptr; // null: all zeros
    std::size_t stride = 0;
    std::size_t count = 0;
    int components = 0;
    int componentType = 0;
    bool normalized = false;
  };

  Elements elements(int index) const {
    tinygltf::Accessor const &accessor = at(gltf.accessors, index, "accessors");
    if (accessor.sparse.isSparse) {
      fail("accessor " + std::to_string(index) + " is sparse, which is not supported");
    }
    Elements out;
    out.count = accessor.count;
    out.componentType = accessor.componentType;
    out.normalized = accessor.normalized;
    out.components = tinygltf::GetNumComponentsInType(static_cast<uint32_t>(accessor.type));
    int const size = tinygltf::GetComponentSizeInBytes(static_cast<uint32_t>(accessor.componentType));
    if (out.components < 1 || out.components > 4 || size < 1 || size > 4) {
      fail("accessor " + std::to_string(index) + " has a type that is not supported");
    }
    if (out.count > MAX_ELEMENTS) {
      fail("accessor " + std::to_string(index) + " has too many elements");
    }
    if (accessor.bufferView < 0) {
      return out; // all zeros
    }
    tinygltf::BufferView const &view = at(gltf.bufferViews, accessor.bufferView, "bufferViews");
    tinygltf::Buffer const &buffer = at(gltf.buffers, view.buffer, "buffers");
    std::size_t const elementSize = static_cast<std::size_t>(out.components) * static_cast<std::size_t>(size);
    out.stride = view.byteStride != 0 ? view.byteStride : elementSize;
    std::size_t const start = view.byteOffset + accessor.byteOffset;
    std::size_t const needed = out.count == 0 ? 0 : (out.count - 1) * out.stride + elementSize;
    if (start > buffer.data.size() || needed > buffer.data.size() - start || view.byteOffset + view.byteLength > buffer.data.size() ||
        accessor.byteOffset + needed > view.byteLength) {
      fail("accessor " + std::to_string(index) + " reaches past the end of its data");
    }
    out.data = buffer.data.data() + start;
    return out;
  }

  static float component(uint8_t const *place, int componentType, bool normalized) {
    switch (componentType) {
    case TINYGLTF_COMPONENT_TYPE_BYTE: {
      int8_t v;
      std::memcpy(&v, place, 1);
      return normalized ? std::max(static_cast<float>(v) / 127.0f, -1.0f) : static_cast<float>(v);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE: return normalized ? static_cast<float>(*place) / 255.0f : static_cast<float>(*place);
    case TINYGLTF_COMPONENT_TYPE_SHORT: {
      int16_t v;
      std::memcpy(&v, place, 2);
      return normalized ? std::max(static_cast<float>(v) / 32767.0f, -1.0f) : static_cast<float>(v);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT: {
      uint16_t v;
      std::memcpy(&v, place, 2);
      return normalized ? static_cast<float>(v) / 65535.0f : static_cast<float>(v);
    }
    case TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT: {
      uint32_t v;
      std::memcpy(&v, place, 4);
      return static_cast<float>(v);
    }
    default: {
      float v;
      std::memcpy(&v, place, 4);
      return v;
    }
    }
  }

  // The numbers of an accessor, `components` of each element (missing ones are zero).
  std::vector<float> readFloats(int index, int components) const {
    Elements const found = elements(index);
    std::vector<float> out(found.count * static_cast<std::size_t>(components), 0.0f);
    if (!found.data) {
      return out;
    }
    int const size = tinygltf::GetComponentSizeInBytes(static_cast<uint32_t>(found.componentType));
    for (std::size_t i = 0; i < found.count; ++i) {
      for (int c = 0; c < std::min(components, found.components); ++c) {
        out[i * static_cast<std::size_t>(components) + static_cast<std::size_t>(c)] =
            component(found.data + i * found.stride + static_cast<std::size_t>(c * size), found.componentType, found.normalized);
      }
    }
    return out;
  }

  std::vector<uint32_t> readIndices(int index) const {
    Elements const found = elements(index);
    if (found.components != 1 || (found.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_BYTE && found.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_SHORT &&
                                  found.componentType != TINYGLTF_COMPONENT_TYPE_UNSIGNED_INT)) {
      fail("the indices of a mesh have to be unsigned bytes, shorts or ints");
    }
    std::vector<uint32_t> out(found.count, 0u);
    if (!found.data) {
      return out;
    }
    int const size = tinygltf::GetComponentSizeInBytes(static_cast<uint32_t>(found.componentType));
    for (std::size_t i = 0; i < found.count; ++i) {
      uint32_t value = 0;
      std::memcpy(&value, found.data + i * found.stride, static_cast<std::size_t>(size)); // (little endian)
      out[i] = value;
    }
    return out;
  }

  // ---- Materials and pictures. ----

  // The picture of a material's texture slot, or -1: the texture's image, decoded once. A slot that reads the second set of texture coordinates (which a model
  // here does not have) or a picture format that is not supported has none: the factor alone is used.
  int pictureOf(int textureIndex, int texCoord) {
    if (textureIndex < 0 || texCoord != 0) {
      return -1;
    }
    tinygltf::Texture const &texture = at(gltf.textures, textureIndex, "textures");
    if (texture.source < 0) {
      return -1;
    }
    if (auto found = pictureIndex.find(texture.source); found != pictureIndex.end()) {
      return found->second;
    }
    tinygltf::Image const &image = at(gltf.images, texture.source, "images");
    // tinygltf decoded it to 8 or 16 bits of red, green, blue and alpha (4 channels unless it was asked to keep the file's own); 8 bits are what is kept.
    if (image.width < 1 || image.height < 1 || image.width > MAX_PICTURE_SIDE || image.height > MAX_PICTURE_SIDE || image.component < 1 || image.component > 4 ||
        (image.bits != 8 && image.bits != 16)) {
      fail("picture " + std::to_string(texture.source) + " could not be read (PNG and JPEG are supported, up to " + std::to_string(MAX_PICTURE_SIDE) + " pixels)");
    }
    std::size_t const pixels = std::size_t{static_cast<uint32_t>(image.width)} * static_cast<uint32_t>(image.height);
    std::size_t const bytesPerChannel = static_cast<std::size_t>(image.bits / 8);
    if (image.image.size() < pixels * static_cast<std::size_t>(image.component) * bytesPerChannel) {
      fail("picture " + std::to_string(texture.source) + " has fewer pixels than its size says");
    }
    ModelImage decoded;
    decoded.width = static_cast<uint32_t>(image.width);
    decoded.height = static_cast<uint32_t>(image.height);
    decoded.rgba.resize(pixels * 4);
    for (std::size_t i = 0; i < pixels; ++i) {
      auto channel = [&](int c) {
        // (A 16-bit channel is two bytes, the high one last.)
        return image.image[(i * static_cast<std::size_t>(image.component) + static_cast<std::size_t>(c)) * bytesPerChannel + bytesPerChannel - 1];
      };
      uint8_t red, green, blue, alpha;
      switch (image.component) {
      case 1: red = green = blue = channel(0), alpha = 255; break;
      case 2: red = green = blue = channel(0), alpha = channel(1); break;
      case 3: red = channel(0), green = channel(1), blue = channel(2), alpha = 255; break;
      default: red = channel(0), green = channel(1), blue = channel(2), alpha = channel(3); break;
      }
      decoded.rgba[i * 4 + 0] = red;
      decoded.rgba[i * 4 + 1] = green;
      decoded.rgba[i * 4 + 2] = blue;
      decoded.rgba[i * 4 + 3] = alpha;
    }
    model.images.push_back(std::move(decoded));
    int const mine = static_cast<int>(model.images.size()) - 1;
    pictureIndex[texture.source] = mine;
    return mine;
  }

  static float number(double value) { return static_cast<float>(value); }

  uint32_t materialIndex(int gltfIndex) {
    if (auto found = materialOf.find(gltfIndex); found != materialOf.end()) {
      return found->second;
    }
    ModelMaterial material;
    if (gltfIndex >= 0) {
      tinygltf::Material const &source = at(gltf.materials, gltfIndex, "materials");
      material.name = source.name;
      tinygltf::PbrMetallicRoughness const &pbr = source.pbrMetallicRoughness;
      if (pbr.baseColorFactor.size() == 4) {
        for (int i = 0; i < 4; ++i) {
          material.baseColor[i] = number(pbr.baseColorFactor[static_cast<std::size_t>(i)]);
        }
      }
      material.metallic = std::clamp(number(pbr.metallicFactor), 0.0f, 1.0f);
      material.roughness = std::clamp(number(pbr.roughnessFactor), 0.0f, 1.0f);
      material.baseColorImage = pictureOf(pbr.baseColorTexture.index, pbr.baseColorTexture.texCoord);
      material.metallicRoughnessImage = pictureOf(pbr.metallicRoughnessTexture.index, pbr.metallicRoughnessTexture.texCoord);
      material.normalImage = pictureOf(source.normalTexture.index, source.normalTexture.texCoord);
      material.normalScale = number(source.normalTexture.scale);
      material.occlusionImage = pictureOf(source.occlusionTexture.index, source.occlusionTexture.texCoord);
      material.occlusionStrength = std::clamp(number(source.occlusionTexture.strength), 0.0f, 1.0f);
      material.emissiveImage = pictureOf(source.emissiveTexture.index, source.emissiveTexture.texCoord);
      if (source.emissiveFactor.size() == 3) {
        for (int i = 0; i < 3; ++i) {
          material.emissive[i] = std::max(number(source.emissiveFactor[static_cast<std::size_t>(i)]), 0.0f);
        }
      }
      if (auto strength = source.extensions.find("KHR_materials_emissive_strength"); strength != source.extensions.end() && strength->second.Has("emissiveStrength")) {
        tinygltf::Value const &value = strength->second.Get("emissiveStrength");
        if (value.IsNumber()) {
          material.emissive *= std::max(number(value.GetNumberAsDouble()), 0.0f);
        }
      }
      material.alphaMask = source.alphaMode == "MASK" || source.alphaMode == "BLEND";
      material.alphaCutoff = source.alphaMode == "BLEND" ? 0.5f : number(source.alphaCutoff);
      material.doubleSided = source.doubleSided;
    } else {
      material.name = "default";
    }
    model.materials.push_back(std::move(material));
    indicesOfMaterial.emplace_back();
    uint32_t const mine = static_cast<uint32_t>(model.materials.size() - 1);
    materialOf[gltfIndex] = mine;
    return mine;
  }

  // ---- The scene. ----

  static glm::mat4 nodeMatrix(tinygltf::Node const &node) {
    if (node.matrix.size() == 16) {
      glm::mat4 out(1.0f);
      for (int i = 0; i < 16; ++i) {
        out[i / 4][i % 4] = number(node.matrix[static_cast<std::size_t>(i)]);
      }
      return out;
    }
    glm::vec3 translation(0.0f);
    glm::vec3 scale(1.0f);
    glm::quat rotation(1.0f, 0.0f, 0.0f, 0.0f);
    if (node.translation.size() == 3) {
      translation = {number(node.translation[0]), number(node.translation[1]), number(node.translation[2])};
    }
    if (node.scale.size() == 3) {
      scale = {number(node.scale[0]), number(node.scale[1]), number(node.scale[2])};
    }
    if (node.rotation.size() == 4) {
      rotation = glm::quat(number(node.rotation[3]), number(node.rotation[0]), number(node.rotation[1]), number(node.rotation[2]));
      if (glm::dot(rotation, rotation) > 1e-12f) {
        rotation = glm::normalize(rotation);
      } else {
        rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
      }
    }
    return glm::translate(glm::mat4(1.0f), translation) * glm::mat4_cast(rotation) * glm::scale(glm::mat4(1.0f), scale);
  }

  void visit(int nodeIndex, glm::mat4 const &parent, int depth) {
    if (depth > MAX_NODE_DEPTH) {
      fail("the glTF nodes are nested too deeply (or loop)");
    }
    tinygltf::Node const &node = at(gltf.nodes, nodeIndex, "nodes");
    glm::mat4 const world = parent * nodeMatrix(node);
    if (node.mesh >= 0) {
      addMesh(at(gltf.meshes, node.mesh, "meshes"), world);
    }
    for (int child : node.children) {
      visit(child, world, depth + 1);
    }
  }

  // glTF's Y up (and -Z forward) to the game's Z up: (x, y, z) -> (x, -z, y), a turn of a quarter about X.
  static glm::vec3 toGame(glm::vec3 const &v) { return {v.x, -v.z, v.y}; }

  void grow(glm::vec3 const &p) {
    if (!boundsStarted) {
      model.boundsMin = model.boundsMax = p;
      boundsStarted = true;
    } else {
      model.boundsMin = glm::min(model.boundsMin, p);
      model.boundsMax = glm::max(model.boundsMax, p);
    }
  }

  void addMesh(tinygltf::Mesh const &mesh, glm::mat4 const &world) {
    glm::mat3 const linear(world);
    glm::mat3 const normalMatrix = std::abs(glm::determinant(linear)) > 1e-12f ? glm::inverseTranspose(linear) : glm::mat3(1.0f);
    bool const mirrored = glm::determinant(linear) < 0.0f;
    for (tinygltf::Primitive const &primitive : mesh.primitives) {
      int const mode = primitive.mode < 0 ? TINYGLTF_MODE_TRIANGLES : primitive.mode;
      if (mode != TINYGLTF_MODE_TRIANGLES && mode != TINYGLTF_MODE_TRIANGLE_STRIP && mode != TINYGLTF_MODE_TRIANGLE_FAN) {
        continue; // (points and lines)
      }
      auto positionAttribute = primitive.attributes.find("POSITION");
      if (positionAttribute == primitive.attributes.end()) {
        continue;
      }
      std::vector<float> const positions = readFloats(positionAttribute->second, 3);
      std::size_t const count = positions.size() / 3;
      auto normalAttribute = primitive.attributes.find("NORMAL");
      bool const hasNormals = normalAttribute != primitive.attributes.end();
      std::vector<float> normals;
      if (hasNormals) {
        normals = readFloats(normalAttribute->second, 3);
        if (normals.size() != positions.size()) {
          fail("a mesh has a different number of normals than positions");
        }
      }
      std::vector<float> uvs;
      if (auto uvAttribute = primitive.attributes.find("TEXCOORD_0"); uvAttribute != primitive.attributes.end()) {
        uvs = readFloats(uvAttribute->second, 2);
        if (uvs.size() / 2 != count) {
          fail("a mesh has a different number of texture coordinates than positions");
        }
      }

      std::vector<uint32_t> listed;
      if (primitive.indices >= 0) {
        listed = readIndices(primitive.indices);
      } else {
        listed.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
          listed[i] = static_cast<uint32_t>(i);
        }
      }
      for (uint32_t index : listed) {
        if (index >= count) {
          fail("a mesh has an index past its last vertex");
        }
      }
      std::vector<uint32_t> triangles;
      if (mode == TINYGLTF_MODE_TRIANGLES) {
        triangles = std::move(listed);
        triangles.resize(triangles.size() / 3 * 3);
      } else {
        for (std::size_t i = 0; i + 2 < listed.size(); ++i) {
          if (mode == TINYGLTF_MODE_TRIANGLE_STRIP) {
            bool const odd = (i & 1) != 0;
            triangles.insert(triangles.end(), {listed[odd ? i + 1 : i], listed[odd ? i : i + 1], listed[i + 2]});
          } else {
            triangles.insert(triangles.end(), {listed[0], listed[i + 1], listed[i + 2]});
          }
        }
      }
      if (triangles.empty()) {
        continue;
      }
      if (mirrored) {
        for (std::size_t i = 0; i < triangles.size(); i += 3) {
          std::swap(triangles[i + 1], triangles[i + 2]);
        }
      }

      uint32_t const material = materialIndex(primitive.material);
      std::vector<uint32_t> &out = indicesOfMaterial[material];
      auto convertedPosition = [&](uint32_t i) { return toGame(glm::vec3(world * glm::vec4(positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2], 1.0f))); };
      auto texCoord = [&](uint32_t i) { return uvs.empty() ? glm::vec2(0.0f) : glm::vec2(uvs[i * 2], uvs[i * 2 + 1]); };
      uint32_t const base = static_cast<uint32_t>(model.vertices.size());
      if (hasNormals) {
        for (uint32_t i = 0; i < count; ++i) {
          glm::vec3 normal = normalMatrix * glm::vec3(normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]);
          normal = glm::dot(normal, normal) > 1e-20f ? toGame(glm::normalize(normal)) : glm::vec3(0.0f, 0.0f, 1.0f);
          glm::vec3 const position = convertedPosition(i);
          grow(position);
          model.vertices.push_back({position, normal, texCoord(i)});
        }
        for (uint32_t index : triangles) {
          out.push_back(base + index);
        }
      } else {
        // No normals: every triangle is flat, and has vertices of its own.
        for (std::size_t t = 0; t < triangles.size(); t += 3) {
          std::array<glm::vec3, 3> corner = {convertedPosition(triangles[t]), convertedPosition(triangles[t + 1]), convertedPosition(triangles[t + 2])};
          glm::vec3 normal = glm::cross(corner[1] - corner[0], corner[2] - corner[0]);
          normal = glm::dot(normal, normal) > 1e-20f ? glm::normalize(normal) : glm::vec3(0.0f, 0.0f, 1.0f);
          for (std::size_t c = 0; c < 3; ++c) {
            grow(corner[c]);
            out.push_back(static_cast<uint32_t>(model.vertices.size()));
            model.vertices.push_back({corner[c], normal, texCoord(triangles[t + c])});
          }
        }
      }
    }
  }

  // The triangles of each material are one run of the index list.
  void finish() {
    for (std::size_t material = 0; material < indicesOfMaterial.size(); ++material) {
      std::vector<uint32_t> const &list = indicesOfMaterial[material];
      if (list.empty()) {
        continue;
      }
      model.primitives.push_back({static_cast<uint32_t>(model.indices.size()), static_cast<uint32_t>(list.size()), static_cast<uint32_t>(material)});
      model.indices.insert(model.indices.end(), list.begin(), list.end());
    }
    if (model.primitives.empty()) {
      fail("the glTF file has no triangles to draw");
    }
  }
};

} // namespace

ModelData loadGltf(std::filesystem::path const &file) {
  try {
    tinygltf::Model gltfModel;
    tinygltf::TinyGLTF loader;
    std::string err;
    std::string warn;

    // A .glb is binary and a .gltf is text (with its buffers and pictures beside it, or in it).
    std::string extension = file.extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    bool ok = false;
    if (extension == ".glb") {
      ok = loader.LoadBinaryFromFile(&gltfModel, &err, &warn, utf8(file));
    } else if (extension == ".gltf") {
      ok = loader.LoadASCIIFromFile(&gltfModel, &err, &warn, utf8(file));
    } else {
      fail("not a .glb or .gltf file");
    }
    if (!warn.empty()) {
      std::cerr << "glTF: " << file.filename().string() << ": " << warn << std::endl;
    }
    if (!ok) {
      fail(err.empty() ? "the glTF file could not be read" : err);
    }
    return Converter(gltfModel, file).convert();
  } catch (std::bad_alloc const &) {
    throw std::runtime_error(file.filename().string() + ": too big to load");
  } catch (std::runtime_error const &error) {
    throw std::runtime_error(file.filename().string() + ": " + error.what());
  }
}
