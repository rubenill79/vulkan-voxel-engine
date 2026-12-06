#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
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

/** @brief The most spheres that a frame lists as able to stand between the star and a surface (Docs/adr/028-eclipses.md). */
inline constexpr std::size_t maxOccluders = 8;

/** @brief The star and the spheres that may stand in front of it, each `xyz` its middle from the camera in the axes of the camera's frame and `w` its radius, metres. A draw says which apply to it. */
struct EclipseSpheres {
  glm::vec4 star{0.0f};
  glm::vec4 occluders[maxOccluders]{};
};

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
  /** `EclipseSpheres` of the frame (ADR 028): the star and the spheres the draws' masks name. */
  glm::vec4 star;
  glm::vec4 occluders[maxOccluders];
};
static_assert(sizeof(FrameConstants) == 256);
static_assert(offsetof(FrameConstants, sunDirection) == 64 && offsetof(FrameConstants, sunColor) == 80 && offsetof(FrameConstants, ambientColor) == 96 &&
              offsetof(FrameConstants, star) == 112 && offsetof(FrameConstants, occluders) == 128);

/**
 * @brief One draw's data: indexed by the draw's first instance, which the shader reads as `SV_VulkanInstanceID` (Vulkan's `InstanceIndex`; plain
 * `SV_InstanceID` leaves the first instance out and gave every draw the first draw's data). 128 bytes, the layout of the shader's `DrawData`.
 */
struct DrawData {
  /** The columns of the 3 x 3 that takes the model's coordinates to the axes of the camera's frame (rotation and scale). `w` unused. */
  glm::vec4 axisX;
  glm::vec4 axisY;
  glm::vec4 axisZ;
  /** `xyz`: where the model's origin is from the camera, in the axes of the camera's frame, made in `double` and cast last. `w`: `DrawLight::occluders` as a number (ADR 028). */
  glm::vec4 offset;
  glm::vec4 baseColor;
  /**
   * The hand-over between voxel chunks and far tiles (ADR 017, section D): `x` the mode as a number (`HandOverMode`: 0 none, 1 a tile, 2 a chunk), `y` the distance from the camera up to which the
   * chunks are whole, `z` the distance from which they are gone, `w` how far under the terrain a tile goes inside `y`, in metres. All zero for a draw that is neither.
   */
  glm::vec4 handOver;
  /** `xyz`: the unit vector from a tile toward the planet's centre in the axes of the camera's frame, made in `double` and cast last like the offset. Zero unless the mode is 1. `w` unused. */
  glm::vec4 down;
  /** `DrawLight`: `xyz` the unit vector from the draw to its star in the axes of the camera's frame (zero for the frame's own sun), `w` the factor on the sun and ambient colours. */
  glm::vec4 light;
  /** `DrawLight::sunColor`: `xyz` the sun colour of the draw, used instead of the frame's when `w` is 1. */
  glm::vec4 ownSun;
  /** `xyz`: the radiance the draw gives off by itself (`DrawLight::emission`), added to what it reflects. `w`: the factor on the frame's ambient term (`DrawLight::ambient`). */
  glm::vec4 emission;
  /** The address of the vertex of the mesh that the indices start from. */
  std::uint64_t vertexAddress;
  /** A bindless slot, or `models::noTexture`. */
  std::uint32_t baseColorTexture;
  std::uint32_t baseColorSampler;
};
static_assert(sizeof(DrawData) == 176);
static_assert(offsetof(DrawData, offset) == 48 && offsetof(DrawData, baseColor) == 64 && offsetof(DrawData, handOver) == 80 && offsetof(DrawData, down) == 96 &&
              offsetof(DrawData, light) == 112 && offsetof(DrawData, ownSun) == 128 && offsetof(DrawData, emission) == 144 && offsetof(DrawData, vertexAddress) == 160 &&
              offsetof(DrawData, baseColorTexture) == 168 && offsetof(DrawData, baseColorSampler) == 172);

/** @brief The most radiance the scene pass writes: the HDR image is a half float, whose largest number is 65504 (`scene.slang`; the stars and the atmosphere's disk are held to the same). */
inline constexpr float maxSceneRadiance = 60000.0f;

/**
 * @brief How a draw is lit (Docs/adr/025-bodies-lit-as-they-are.md): by the frame's own sun and ambient light unless it says otherwise, which is the default.
 */
