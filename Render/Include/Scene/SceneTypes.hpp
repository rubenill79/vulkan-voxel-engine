#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Models/GpuModels.hpp"
#include "Models/ModelBinary.hpp"
#include "Universe/Frames.hpp"
#include "Universe/Pose.hpp"

/**
 * @file
 * What the scene pass reads, and how it is made (Docs/adr/010-drawing-a-scene.md, sections E and F): the structures the shaders read by
 * address, the camera, and the placement of a model's nodes as the camera sees them. **The only `double` to `float` step of a position is
 * `universe::FrameTree::relative`** (inside `placeNodes`): nothing on the GPU holds a world position, so a shader is large-world safe by
 * having none.
 */
namespace scene {

/** @brief Read once per frame by both stages, by address. Only `vec4` members: the C++ and the shader's layouts agree with no padding to reason about. */
struct FrameConstants {
  /** The columns of the camera-relative view-projection matrix (the view has no translation: the camera is the origin). */
  glm::vec4 viewProjection[4];
  /** `xyz`: a unit vector toward the sun, in the axes of the camera's frame. */
  glm::vec4 sunDirection;
  /** `rgb`: the sun's colour (linear). */
  glm::vec4 sunColor;
  /** `rgb`: the light that comes from everywhere (linear). */
  glm::vec4 ambientColor;
};
static_assert(sizeof(FrameConstants) == 112);
static_assert(offsetof(FrameConstants, sunDirection) == 64 && offsetof(FrameConstants, sunColor) == 80 && offsetof(FrameConstants, ambientColor) == 96);

/**
 * @brief One draw's data: indexed by the draw's first instance, which the shader reads as `SV_VulkanInstanceID` (Vulkan's `InstanceIndex`; plain
 * `SV_InstanceID` leaves the first instance out and gave every draw the first draw's data). 96 bytes, the layout of the shader's `DrawData`.
 */
struct DrawData {
  /** The columns of the 3 x 3 that takes the model's coordinates to the axes of the camera's frame (rotation and scale). `w` unused. */
  glm::vec4 axisX;
  glm::vec4 axisY;
  glm::vec4 axisZ;
  /** `xyz`: where the model's origin is from the camera, in the axes of the camera's frame, made in `double` and cast last. `w` unused. */
  glm::vec4 offset;
  glm::vec4 baseColor;
  /** The address of the vertex of the mesh that the indices start from. */
  std::uint64_t vertexAddress;
  /** A bindless slot, or `models::noTexture`. */
  std::uint32_t baseColorTexture;
  std::uint32_t baseColorSampler;
};
static_assert(sizeof(DrawData) == 96);
static_assert(offsetof(DrawData, offset) == 48 && offsetof(DrawData, baseColor) == 64 && offsetof(DrawData, vertexAddress) == 80 &&
              offsetof(DrawData, baseColorTexture) == 88 && offsetof(DrawData, baseColorSampler) == 92);

/** @brief The push constants of both passes (32 bytes of the 128 every pipeline layout has); a pass leaves what it does not use at zero. */
struct ScenePush {
  std::uint64_t frame = 0;
  std::uint64_t draws = 0;
  /** The present pass: the slot of the image to show, the sampler, the exposure and the flags (bit 0: encode as sRGB). */
  std::uint32_t texture = 0;
  std::uint32_t sampler = 0;
  float exposure = 1.0f;
  std::uint32_t flags = 0;
};
static_assert(sizeof(ScenePush) == 32);

/** @brief A camera: a point of a frame and the axes it looks along (its own -Z is forward, +Y up). */
struct Camera {
  universe::FrameId frame = 0;
  glm::dvec3 position{0.0};
  /** The camera's axes in the axes of `frame`. */
  glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
  float verticalFov = 1.0471976f;
  float nearPlane = 0.1f;
};

/** @brief A model in the world: a point of a frame, a turn and a uniform scale. */
struct Placement {
  universe::FrameId frame = 0;
  glm::dvec3 position{0.0};
  glm::dquat orientation{1.0, 0.0, 0.0, 0.0};
  double scale = 1.0;
};

/** @brief The light of a scene, in the axes of the camera's frame. */
struct Sun {
  glm::vec3 direction{0.0f, 1.0f, 0.0f};
  glm::vec3 color{1.0f};
  glm::vec3 ambient{0.1f};
};

/**
 * @brief Reverse-Z (1 at the near plane, 0 at infinity, compared with `GREATER`) with an infinite far plane and Vulkan's y-down clip space.
 * `aspect` and `nearPlane` must be positive.
 */
glm::mat4 projection(float verticalFov, float aspect, float nearPlane);

/** @brief The camera's turn alone, as a matrix: the axes of its frame to its own. */
glm::mat4 viewRotation(glm::dquat const &orientation);

/** @brief `projection * viewRotation`: there is no translation, because every position the shaders see is already from the camera. */
glm::mat4 viewProjection(Camera const &camera, float aspect);

FrameConstants makeFrameConstants(Camera const &camera, float aspect, Sun const &sun);

/** @brief Where one node of a model is: the columns of its 3 x 3 and its origin, from the camera, in the axes of the camera's frame. */
struct NodePlacement {
  glm::vec3 axisX;
  glm::vec3 axisY;
  glm::vec3 axisZ;
  glm::vec3 offset;
};

/**
 * @brief The placement of every node of a model for an object at `placement`, seen from `camera`. The object's origin goes through
 * `FrameTree::relative` (transformed into the camera's frame and subtracted in `double`, then cast), its turn is composed with the turn
 * between the two frames, and each node adds its own translation, rotation and scale, parents first. A node whose parent is not an
 * earlier node is taken as a root.
 */
std::vector<NodePlacement> placeNodes(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera,
                                      Placement const &placement, std::span<models::ModelNode const> nodes);

/** @brief One indexed draw: its data is `SceneList::data()[drawIndex]`. */
struct DrawCall {
  vk::Buffer indexBuffer;
  std::uint32_t indexCount = 0;
  std::uint32_t firstIndex = 0;
  std::uint32_t drawIndex = 0;
};

/** @brief The draws of a frame: built on the frame thread from the models that are whole, in the order added. */
class SceneList {
public:
  void clear() noexcept {
    data_.clear();
    calls_.clear();
  }

  /**
   * @brief One draw for each primitive of every node of `model` that has a mesh. A model that is not `ready()` adds nothing.
   * @param tint Multiplied into the material's base colour.
   * @return The number of draws added.
   */
  std::uint32_t add(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, Placement const &placement,
                    models::GpuModel const &model, glm::vec4 const &tint = glm::vec4(1.0f));

  /**
   * @brief One draw of a single mesh that is not part of a model: a tile of terrain, a generated shape. Placed like a model with one node of no turn, scaled
   * by `placement.scale`, with its vertices in the layout of `models::ModelVertex` (32 bytes). A mesh that is empty or not `ready()` adds nothing.
   * @param baseColor Multiplied by the texture's colour when there is one.
   * @param baseColorTexture A bindless slot, or `models::noTexture`.
   * @param baseColorSampler `rhi::SamplerKind` as a number.
   * @return The number of draws added (0 or 1).
   */
  std::uint32_t addMesh(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, Placement const &placement,
                        rhi::Mesh const &mesh, glm::vec4 const &baseColor, std::uint32_t baseColorTexture = models::noTexture,
                        std::uint32_t baseColorSampler = 0);

  std::span<DrawData const> data() const noexcept { return data_; }
  std::span<DrawCall const> calls() const noexcept { return calls_; }

private:
  std::vector<DrawData> data_;
  std::vector<DrawCall> calls_;
};

} // namespace scene
