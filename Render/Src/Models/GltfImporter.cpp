#include "Models/GltfImporter.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <set>

#include "Logging/Log.hpp"
#include "Serialization/Base64.hpp"
#include "Serialization/Binary.hpp"
#include "Textures/Mips.hpp"
#include "Textures/TextureImporter.hpp"
#include "VFS/Path.hpp"
#include "tiny_gltf_v3.h"

namespace models {

namespace {

logging::Channel const channel{"render.models"};

template <class T> using Result = std::expected<T, std::string>;

/** The file extension that stands for a lossless reading of the integer attributes of `KHR_mesh_quantization`. */
constexpr std::string_view supportedExtension = "KHR_mesh_quantization";

std::string_view view(tg3_str text) noexcept { return text.data != nullptr ? std::string_view(text.data, text.len) : std::string_view(); }

bool inRange(std::int32_t index, std::size_t count) noexcept { return index >= 0 && static_cast<std::size_t>(index) < count; }

bool isFinite(double value) noexcept { return std::isfinite(value); }

// ---------------------------------------------------------------------------------------------------------------------------------
// Files the parser asks for: external buffers (and, for us, images) are dependencies of the import.
// ---------------------------------------------------------------------------------------------------------------------------------

struct FileReader {
  assets::ImportContext *context = nullptr;
  std::list<assets::Bytes> held;
  /** Why the last read failed, in words (tinygltf only says that it did). */
  std::string failure;
};

std::int32_t readFile(std::uint8_t **outData, std::uint64_t *outSize, char const *path, std::uint32_t pathLength, void *userData) {
  FileReader &reader = *static_cast<FileReader *>(userData);
  Result<std::string> const decoded = decodePercent(std::string_view(path, pathLength));
  if (!decoded) {
    reader.failure = decoded.error();
    return 0;
  }
  if (std::string_view const problem = vfs::pathProblem(*decoded); !problem.empty()) {
    reader.failure = std::format("\"{}\" is not a path: {}", *decoded, problem);
    return 0;
  }
  Result<assets::Bytes> bytes = reader.context->readDependency(*decoded);
  if (!bytes) {
    reader.failure = bytes.error();
    return 0;
  }
  if (bytes->size() > gltfMaxExternalFile) {
    reader.failure = std::format("{} is {} bytes, over the limit of {} for a file a model names", *decoded, bytes->size(), gltfMaxExternalFile);
    return 0;
  }
  reader.held.push_back(std::move(*bytes));
  *outData = reinterpret_cast<std::uint8_t *>(reader.held.back().data());
  *outSize = reader.held.back().size();
  return 1;
}

void freeFile(std::uint8_t *data, std::uint64_t /*size*/, void *userData) {
  FileReader &reader = *static_cast<FileReader *>(userData);
  auto const found = std::find_if(reader.held.begin(), reader.held.end(), [data](assets::Bytes const &held) {
    return reinterpret_cast<std::uint8_t const *>(held.data()) == data;
  });
  if (found != reader.held.end()) {
    reader.held.erase(found);
  }
}

struct ParsedModel {
  tg3_model model{};
  tg3_error_stack errors{};