struct DrawLight {
  /** The unit vector from the draw to its star, in the axes of the camera's frame; zero for the frame's own sun direction. */
  glm::vec3 toStar{0.0f};
  /** The factor on the sun and ambient colours: the draw's sunlight over the camera's. 0 for a draw that no star lights. */
  float scale = 1.0f;
  /** The factor on the frame's ambient term, under `scale`: 0 for a thing that the fill of the camera's surroundings does not reach (a body's sphere, Docs/adr/026-a-spheres-phase-curve.md). */
  float ambient = 1.0f;
  /** The sun colour of this draw instead of the frame's: for a thing outside the camera's air, whose sunlight that air has not dimmed. */
  std::optional<glm::vec3> sunColor;
  /** The radiance the surface gives off by itself, added to what it reflects and not multiplied by the draw's colour. */
  glm::vec3 emission{0.0f};
  /** Which of the frame's occluders may shadow the draw (ADR 028): bit `i` is `Sun::eclipse.occluders[i]`. The sun's part of a pixel's light is multiplied by what is visible of the star from it. */
  std::uint32_t occluders = 0;
};

/** @brief What a draw is for the hand-over between voxel chunks and the far tiles under them: the value of `DrawData::handOver.x`. */
enum class HandOverMode : std::uint32_t { None = 0, Tile = 1, Chunk = 2 };

/**
 * @brief The hand-over's numbers for one draw (`planet::HandOver` and, for a tile, the direction down): the scene shader moves a **tile's** vertices `drop * (1 - t)` metres along `down`
 * and drops a **chunk's** fragments with the probability `t`, `t = smoothstep(inner, outer, distance from the camera)`. A draw with mode `None` is drawn as it is.
 */
struct HandOverDraw {
  HandOverMode mode = HandOverMode::None;
  float inner = 0.0f;
  float outer = 0.0f;
  float drop = 0.0f;
  /** Used by a tile: the unit vector toward the planet's centre in the axes of the camera's frame (see `directionInCameraFrame`). */
  glm::vec3 down{0.0f};
};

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
  /** The star and the spheres that may shadow a draw (ADR 028); no draw reads them unless its `DrawLight::occluders` names one. */
  EclipseSpheres eclipse;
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

/** @brief A direction given in the axes of `frame`, in the axes of the camera's frame: the turn between the two frames applied in `double` and cast last. `direction` should be a unit vector. */
glm::vec3 directionInCameraFrame(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, universe::FrameId frame,
                                 glm::dvec3 const &direction);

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
   * @param light How the draws are lit: the frame's own sun unless the caller says.
   * @return The number of draws added.
   */
  std::uint32_t add(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, Placement const &placement,
                    models::GpuModel const &model, glm::vec4 const &tint = glm::vec4(1.0f), DrawLight const &light = {});

  /**
   * @brief One draw of a single mesh that is not part of a model: a tile of terrain, a generated shape. Placed like a model with one node of no turn, scaled
   * by `placement.scale`, with its vertices in the layout of `models::ModelVertex` (32 bytes). A mesh that is empty or not `ready()` adds nothing.
   * @param baseColor Multiplied by the texture's colour when there is one.
   * @param baseColorTexture A bindless slot, or `models::noTexture`.
   * @param baseColorSampler `rhi::SamplerKind` as a number.
   * @param handOver What the draw is for the hand-over between chunks and tiles (ADR 017): nothing unless the caller says.
   * @param light How the draw is lit: the frame's own sun unless the caller says.
   * @return The number of draws added (0 or 1).
   */
  std::uint32_t addMesh(universe::FrameTree const &tree, std::span<universe::Pose const> locals, Camera const &camera, Placement const &placement,
                        rhi::Mesh const &mesh, glm::vec4 const &baseColor, std::uint32_t baseColorTexture = models::noTexture,
                        std::uint32_t baseColorSampler = 0, HandOverDraw const &handOver = {}, DrawLight const &light = {});

  std::span<DrawData const> data() const noexcept { return data_; }
  std::span<DrawCall const> calls() const noexcept { return calls_; }

private:
  std::vector<DrawData> data_;
  std::vector<DrawCall> calls_;
};

} // namespace scene
