#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/Device.hpp"
#include "Engine/ModelData.hpp"
#include "Engine/Swapchain.hpp"
#include "Engine/Texture.hpp"

/**
 * @brief A model on the GPU: its triangles and the materials they are drawn with (see Renderer::createModel()).
 *
 * Plain geometry, drawn many times: a frame says where each copy of it is (Renderer::drawModel()), and all the copies are drawn
 * with one instanced draw for each material. It must not outlive the renderer that made it (which keeps it alive itself).
 */
class Model {
public:
  /** @brief What the model is called (its file's name, without the extension). */
  std::string const &getName() const { return name; }
  /** @brief The corners of the box that holds the model, in its own space (Z up, in blocks). */
  glm::vec3 const &getBoundsMin() const { return boundsMin; }
  glm::vec3 const &getBoundsMax() const { return boundsMax; }
  /** @brief The triangles in the model. */
  uint32_t getTriangleCount() const { return triangleCount; }
  /** @brief How many vertices the model has, and how many bytes one takes (what an acceleration structure is built from: see RayTracing). */
  uint32_t getVertexCount() const { return vertexCount; }
  uint32_t getVertexStride() const { return static_cast<uint32_t>(sizeof(ModelVertex)); }
  /** @brief The model's average color, in linear light (the base colors of its parts and their pictures, by their share of the triangles): what a reflection ray that hits it shows. */
  glm::vec3 const &getAverageColor() const { return averageColor; }
  /** @brief The addresses of the model's vertices and indices on the GPU (zero if the device has no ray tracing). */
  vk::DeviceAddress getVertexAddress() const { return vertexBuffer.getAddress(); }
  vk::DeviceAddress getIndexAddress() const { return indexBuffer.getAddress(); }

  /**
   * @brief Used by ModelRenderer::createModel(); make models through that.
   */
  Model(std::string name, glm::vec3 boundsMin, glm::vec3 boundsMax, uint32_t triangleCount)
      : name(std::move(name)), boundsMin(boundsMin), boundsMax(boundsMax), triangleCount(triangleCount) {}

private:
  friend class ModelRenderer;

  /** @brief The triangles that are drawn with one material. */
  struct Part {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    bool doubleSided = false;
    vk::raii::DescriptorSet descriptorSet = nullptr;
    std::array<std::shared_ptr<Texture const>, 5> pictures; // what the descriptor set names (kept to write it again)
  };

  std::string name;
  glm::vec3 boundsMin;
  glm::vec3 boundsMax;
  uint32_t triangleCount;
  uint32_t vertexCount = 0;
  glm::vec3 averageColor{0.5f};
  Buffer vertexBuffer;
  Buffer indexBuffer;
  std::vector<Part> parts;
  std::vector<std::shared_ptr<Texture const>> textures; // (the pictures of the parts' materials, kept alive)
};

/**
 * @brief Draws glTF models: metallic-roughness materials lit by the sun, the sky and the shadows, in the same pictures as the world.
 *
 * Immediate mode, like the debug lines: a frame is given the copies to draw (add()), they are uploaded and culled when the frame is
 * recorded (prepare()), and forgotten afterwards. A copy is a transform (a move, a turn and an even scale; a stretch that is not even
 * would skew the lighting). It is drawn into the sun's shadow map, the camera's picture and the reflections of the water.
 */
class ModelRenderer {
public:
  /**
   * @brief Create the pipelines and the material descriptor set layout.
   * @param device The device to create them on.
   * @param swapchain Supplies the attachment formats the scene is drawn in.
   * @param shaderDirectory Where model.spv is.
   * @param globalSetLayout The layout of set 0, the per-frame uniforms, which the renderer binds.
   * @param framesInFlight How many frames can be recorded before the first is finished (each has an instance buffer).
   */
  ModelRenderer(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory,
                vk::DescriptorSetLayout globalSetLayout, uint32_t framesInFlight);

  /**
   * @brief Make the pipelines again (the sample count or the swap chain's formats changed, or the variant of the shader that traces rays is wanted or not
   * any more). The device must be idle.
   * @param swapchain Supplies the attachment formats.
   * @param shaderDirectory Where model.spv and model_rt.spv are.
   * @param rayTracingShaders Whether to load model_rt.spv, which looks for the sun's shadows with rays (the device must have ray queries).
   */
  void recreatePipelines(Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
    createPipelines(swapchain, shaderDirectory, rayTracingShaders);
  }

  /**
   * @brief Change the anisotropic filtering of every model's pictures (see Texture::setAnisotropy()). The device must be idle.
   * @param level 1 for none, up to the GPU's limit.
   */
  void setAnisotropy(float level);

  /**
   * @brief Upload a model's geometry and pictures to the GPU.
   * @param data The model (see loadGltf()).
   * @return The model. The renderer keeps it for as long as it lives.
   * @throws std::runtime_error If there are too many materials in all the models (MAX_PARTS).
   */
  std::shared_ptr<Model const> createModel(ModelData const &data);

  /** @brief How many materials all the models together can have. */
  static constexpr uint32_t MAX_PARTS = 512;