  ParsedModel() { tg3_error_stack_init(&errors); }
  ParsedModel(ParsedModel const &) = delete;
  ParsedModel &operator=(ParsedModel const &) = delete;
  ~ParsedModel() {
    tg3_model_free(&model);
    tg3_error_stack_free(&errors);
  }
};

// ---------------------------------------------------------------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------------------------------------------------------------

/** Where the elements of an accessor lie, once every range has been checked. */
struct Located {
  std::uint8_t const *first = nullptr;
  std::size_t stride = 0;
  std::size_t count = 0;
  std::int32_t componentType = 0;
  bool normalized = false;
  std::size_t components = 0;
};

Result<Located> locate(tg3_model const &model, std::int32_t index, std::size_t wantedComponents, std::uint64_t maxCount, std::string_view what) {
  if (!inRange(index, model.accessors_count)) {
    return std::unexpected(std::format("{}: accessor {} does not exist", what, index));
  }
  tg3_accessor const &accessor = model.accessors[index];
  if (accessor.sparse.is_sparse != 0) {
    return std::unexpected(std::format("{}: accessor {} is sparse, which is not read", what, index));
  }
  std::int32_t const componentSize = tg3_component_size(accessor.component_type);
  if (componentSize <= 0 || accessor.component_type == TG3_COMPONENT_TYPE_DOUBLE) {
    return std::unexpected(std::format("{}: accessor {} has component type {}, which is not read", what, index, accessor.component_type));
  }
  bool const plain = accessor.type == TG3_TYPE_SCALAR || accessor.type == TG3_TYPE_VEC2 || accessor.type == TG3_TYPE_VEC3 || accessor.type == TG3_TYPE_VEC4;
  std::int32_t const components = tg3_num_components(accessor.type);
  if (!plain || components <= 0 || static_cast<std::size_t>(components) != wantedComponents) {
    return std::unexpected(std::format("{}: accessor {} does not hold {} numbers in each element", what, index, wantedComponents));
  }
  if (accessor.count == 0 || accessor.count > maxCount) {
    return std::unexpected(std::format("{}: accessor {} has {} elements, and the limit is {}", what, index, accessor.count, maxCount));
  }
  if (!inRange(accessor.buffer_view, model.buffer_views_count)) {
    return std::unexpected(std::format("{}: accessor {} has no buffer view", what, index));
  }
  tg3_buffer_view const &bufferView = model.buffer_views[accessor.buffer_view];
  if (!inRange(bufferView.buffer, model.buffers_count)) {
    return std::unexpected(std::format("{}: buffer view {} names no buffer", what, accessor.buffer_view));
  }
  tg3_buffer const &buffer = model.buffers[bufferView.buffer];
  std::uint64_t const available = buffer.data.data != nullptr ? buffer.data.count : 0;
  if (bufferView.byte_offset > available || bufferView.byte_length > available - bufferView.byte_offset) {
    return std::unexpected(std::format("{}: buffer view {} reaches past the end of buffer {} ({} bytes at {} of {})", what, accessor.buffer_view,
                                       bufferView.buffer, bufferView.byte_length, bufferView.byte_offset, available));
  }
  std::uint64_t const elementSize = static_cast<std::uint64_t>(components) * static_cast<std::uint64_t>(componentSize);
  std::uint64_t const stride = bufferView.byte_stride != 0 ? bufferView.byte_stride : elementSize;
  if (stride < elementSize) {
    return std::unexpected(std::format("{}: buffer view {} has a stride of {}, less than the {} bytes of an element", what, accessor.buffer_view, stride,
                                       elementSize));
  }
  // `count` is at most 2^26 and `stride` less than 2^32, so the product cannot wrap.
  std::uint64_t const span = (accessor.count - 1) * stride + elementSize;
  if (accessor.byte_offset > bufferView.byte_length || span > bufferView.byte_length - accessor.byte_offset) {
    return std::unexpected(std::format("{}: accessor {} reaches past the end of buffer view {} ({} bytes at {} of {})", what, index, accessor.buffer_view,
                                       span, accessor.byte_offset, bufferView.byte_length));
  }
  Located located;
  located.first = buffer.data.data + bufferView.byte_offset + accessor.byte_offset;
  located.stride = static_cast<std::size_t>(stride);
  located.count = static_cast<std::size_t>(accessor.count);
  located.componentType = accessor.component_type;
  located.normalized = accessor.normalized != 0;
  located.components = wantedComponents;
  return located;
}

template <class T> T load(std::uint8_t const *bytes) noexcept {
  T value;
  std::memcpy(&value, bytes, sizeof(T));
  return value;
}

/** One component as a float: a normalized integer as the specification's formulas give it, any other integer as its value. */
float component(std::int32_t type, bool normalized, std::uint8_t const *bytes) noexcept {
  switch (type) {
  case TG3_COMPONENT_TYPE_BYTE: {
    float const value = static_cast<float>(load<std::int8_t>(bytes));
    return normalized ? std::max(value / 127.0f, -1.0f) : value;
  }
  case TG3_COMPONENT_TYPE_UNSIGNED_BYTE: {
    float const value = static_cast<float>(load<std::uint8_t>(bytes));
    return normalized ? value / 255.0f : value;
  }
  case TG3_COMPONENT_TYPE_SHORT: {
    float const value = static_cast<float>(load<std::int16_t>(bytes));
    return normalized ? std::max(value / 32767.0f, -1.0f) : value;
  }
  case TG3_COMPONENT_TYPE_UNSIGNED_SHORT: {
    float const value = static_cast<float>(load<std::uint16_t>(bytes));
    return normalized ? value / 65535.0f : value;
  }
  case TG3_COMPONENT_TYPE_INT:
    return static_cast<float>(load<std::int32_t>(bytes));
  case TG3_COMPONENT_TYPE_UNSIGNED_INT:
    return static_cast<float>(load<std::uint32_t>(bytes));
  default:
    return load<float>(bytes);
  }
}

/** The elements as floats, `components` numbers each, or the first one that is not finite. */
Result<std::vector<float>> readFloats(Located const &located, std::string_view what) {
  std::size_t const size = tg3_component_size(located.componentType);
  std::vector<float> out(located.count * located.components);
  for (std::size_t e = 0; e < located.count; ++e) {
    for (std::size_t c = 0; c < located.components; ++c) {
      float const value = component(located.componentType, located.normalized, located.first + e * located.stride + c * size);
      if (!std::isfinite(value)) {
        return std::unexpected(std::format("{}: element {} is not a finite number", what, e));
      }
      out[e * located.components + c] = value;
    }
  }
  return out;
}

Result<std::vector<std::uint32_t>> readIndices(tg3_model const &model, std::int32_t index) {
  Result<Located> const located = locate(model, index, 1, maxPrimitiveVertices * 8, "indices");
  if (!located) {
    return std::unexpected(located.error());
  }
  if (located->componentType != TG3_COMPONENT_TYPE_UNSIGNED_BYTE && located->componentType != TG3_COMPONENT_TYPE_UNSIGNED_SHORT &&
      located->componentType != TG3_COMPONENT_TYPE_UNSIGNED_INT) {
    return std::unexpected(std::format("indices: accessor {} has component type {}, and an index is an unsigned byte, short or int", index,
                                       located->componentType));
  }
  std::size_t const size = tg3_component_size(located->componentType);
  std::vector<std::uint32_t> out(located->count);
  for (std::size_t i = 0; i < located->count; ++i) {
    std::uint8_t const *const at = located->first + i * located->stride;
    out[i] = size == 1 ? load<std::uint8_t>(at) : size == 2 ? load<std::uint16_t>(at) : load<std::uint32_t>(at);
  }
  return out;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// Transforms
// ---------------------------------------------------------------------------------------------------------------------------------

/** A unit quaternion `[x, y, z, w]` from (x, y, z, w) numbers of any length, or nothing when the length is 0 or not finite. */
std::optional<glm::quat> normalizedRotation(double x, double y, double z, double w) noexcept {
  double const length = std::sqrt(x * x + y * y + z * z + w * w);
  if (!isFinite(length) || length < 1e-12) {
    return std::nullopt;
  }
  return glm::quat(static_cast<float>(w / length), static_cast<float>(x / length), static_cast<float>(y / length), static_cast<float>(z / length));
}

/** The quaternion of a rotation matrix whose entries are `r[row][column]`. */
std::optional<glm::quat> rotationFromMatrix(double const (&r)[3][3]) noexcept {
  double x = 0;
  double y = 0;
  double z = 0;
  double w = 0;
  double const trace = r[0][0] + r[1][1] + r[2][2];
  if (trace > 0) {
    double const s = std::sqrt(trace + 1.0) * 2.0;
    w = 0.25 * s;
    x = (r[2][1] - r[1][2]) / s;
    y = (r[0][2] - r[2][0]) / s;
    z = (r[1][0] - r[0][1]) / s;
  } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
    double const s = std::sqrt(1.0 + r[0][0] - r[1][1] - r[2][2]) * 2.0;
    w = (r[2][1] - r[1][2]) / s;
    x = 0.25 * s;
    y = (r[0][1] + r[1][0]) / s;
    z = (r[0][2] + r[2][0]) / s;
  } else if (r[1][1] > r[2][2]) {
    double const s = std::sqrt(1.0 + r[1][1] - r[0][0] - r[2][2]) * 2.0;
    w = (r[0][2] - r[2][0]) / s;
    x = (r[0][1] + r[1][0]) / s;
    y = 0.25 * s;
    z = (r[1][2] + r[2][1]) / s;
  } else {
    double const s = std::sqrt(1.0 + r[2][2] - r[0][0] - r[1][1]) * 2.0;
    w = (r[1][0] - r[0][1]) / s;
    x = (r[0][2] + r[2][0]) / s;
    y = (r[1][2] + r[2][1]) / s;
    z = 0.25 * s;
  }
  return normalizedRotation(x, y, z, w);
}

/** The node's transform as a translation, rotation and scale (a matrix is taken apart), or why it cannot be. */
Result<ModelNode> nodeTransform(tg3_node const &source, std::size_t index) {
  ModelNode node;
  node.name = std::string(view(source.name));
  if (source.has_matrix != 0) {
    double const *const m = source.matrix;
    for (int i = 0; i < 16; ++i) {
      if (!isFinite(m[i])) {
        return std::unexpected(std::format("node {}: the matrix has a number that is not finite", index));
      }
    }
    if (std::fabs(m[3]) > 1e-6 || std::fabs(m[7]) > 1e-6 || std::fabs(m[11]) > 1e-6 || std::fabs(m[15] - 1.0) > 1e-6) {
      return std::unexpected(std::format("node {}: the matrix is not an affine transform (its last row is not 0, 0, 0, 1)", index));
    }
    double scale[3];
    for (int column = 0; column < 3; ++column) {
      scale[column] = std::sqrt(m[column * 4] * m[column * 4] + m[column * 4 + 1] * m[column * 4 + 1] + m[column * 4 + 2] * m[column * 4 + 2]);
      if (!(scale[column] > 1e-12)) {
        return std::unexpected(std::format("node {}: the matrix has a scale of 0 and cannot be inverted", index));
      }
    }
    // A mirrored matrix has a negative determinant: the sign goes to the x scale, as the specification's decomposition does.
    double const determinant = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
    if (determinant < 0) {
      scale[0] = -scale[0];
    }
    double r[3][3];
    for (int column = 0; column < 3; ++column) {
      for (int row = 0; row < 3; ++row) {
        r[row][column] = m[column * 4 + row] / scale[column];
      }
    }
    std::optional<glm::quat> const rotation = rotationFromMatrix(r);
    if (!rotation) {
      return std::unexpected(std::format("node {}: the matrix has no rotation that can be read", index));
    }
    node.translation = glm::vec3(static_cast<float>(m[12]), static_cast<float>(m[13]), static_cast<float>(m[14]));
    node.rotation = *rotation;
    node.scale = glm::vec3(static_cast<float>(scale[0]), static_cast<float>(scale[1]), static_cast<float>(scale[2]));
  } else {
    for (int i = 0; i < 3; ++i) {
      if (!isFinite(source.translation[i]) || !isFinite(source.scale[i])) {
        return std::unexpected(std::format("node {}: the translation or the scale is not finite", index));
      }
    }
    std::optional<glm::quat> const rotation = normalizedRotation(source.rotation[0], source.rotation[1], source.rotation[2], source.rotation[3]);
    if (!rotation) {
      return std::unexpected(std::format("node {}: the rotation is not a quaternion that can be normalized", index));
    }
    node.translation = glm::vec3(static_cast<float>(source.translation[0]), static_cast<float>(source.translation[1]),
                                 static_cast<float>(source.translation[2]));
    node.rotation = *rotation;
    node.scale = glm::vec3(static_cast<float>(source.scale[0]), static_cast<float>(source.scale[1]), static_cast<float>(source.scale[2]));
  }
  if (!std::isfinite(node.translation.x) || !std::isfinite(node.translation.y) || !std::isfinite(node.translation.z) || !std::isfinite(node.scale.x) ||
      !std::isfinite(node.scale.y) || !std::isfinite(node.scale.z)) {
    return std::unexpected(std::format("node {}: the transform is too large to be a float", index));
  }
  return node;
}

// ---------------------------------------------------------------------------------------------------------------------------------
// The cooker: one per import
// ---------------------------------------------------------------------------------------------------------------------------------

/** What was left out, counted for one warning at the end. */
struct LeftOut {
  std::size_t skinnedNodes = 0;
  std::size_t morphPrimitives = 0;
  std::size_t primitivesWithoutTriangles = 0;
  std::size_t texturesOnOtherCoordinates = 0;
  std::size_t texturesWithoutImage = 0;
  std::size_t nodesOutsideTheScene = 0;
  std::set<std::string, std::less<>> attributes;
};

class Cooker {
public:
  Cooker(assets::ImportContext &context, tg3_model const &model) : context_(context), gltf_(model) {
    meshes_.assign(model.meshes_count, -1);
    materials_.assign(model.materials_count, -2);
  }

  Result<ModelBinary> run() {
    if (std::expected<void, std::string> const walked = walkScene(); !walked) {
      return std::unexpected(walked.error());
    }
    ModelBinary out = std::move(out_);
    if (std::expected<void, std::string> const valid = validate(out); !valid) {
      return std::unexpected(valid.error());
    }
    reportLeftOut();
    return out;
  }

private:
  std::expected<void, std::string> walkScene() {
    std::vector<std::int32_t> roots;
    if (gltf_.scenes_count > 0) {
      std::int32_t const scene = inRange(gltf_.default_scene, gltf_.scenes_count) ? gltf_.default_scene : 0;
      tg3_scene const &chosen = gltf_.scenes[scene];
      roots.assign(chosen.nodes, chosen.nodes + chosen.nodes_count);
    } else {
      std::vector<bool> hasParent(gltf_.nodes_count, false);
      for (std::uint32_t n = 0; n < gltf_.nodes_count; ++n) {
        for (std::uint32_t c = 0; c < gltf_.nodes[n].children_count; ++c) {
          if (inRange(gltf_.nodes[n].children[c], gltf_.nodes_count)) {
            hasParent[static_cast<std::size_t>(gltf_.nodes[n].children[c])] = true;
          }
        }
      }
      for (std::uint32_t n = 0; n < gltf_.nodes_count; ++n) {
        if (!hasParent[n]) {
          roots.push_back(static_cast<std::int32_t>(n));
        }
      }
    }
    if (roots.empty()) {
      return std::unexpected("the scene has no nodes");
    }

    struct Pending {
      std::int32_t node;
      std::int32_t parent;
    };
    std::vector<Pending> stack;
    for (auto it = roots.rbegin(); it != roots.rend(); ++it) {
      stack.push_back({*it, -1});
    }
    std::vector<bool> visited(gltf_.nodes_count, false);
    while (!stack.empty()) {
      Pending const pending = stack.back();
      stack.pop_back();
      if (!inRange(pending.node, gltf_.nodes_count)) {
        return std::unexpected(std::format("a scene or node names node {}, which does not exist", pending.node));
      }
      if (visited[static_cast<std::size_t>(pending.node)]) {
        return std::unexpected(std::format("node {} is reached twice (it has two parents, or the nodes form a cycle)", pending.node));
      }
      visited[static_cast<std::size_t>(pending.node)] = true;
      if (out_.nodes.size() >= maxNodes) {
        return std::unexpected(std::format("the scene has more than {} nodes", maxNodes));
      }
      tg3_node const &source = gltf_.nodes[pending.node];
      Result<ModelNode> node = nodeTransform(source, static_cast<std::size_t>(pending.node));
      if (!node) {
        return std::unexpected(node.error());
      }
      node->parent = pending.parent;
      if (source.skin >= 0) {
        ++left_.skinnedNodes;
      }
      if (source.mesh >= 0) {
        Result<std::int32_t> const mesh = useMesh(source.mesh);
        if (!mesh) {
          return std::unexpected(mesh.error());
        }
        node->mesh = *mesh;
      }
      std::int32_t const self = static_cast<std::int32_t>(out_.nodes.size());
      out_.nodes.push_back(std::move(*node));
      for (std::uint32_t c = source.children_count; c > 0; --c) {
        stack.push_back({source.children[c - 1], self});
      }
    }
    left_.nodesOutsideTheScene = gltf_.nodes_count - static_cast<std::size_t>(std::count(visited.begin(), visited.end(), true));
    return {};
  }