  /**
   * @brief Say that a copy of a model is to be drawn in the next frame.
   * @param model The model (made by createModel()).
   * @param transform Where it is: the model's space to the world's. Scale evenly.
   */
  void add(Model const &model, glm::mat4 const &transform) { pending.push_back({&model, transform}); }

  /** @brief Forget the copies that were added. */
  void clear() { pending.clear(); }

  /**
   * @brief Sort what was added by model, cull it against the camera, write it into the frame slot's instance buffer, and forget it.
   * Call it once a frame before recordShadow() and recordScene(), when the frame slot's buffer is not being drawn from.
   * @param frame The frame slot.
   * @param viewProjection The camera's projection times its view.
   * @param motion When set, the motion vectors of the copies the camera sees are made too (see recordMotion()): the last frame's copy of each is looked for
   * (the nearest one of the same model, if it is within a block or so), and its position through `previousViewProjection` is what the vector starts from.
   * @param previousViewProjection The last frame's projection times its view (the unjittered ones).
   */
  void prepare(uint32_t frame, glm::mat4 const &viewProjection, bool motion = false, glm::mat4 const &previousViewProjection = glm::mat4(1.0f));

  /**
   * @brief Draw the motion vectors of the copies the camera sees over the picture of the camera's own vectors (see Upscaler): what moves by itself is not what the
   * camera's motion alone says. Only where the copy is what the scene shows (a depth test against the scene's resolved depth).
   * @param commandBuffer The frame's commands, outside a render pass.
   * @param frame The frame slot (prepare() was called for it with `motion`).
   * @param extent The size of the scene's picture.
   * @param jitterNdc How far the scene's projection was moved this frame, in clip space.
   * @param motionView The picture of vectors, in the color attachment layout.
   * @param depthView The scene's resolved depth, in the depth/stencil read only layout.
   */
  void recordMotion(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::Extent2D extent, glm::vec2 jitterNdc, vk::ImageView motionView,
                    vk::ImageView depthView) const;

  /**
   * @brief Draw the copies into the sun's shadow map (inside its rendering; the viewport is set and set 0 bound).
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   */
  void recordShadow(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame) const;

  /**
   * @brief Draw the copies into the scene (inside its rendering; the viewport is set and set 0 bound).
   * @param commandBuffer The frame's commands.
   * @param frame The frame slot.
   * @param onlyVisible True to draw only the copies the camera sees (the main picture); false to draw them all (a reflection).
   */
  void recordScene(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, bool onlyVisible) const;

  /** @brief A copy of a model that was given to the frame. */
  struct Instance {
    Model const *model;
    glm::mat4 transform;
  };

  /** @brief The copies the last prepare() was given, sorted by model (what a ray can hit: the ones the camera does not see cast shadows too). */
  std::vector<Instance> const &getInstances() const { return prepared; }

  /** @brief True if anything is to be drawn this frame. */
  bool hasInstances() const { return !allRuns.empty(); }
  /** @brief How many copies the last prepare() was given. */
  uint32_t getInstanceCount() const { return instanceCount; }
  /** @brief How many of them the camera sees. */
  uint32_t getVisibleCount() const { return visibleCount; }

private:
  /** @brief A stretch of the instance buffer: copies of one model. */
  struct Run {
    Model const *model;
    uint32_t first;
    uint32_t count;
  };
  struct FrameBuffer {
    Buffer instances;
    uint32_t capacity = 0;
    Buffer motion; // for the copies the camera sees, in the same order: this frame's clip space matrix and the last frame's, one each
    uint32_t motionCapacity = 0;
  };

  Device const &device;
  vk::raii::DescriptorSetLayout materialLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline scenePipeline = nullptr;
  vk::raii::Pipeline shadowPipeline = nullptr;
  vk::raii::PipelineLayout motionLayout = nullptr; // (no sets: the jitter is all the vectors' shader takes)
  vk::raii::Pipeline motionPipeline = nullptr;
  // The pool comes before the models: their descriptor sets are made from it, and are destroyed first.
  vk::raii::DescriptorPool pool = nullptr;
  Buffer materialBuffer; // the factors of every part's material, a slot each
  vk::DeviceSize materialStride = 256;
  uint32_t partsUsed = 0;
  std::shared_ptr<Texture const> whiteColor;  // stand-ins for the pictures a material does not have
  std::shared_ptr<Texture const> whiteNumbers;
  std::shared_ptr<Texture const> flatNormal;
  std::vector<std::shared_ptr<Model const>> models;
  std::vector<Instance> pending;
  std::vector<Instance> prepared; // what the last prepare() took from pending
  std::vector<Instance> previous; // and the one before it (for the motion vectors)
  std::vector<std::pair<float, uint32_t>> previousByX; // scratch: the last frame's copies of one model, by position
  std::vector<uint32_t> visibleScratch;
  std::vector<FrameBuffer> frameBuffers;
  std::vector<Run> allRuns;     // the copies of every model, in the buffer from the start
  std::vector<Run> visibleRuns; // and the ones the camera sees, after them
  uint32_t instanceCount = 0;
  uint32_t visibleCount = 0;

  void createPipelines(Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders);
  void drawRuns(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, std::vector<Run> const &runs, bool withMaterials) const;
};