  Result<std::int32_t> useMesh(std::int32_t index) {
    if (!inRange(index, gltf_.meshes_count)) {
      return std::unexpected(std::format("a node names mesh {}, which does not exist", index));
    }
    std::int32_t &slot = meshes_[static_cast<std::size_t>(index)];
    if (slot >= 0) {
      return slot;
    }
    tg3_mesh const &source = gltf_.meshes[index];
    ModelMesh mesh;
    mesh.name = std::string(view(source.name));
    for (std::uint32_t p = 0; p < source.primitives_count; ++p) {
      Result<std::optional<ModelPrimitive>> primitive = cookPrimitive(source.primitives[p]);
      if (!primitive) {
        return std::unexpected(std::format("mesh {} primitive {}: {}", index, p, primitive.error()));
      }
      if (*primitive) {
        mesh.primitives.push_back(std::move(**primitive));
      }
    }
    slot = static_cast<std::int32_t>(out_.meshes.size());
    out_.meshes.push_back(std::move(mesh));
    return slot;
  }

  static tg3_str_int_pair const *findAttribute(tg3_primitive const &primitive, std::string_view name) noexcept {
    for (std::uint32_t a = 0; a < primitive.attributes_count; ++a) {
      if (view(primitive.attributes[a].key) == name) {
        return &primitive.attributes[a];
      }
    }
    return nullptr;
  }

  Result<std::optional<ModelPrimitive>> cookPrimitive(tg3_primitive const &source) {
    std::int32_t const mode = source.mode < 0 ? TG3_MODE_TRIANGLES : source.mode;
    if (mode != TG3_MODE_TRIANGLES && mode != TG3_MODE_TRIANGLE_STRIP && mode != TG3_MODE_TRIANGLE_FAN) {
      ++left_.primitivesWithoutTriangles;
      return std::optional<ModelPrimitive>{};
    }
    if (source.targets_count > 0) {
      ++left_.morphPrimitives;
    }
    for (std::uint32_t a = 0; a < source.attributes_count; ++a) {
      std::string_view const name = view(source.attributes[a].key);
      if (name != "POSITION" && name != "NORMAL" && name != "TEXCOORD_0") {
        left_.attributes.insert(std::string(name));
      }
    }
    tg3_str_int_pair const *const positionAttribute = findAttribute(source, "POSITION");
    if (positionAttribute == nullptr) {
      return std::unexpected("it has no POSITION attribute");
    }
    Result<Located> const positionAt = locate(gltf_, positionAttribute->value, 3, maxPrimitiveVertices, "POSITION");
    if (!positionAt) {
      return std::unexpected(positionAt.error());
    }
    std::size_t const vertexCount = positionAt->count;
    if (payload_ + vertexCount * vertexBytes > maxCookedBytes) {
      return std::unexpected(std::format("the model is over the limit of {} bytes of vertices, indices and images", maxCookedBytes));
    }
    Result<std::vector<float>> positions = readFloats(*positionAt, "POSITION");
    if (!positions) {
      return std::unexpected(positions.error());
    }

    std::vector<float> normals;
    if (tg3_str_int_pair const *const attribute = findAttribute(source, "NORMAL"); attribute != nullptr) {
      Result<Located> const at = locate(gltf_, attribute->value, 3, maxPrimitiveVertices, "NORMAL");
      if (!at) {
        return std::unexpected(at.error());
      }
      if (at->count != vertexCount) {
        return std::unexpected(std::format("NORMAL has {} elements and POSITION has {}", at->count, vertexCount));
      }
      Result<std::vector<float>> read = readFloats(*at, "NORMAL");
      if (!read) {
        return std::unexpected(read.error());
      }
      normals = std::move(*read);
    }
    std::vector<float> texcoords;
    if (tg3_str_int_pair const *const attribute = findAttribute(source, "TEXCOORD_0"); attribute != nullptr) {
      Result<Located> const at = locate(gltf_, attribute->value, 2, maxPrimitiveVertices, "TEXCOORD_0");
      if (!at) {
        return std::unexpected(at.error());
      }
      if (at->count != vertexCount) {
        return std::unexpected(std::format("TEXCOORD_0 has {} elements and POSITION has {}", at->count, vertexCount));
      }
      Result<std::vector<float>> read = readFloats(*at, "TEXCOORD_0");
      if (!read) {
        return std::unexpected(read.error());
      }
      texcoords = std::move(*read);
    }

    std::vector<std::uint32_t> sequence;
    if (source.indices >= 0) {
      Result<std::vector<std::uint32_t>> read = readIndices(gltf_, source.indices);
      if (!read) {
        return std::unexpected(read.error());
      }
      sequence = std::move(*read);
    } else {
      sequence.resize(vertexCount);
      for (std::size_t i = 0; i < vertexCount; ++i) {
        sequence[i] = static_cast<std::uint32_t>(i);
      }
    }
    for (std::size_t i = 0; i < sequence.size(); ++i) {
      if (sequence[i] >= vertexCount) {
        return std::unexpected(std::format("index {} is {}, and there are {} vertices", i, sequence[i], vertexCount));
      }
    }
    Result<std::vector<std::uint32_t>> triangles = triangulate(mode, sequence);
    if (!triangles) {
      return std::unexpected(triangles.error());
    }
    if (payload_ + vertexCount * vertexBytes + triangles->size() * indexBytes > maxCookedBytes) {
      return std::unexpected(std::format("the model is over the limit of {} bytes of vertices, indices and images", maxCookedBytes));
    }

    if (normals.empty()) {
      return flatShaded(source, *positions, texcoords, *triangles);
    }
    return pack(source, *positions, normals, texcoords, *triangles);
  }

  /** The indices of the triangles a strip or a fan stands for (a list is itself); the winding of a strip alternates back. */
  static Result<std::vector<std::uint32_t>> triangulate(std::int32_t mode, std::vector<std::uint32_t> const &in) {
    if (mode == TG3_MODE_TRIANGLES) {
      if (in.size() < 3 || in.size() % 3 != 0) {
        return std::unexpected(std::format("a triangle list has a multiple of 3 indices, this has {}", in.size()));
      }
      return in;
    }
    if (in.size() < 3) {
      return std::unexpected(std::format("a strip or a fan needs 3 indices, this has {}", in.size()));
    }
    std::vector<std::uint32_t> out;
    out.reserve((in.size() - 2) * 3);
    for (std::size_t i = 0; i + 2 < in.size(); ++i) {
      if (mode == TG3_MODE_TRIANGLE_STRIP) {
        bool const even = i % 2 == 0;
        out.push_back(even ? in[i] : in[i + 1]);
        out.push_back(even ? in[i + 1] : in[i]);
        out.push_back(in[i + 2]);
      } else {
        out.push_back(in[0]);
        out.push_back(in[i + 1]);
        out.push_back(in[i + 2]);
      }
    }
    return out;
  }

  /**
   * A primitive with no normals is shaded flat, as the specification says: a vertex for each corner of each triangle, with the normal
   * of its face (made in `double`, in the order of the triangles, so every machine gives the same bits).
   */
  Result<std::optional<ModelPrimitive>> flatShaded(tg3_primitive const &source, std::vector<float> const &positions, std::vector<float> const &texcoords,
                                                   std::vector<std::uint32_t> const &triangles) {
    std::vector<float> flatPositions(triangles.size() * 3);
    std::vector<float> flatNormals(triangles.size() * 3);
    std::vector<float> flatTexcoords(texcoords.empty() ? 0 : triangles.size() * 2);
    std::vector<std::uint32_t> sequence(triangles.size());
    for (std::size_t t = 0; t + 2 < triangles.size(); t += 3) {
      double p[3][3];
      for (int corner = 0; corner < 3; ++corner) {
        std::size_t const vertex = triangles[t + static_cast<std::size_t>(corner)];
        for (int axis = 0; axis < 3; ++axis) {
          p[corner][axis] = positions[vertex * 3 + static_cast<std::size_t>(axis)];
        }
      }
      double const e1[3] = {p[1][0] - p[0][0], p[1][1] - p[0][1], p[1][2] - p[0][2]};
      double const e2[3] = {p[2][0] - p[0][0], p[2][1] - p[0][1], p[2][2] - p[0][2]};
      double n[3] = {e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0]};
      double const length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
      if (isFinite(length) && length > 0) {
        n[0] /= length;
        n[1] /= length;
        n[2] /= length;
      } else {
        n[0] = 0;
        n[1] = 1;
        n[2] = 0;
      }
      for (std::size_t corner = 0; corner < 3; ++corner) {
        std::size_t const out = t + corner;
        std::size_t const vertex = triangles[out];
        for (std::size_t axis = 0; axis < 3; ++axis) {
          flatPositions[out * 3 + axis] = positions[vertex * 3 + axis];
          flatNormals[out * 3 + axis] = static_cast<float>(n[axis]);
        }
        if (!texcoords.empty()) {
          flatTexcoords[out * 2] = texcoords[vertex * 2];
          flatTexcoords[out * 2 + 1] = texcoords[vertex * 2 + 1];
        }
        sequence[out] = static_cast<std::uint32_t>(out);
      }
    }
    return pack(source, flatPositions, flatNormals, flatTexcoords, sequence);
  }

  Result<std::optional<ModelPrimitive>> pack(tg3_primitive const &source, std::vector<float> const &positions, std::vector<float> const &normals,
                                             std::vector<float> const &texcoords, std::vector<std::uint32_t> const &indices) {
    ModelPrimitive primitive;
    Result<std::int32_t> const material = useMaterial(source.material);
    if (!material) {
      return std::unexpected(material.error());
    }
    primitive.material = *material;
    primitive.vertexCount = static_cast<std::uint32_t>(positions.size() / 3);
    primitive.indexCount = static_cast<std::uint32_t>(indices.size());
    primitive.vertices.resize(std::size_t{primitive.vertexCount} * vertexBytes);
    primitive.indices.resize(indices.size() * indexBytes);
    glm::vec3 low(std::numeric_limits<float>::max());
    glm::vec3 high(std::numeric_limits<float>::lowest());
    for (std::size_t v = 0; v < primitive.vertexCount; ++v) {
      ModelVertex vertex{};
      for (std::size_t axis = 0; axis < 3; ++axis) {
        vertex.position[axis] = positions[v * 3 + axis];
        vertex.normal[axis] = normals[v * 3 + axis];
        low[static_cast<int>(axis)] = std::min(low[static_cast<int>(axis)], vertex.position[axis]);
        high[static_cast<int>(axis)] = std::max(high[static_cast<int>(axis)], vertex.position[axis]);
      }
      if (!texcoords.empty()) {
        vertex.texcoord[0] = texcoords[v * 2];
        vertex.texcoord[1] = texcoords[v * 2 + 1];
      }
      std::memcpy(primitive.vertices.data() + v * vertexBytes, &vertex, vertexBytes);
    }
    std::memcpy(primitive.indices.data(), indices.data(), indices.size() * indexBytes);
    primitive.boundsMin = low;
    primitive.boundsMax = high;
    payload_ += primitive.vertices.size() + primitive.indices.size();
    return std::optional<ModelPrimitive>{std::move(primitive)};
  }

  // -------------------------------------------------------------------------------------------------------------------------------
  // Materials and images
  // -------------------------------------------------------------------------------------------------------------------------------

  Result<std::int32_t> useMaterial(std::int32_t index) {
    if (index < 0) {
      return -1;
    }
    if (!inRange(index, gltf_.materials_count)) {
      return std::unexpected(std::format("it names material {}, which does not exist", index));
    }
    std::int32_t &slot = materials_[static_cast<std::size_t>(index)];
    if (slot >= -1) {
      return slot;
    }
    Result<ModelMaterial> material = cookMaterial(gltf_.materials[index], static_cast<std::size_t>(index));
    if (!material) {
      return std::unexpected(material.error());
    }
    slot = static_cast<std::int32_t>(out_.materials.size());
    out_.materials.push_back(std::move(*material));
    return slot;
  }

  static Result<float> factor(double value, std::size_t material, char const *what) {
    if (!isFinite(value) || std::fabs(value) > static_cast<double>(std::numeric_limits<float>::max())) {
      return std::unexpected(std::format("material {}: {} is not a number a float can hold", material, what));
    }
    return static_cast<float>(value);
  }

  Result<ModelMaterial> cookMaterial(tg3_material const &source, std::size_t index) {
    ModelMaterial material;
    material.name = std::string(view(source.name));
    tg3_pbr_metallic_roughness const &pbr = source.pbr_metallic_roughness;
    for (int c = 0; c < 4; ++c) {
      Result<float> const value = factor(pbr.base_color_factor[c], index, "the base colour");
      if (!value) {
        return std::unexpected(value.error());
      }
      material.baseColor[c] = *value;
    }
    for (int c = 0; c < 3; ++c) {
      Result<float> const value = factor(source.emissive_factor[c], index, "the emissive factor");
      if (!value) {
        return std::unexpected(value.error());
      }
      material.emissive[c] = *value;
    }
    struct Scalar {
      double value;
      float *to;
      char const *what;
    };
    for (Scalar const &scalar : {Scalar{pbr.metallic_factor, &material.metallic, "the metallic factor"}, Scalar{pbr.roughness_factor, &material.roughness, "the roughness factor"},
                                 Scalar{source.normal_texture.scale, &material.normalScale, "the normal scale"},
                                 Scalar{source.occlusion_texture.strength, &material.occlusionStrength, "the occlusion strength"},
                                 Scalar{source.alpha_cutoff, &material.alphaCutoff, "the alpha cutoff"}}) {
      Result<float> const value = factor(scalar.value, index, scalar.what);
      if (!value) {
        return std::unexpected(value.error());
      }
      *scalar.to = *value;
    }
    std::string_view const mode = view(source.alpha_mode);
    if (mode.empty() || mode == "OPAQUE") {
      material.alphaMode = AlphaMode::Opaque;
    } else if (mode == "MASK") {
      material.alphaMode = AlphaMode::Mask;
    } else if (mode == "BLEND") {
      material.alphaMode = AlphaMode::Blend;
    } else {
      return std::unexpected(std::format("material {}: the alpha mode \"{}\" is none of OPAQUE, MASK and BLEND", index, mode));
    }
    material.doubleSided = source.double_sided != 0;

    struct Use {
      std::int32_t texture;
      std::int32_t texCoord;
      bool srgb;
      ModelTexture *to;
      char const *what;
    };
    for (Use const &use : {Use{pbr.base_color_texture.index, pbr.base_color_texture.tex_coord, true, &material.baseColorTexture, "base colour"},
                           Use{pbr.metallic_roughness_texture.index, pbr.metallic_roughness_texture.tex_coord, false, &material.metallicRoughnessTexture, "metallic-roughness"},
                           Use{source.normal_texture.index, source.normal_texture.tex_coord, false, &material.normalTexture, "normal"},
                           Use{source.occlusion_texture.index, source.occlusion_texture.tex_coord, false, &material.occlusionTexture, "occlusion"},
                           Use{source.emissive_texture.index, source.emissive_texture.tex_coord, true, &material.emissiveTexture, "emissive"}}) {
      if (use.texture < 0) {
        continue;
      }
      if (use.texCoord != 0) {
        ++left_.texturesOnOtherCoordinates;
        continue;
      }
      Result<std::optional<ModelTexture>> texture = useTexture(use.texture, use.srgb, index, use.what);
      if (!texture) {
        return std::unexpected(texture.error());
      }
      if (*texture) {
        *use.to = **texture;
      }
    }
    return material;
  }

  static Wrap wrapOf(std::int32_t mode) noexcept {
    return mode == TG3_TEXTURE_WRAP_CLAMP_TO_EDGE ? Wrap::Clamp : mode == TG3_TEXTURE_WRAP_MIRRORED_REPEAT ? Wrap::Mirror : Wrap::Repeat;
  }

  Result<std::optional<ModelTexture>> useTexture(std::int32_t textureIndex, bool srgb, std::size_t material, char const *what) {
    if (!inRange(textureIndex, gltf_.textures_count)) {
      return std::unexpected(std::format("material {}: the {} texture names texture {}, which does not exist", material, what, textureIndex));
    }
    tg3_texture const &texture = gltf_.textures[textureIndex];
    if (texture.source < 0) {
      ++left_.texturesWithoutImage;
      return std::optional<ModelTexture>{};
    }
    if (!inRange(texture.source, gltf_.images_count)) {
      return std::unexpected(std::format("material {}: texture {} names image {}, which does not exist", material, textureIndex, texture.source));
    }
    Result<std::int32_t> const image = useImage(texture.source, srgb);
    if (!image) {
      return std::unexpected(std::format("material {}: {}", material, image.error()));
    }
    ModelTexture out;
    out.image = *image;
    if (inRange(texture.sampler, gltf_.samplers_count)) {
      tg3_sampler const &sampler = gltf_.samplers[texture.sampler];
      out.wrapU = wrapOf(sampler.wrap_s);
      out.wrapV = wrapOf(sampler.wrap_t);
      out.nearest = sampler.mag_filter == TG3_TEXTURE_FILTER_NEAREST;
    }
    return std::optional<ModelTexture>{out};
  }

  /** The image cooked for this use (an image used as colour and as data is cooked twice, once with the curve and once without). */
  Result<std::int32_t> useImage(std::int32_t imageIndex, bool srgb) {
    auto const key = std::make_pair(imageIndex, srgb);
    if (auto const found = images_.find(key); found != images_.end()) {
      return found->second;
    }
    if (out_.images.size() >= maxImages) {
      return std::unexpected(std::format("the model has more than {} images", maxImages));
    }
    tg3_image const &source = gltf_.images[imageIndex];
    std::string const label = view(source.name).empty() ? std::format("image {}", imageIndex) : std::format("image {} ({})", imageIndex, view(source.name));
    Result<textures::Rgba8> decoded = decodeSource(source, label);
    if (!decoded) {
      return std::unexpected(decoded.error());
    }
    textures::TextureSettings settings;
    settings.srgb = srgb;
    settings.mips = true;
    settings.filter = textures::TextureFilter::Linear;
    std::uint64_t const bytes = textures::chainBytes(decoded->width, decoded->height, 1, textures::fullMipCount(decoded->width, decoded->height));
    if (payload_ + bytes > maxCookedBytes) {
      return std::unexpected(std::format("{}: the model is over the limit of {} bytes of vertices, indices and images", label, maxCookedBytes));
    }
    ModelImage image;
    image.name = std::string(view(source.name));
    image.texture = textures::cookTexture(std::span<textures::Rgba8 const>(&*decoded, 1), textures::TextureKind::Image2D, settings);
    payload_ += image.texture.bytes.size();
    std::int32_t const slot = static_cast<std::int32_t>(out_.images.size());
    out_.images.push_back(std::move(image));
    images_.emplace(key, slot);
    return slot;
  }

  /** The picture an image names: a slice of a buffer, a data URI, or a file read as a dependency; decoded by `stb_image`. */
  Result<textures::Rgba8> decodeSource(tg3_image const &image, std::string const &label) {
    if (image.buffer_view >= 0) {
      if (!inRange(image.buffer_view, gltf_.buffer_views_count)) {
        return std::unexpected(std::format("{}: buffer view {} does not exist", label, image.buffer_view));
      }
      tg3_buffer_view const &bufferView = gltf_.buffer_views[image.buffer_view];
      if (!inRange(bufferView.buffer, gltf_.buffers_count)) {
        return std::unexpected(std::format("{}: buffer view {} names no buffer", label, image.buffer_view));
      }
      tg3_buffer const &buffer = gltf_.buffers[bufferView.buffer];
      std::uint64_t const available = buffer.data.data != nullptr ? buffer.data.count : 0;
      if (bufferView.byte_offset > available || bufferView.byte_length > available - bufferView.byte_offset) {
        return std::unexpected(std::format("{}: buffer view {} reaches past the end of its buffer", label, image.buffer_view));
      }
      return fromBytes(std::span<std::byte const>(reinterpret_cast<std::byte const *>(buffer.data.data + bufferView.byte_offset),
                                                  static_cast<std::size_t>(bufferView.byte_length)),
                       label);
    }
    std::string_view const uri = view(image.uri);
    if (uri.empty()) {
      return std::unexpected(std::format("{}: it has neither a buffer view nor a URI", label));
    }
    if (tg3_is_data_uri(uri.data(), static_cast<std::uint32_t>(uri.size())) != 0) {
      std::size_t const comma = uri.find(',');
      if (comma == std::string_view::npos || !uri.substr(0, comma).ends_with(";base64")) {
        return std::unexpected(std::format("{}: a data URI is read only when it is base64", label));
      }
      Result<std::vector<std::uint8_t>> bytes = serialization::decodeBase64(uri.substr(comma + 1));
      if (!bytes) {
        return std::unexpected(std::format("{}: the data URI is not base64 ({})", label, bytes.error()));
      }
      return fromBytes(std::span<std::byte const>(reinterpret_cast<std::byte const *>(bytes->data()), bytes->size()), label);
    }
    Result<std::string> decodedUri = decodePercent(uri);
    if (!decodedUri) {
      return std::unexpected(std::format("{}: {}", label, decodedUri.error()));
    }
    std::string const &path = context_.path();
    std::size_t const slash = path.rfind('/');
    std::string const full = slash == std::string::npos ? *decodedUri : path.substr(0, slash + 1) + *decodedUri;
    if (std::string_view const problem = vfs::pathProblem(full); !problem.empty()) {
      return std::unexpected(std::format("{}: \"{}\" is not a path inside the files ({})", label, full, problem));
    }
    Result<assets::Bytes> file = context_.readDependency(full);
    if (!file) {
      return std::unexpected(std::format("{}: {}", label, file.error()));
    }
    if (file->size() > gltfMaxExternalFile) {
      return std::unexpected(std::format("{}: {} is {} bytes, over the limit of {} for a file a model names", label, full, file->size(), gltfMaxExternalFile));
    }
    return fromBytes(std::span<std::byte const>(file->data(), file->size()), label);
  }

  /** The image is cooked with its whole chain (one layer), so that is the size checked from its header. */
  static Result<textures::Rgba8> fromBytes(std::span<std::byte const> bytes, std::string const &label) {
    return textures::decodeImage(bytes, label, textures::CookShape{1, true});
  }

  void reportLeftOut() const {
    std::string text;
    auto add = [&text](std::size_t count, char const *what) {
      if (count > 0) {
        text += std::format("{}{} {}", text.empty() ? "" : ", ", count, what);
      }
    };
    add(left_.skinnedNodes, "skinned nodes drawn without their skin");
    add(gltf_.animations_count, "animations");
    add(left_.morphPrimitives, "primitives with morph targets drawn without them");
    add(left_.primitivesWithoutTriangles, "primitives that are points or lines");
    add(left_.texturesOnOtherCoordinates, "textures on a texture coordinate set other than 0");
    add(left_.texturesWithoutImage, "textures without an image");
    add(left_.nodesOutsideTheScene, "nodes outside the scene");
    if (!left_.attributes.empty()) {
      std::string names;
      for (std::string const &name : left_.attributes) {
        names += (names.empty() ? "" : " ") + name;
      }
      text += std::format("{}the attributes {}", text.empty() ? "" : ", ", names);
    }
    if (!text.empty()) {
      logging::warning(channel, "{}: left out: {}", context_.path(), text);
    }
  }

  assets::ImportContext &context_;
  tg3_model const &gltf_;
  ModelBinary out_;
  LeftOut left_;
  std::uint64_t payload_ = 0;
  std::vector<std::int32_t> meshes_;
  /** -2 not cooked yet, otherwise the index in the cooked model. */
  std::vector<std::int32_t> materials_;
  std::map<std::pair<std::int32_t, bool>, std::int32_t> images_;
};

std::string describe(ParsedModel const &parsed, FileReader const &reader) {
  std::string text;
  std::uint32_t shown = 0;
  for (std::uint32_t e = 0; e < tg3_errors_count(&parsed.errors); ++e) {
    tg3_error_entry const *const entry = tg3_errors_get(&parsed.errors, e);
    if (entry == nullptr || entry->severity != TG3_SEVERITY_ERROR) {
      continue;
    }
    if (shown++ == 5) {
      text += "\n(more errors follow)";
      break;
    }
    text += (text.empty() ? "" : "\n") + std::string(entry->message != nullptr ? entry->message : "an error");
    if (entry->json_path != nullptr) {
      text += std::format(" (at {})", entry->json_path);
    }
  }
  if (!reader.failure.empty()) {
    text += (text.empty() ? "" : "\n") + reader.failure;
  }
  return text;
}

} // namespace

std::expected<std::string, std::string> decodePercent(std::string_view uri) {
  std::string out;
  out.reserve(uri.size());
  auto hex = [](char c) -> int {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
  };
  for (std::size_t i = 0; i < uri.size(); ++i) {
    char const c = uri[i];
    if (c == '\0') {
      return std::unexpected("a URI has a NUL in it");
    }
    if (c != '%') {
      out.push_back(c);
      continue;
    }
    if (i + 2 >= uri.size()) {
      return std::unexpected("a URI ends in the middle of a % escape");
    }
    int const first = hex(uri[i + 1]);
    int const second = hex(uri[i + 2]);
    if (first < 0 || second < 0) {
      return std::unexpected("a URI has a % that is not followed by two hexadecimal digits");
    }
    int const value = first * 16 + second;
    if (value == 0) {
      return std::unexpected("a URI has an escaped NUL in it");
    }
    out.push_back(static_cast<char>(value));
    i += 2;
  }
  return out;
}

std::expected<ModelBinary, std::string> cookModel(assets::ImportContext &context) {
  std::string const &path = context.path();
  std::size_t const slash = path.rfind('/');
  std::string const baseDirectory = slash == std::string::npos ? std::string() : path.substr(0, slash);

  FileReader reader;
  reader.context = &context;
  tg3_parse_options options;
  tg3_parse_options_init(&options);
  options.images_as_is = 1;
  options.validate_indices = 1;
  options.skip_extras_values = 1;
  options.memory.memory_budget = gltfMemoryBudget;
  options.memory.max_single_alloc = gltfMaxSingleAllocation;
  options.max_external_file_size = gltfMaxExternalFile;
  options.fs.read_file = readFile;
  options.fs.free_file = freeFile;
  options.fs.user_data = &reader;

  ParsedModel parsed;
  std::span<std::byte const> const source = context.source();
  tg3_error_code const code = tg3_parse_auto(&parsed.model, &parsed.errors, reinterpret_cast<std::uint8_t const *>(source.data()), source.size(),
                                             baseDirectory.data(), static_cast<std::uint32_t>(baseDirectory.size()), &options);
  for (std::uint32_t e = 0; e < tg3_errors_count(&parsed.errors); ++e) {
    tg3_error_entry const *const entry = tg3_errors_get(&parsed.errors, e);
    if (entry != nullptr && entry->severity == TG3_SEVERITY_WARNING && e < 10) {
      logging::warning(channel, "{}: {}", path, entry->message != nullptr ? entry->message : "a warning");
    }
  }
  if (code != TG3_OK || tg3_errors_has_error(&parsed.errors) != 0) {
    std::string const why = describe(parsed, reader);
    return std::unexpected(why.empty() ? std::format("not a glTF file that can be read (error {})", static_cast<int>(code)) : why);
  }
  for (std::uint32_t e = 0; e < parsed.model.extensions_required_count; ++e) {
    std::string_view const name = view(parsed.model.extensions_required[e]);
    if (name != supportedExtension) {
      return std::unexpected(std::format("the file requires the extension {}, which is not read", name));
    }
  }
  Cooker cooker(context, parsed.model);
  return cooker.run();
}

std::expected<assets::Bytes, std::string> GltfImporter::import(assets::ImportContext &context) const {
  std::expected<ModelBinary, std::string> model = cookModel(context);
  if (!model) {
    return std::unexpected(std::format("{}: {}", context.path(), model.error()));
  }
  std::expected<std::vector<std::uint8_t>, serialization::Issue> encoded = serialization::toBinary(*model);
  if (!encoded) {
    return std::unexpected(serialization::formatBinary(encoded.error(), context.path()));
  }
  assets::Bytes result(&context.memory());
  result.resize(encoded->size());
  std::memcpy(result.data(), encoded->data(), encoded->size());
  return result;
}

} // namespace models
