#pragma once

#include <array>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Buffer.hpp"
#include "Engine/Context.hpp"
#include "Engine/Device.hpp"
#include "Engine/Image.hpp"
#include "Engine/Lighting.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/Pipeline.hpp"
#include "Engine/ShadowMap.hpp"
#include "Engine/Swapchain.hpp"
#include "Engine/Texture.hpp"
#include "Engine/Window.hpp"

/**
 * @brief The render passes a draw item can take part in; combine them with |.
 */
enum DrawPass : uint8_t {
  /** @brief The scene as the camera sees it. */
  DRAW_MAIN = 1,
  /** @brief The sun's shadow map: the item casts shadows. */
  DRAW_SHADOW = 2,
  /**
   * @brief The scene as the camera sees it, but blended over what is behind it (water, glass) instead of
   * replacing it. Drawn after all the opaque items, and doesn't hide anything drawn after it.
   */
  DRAW_TRANSLUCENT = 4,
};

/**
 * @brief One thing to draw this frame: a mesh, the material to draw it with, and where it is.
 *
 * The renderer keeps the shared pointers alive until the GPU has finished the frame, so whatever
 * built the draw list is free to drop its own references immediately. An item can be in the main pass (it is
 * seen by the camera), in the shadow pass (it may cast a shadow into what the camera sees, even from off
 * screen), or both; the shadow pass ignores the material.
 */
struct DrawItem {
  std::shared_ptr<Mesh const> mesh;
  std::shared_ptr<Material const> material;
  glm::mat4 model;
  uint8_t passes = DRAW_MAIN | DRAW_SHADOW;
};

/**
 * @brief What the renderer measured about its most recent frame.
 */
struct RenderStats {
  /** @brief CPU time blocked waiting for the GPU to finish an older frame, in milliseconds. */
  float fenceWaitMs = 0.0f;
  /** @brief CPU time blocked waiting for a swap chain image to become available, in milliseconds. */
  float acquireWaitMs = 0.0f;
  /** @brief CPU time recording the scene's commands (and resetting the fence and command buffer), in milliseconds. */
  float recordMs = 0.0f;
  /** @brief CPU time recording the overlay pass (e.g. the GUI), in milliseconds. */
  float overlayMs = 0.0f;
  /** @brief CPU time in queue submit + present (present can block on vsync), in milliseconds. */
  float presentMs = 0.0f;
  /** @brief GPU time the last completed frame took, in milliseconds; negative if unsupported or not yet known. */
  float gpuMs = -1.0f;
  /** @brief Draw calls recorded in the frame; one draw call draws many meshes that share a material and pool page. */
  uint32_t drawCalls = 0;
  /** @brief Meshes drawn in the frame (opaque and translucent ones). */
  uint32_t meshesDrawn = 0;
  /** @brief Triangles submitted in the frame. */
  uint32_t triangles = 0;
  /** @brief Meshes drawn into the shadow map in the frame. */
  uint32_t shadowMeshes = 0;
  /** @brief Draw calls recorded for the shadow map in the frame. */
  uint32_t shadowDrawCalls = 0;
  /** @brief Triangles submitted for the shadow map in the frame. */
  uint32_t shadowTriangles = 0;
};

/**
 * @brief Renders a flat list of draw items into the swap chain, one frame at a time.
 *
 * Knows nothing about entities or components: whatever owns the scene (entities today, terrain
 * chunks later) builds a DrawItem list and hands it over, already culled. Every mesh lives in the
 * renderer's MeshPool, so the renderer groups the list by material and pool page and draws each group
 * with a single indirect draw call, however many meshes it holds.
 */
class Renderer {
public:
  /**
   * @brief Create the swap chain, pipeline, descriptor pool and per-frame synchronization objects.
   * @param window The window to present to (must outlive the renderer).
   * @param context The Vulkan instance/surface (must outlive the renderer).
   * @param device The device to render on (must outlive the renderer).
   * @param shaderPath Path to the compiled SPIR-V shader used by the forward pipeline.
   * @param shadowMapSize The width and height of the sun's shadow maps, in texels (one map per frame in flight).
   */
  Renderer(Window const &window, Context const &context, Device const &device,
           std::filesystem::path const &shaderPath, uint32_t shadowMapSize = 4096);

  /**
   * @brief Wait for the GPU to finish before any of the renderer's resources are destroyed.
   */
  ~Renderer();

  Renderer(Renderer const &) = delete;
  Renderer &operator=(Renderer const &) = delete;

  /**
   * @brief Create a material binding a texture to a descriptor set of this renderer's pool.
   * @param texture The texture to sample.
   * @return The material. It must not outlive the renderer.
   */
  std::shared_ptr<Material> createMaterial(std::shared_ptr<Texture const> texture) const;

  /**
   * @brief Create a mesh in this renderer's mesh pool, uploading its geometry to the GPU.
   * @param data The mesh geometry.
   * @return The mesh. It must not outlive the renderer.
   */
  std::shared_ptr<Mesh> createMesh(MeshData const &data);

  /**
   * @brief Get the pool all meshes drawn by this renderer live in.
   * @return The pool; meshes are created in it (see Mesh) and must not outlive the renderer.
   */
  MeshPool &getMeshPool() { return meshPool; }

  /**
   * @brief Set how the scene is lit; takes effect from the next frame.
   * @param newLighting The sun, ambient light and sky color.
   */
  void setLighting(Lighting const &newLighting);

  /**
   * @brief Get how the scene is currently lit.
   * @return The lighting.
   */
  Lighting const &getLighting() const { return lighting; }

  /**
   * @brief Add a line to draw in the next frame (immediate mode: lines are forgotten once that frame is
   * rendered, so submit them again every frame). One pixel wide, unlit, drawn on top of the scene.
   * @param from One end, in world coordinates.
   * @param to The other end.
   * @param color The color, in linear RGB.
   */
  void addDebugLine(glm::vec3 const &from, glm::vec3 const &to, glm::vec3 const &color) {
    debugVertices.push_back({from, color});
    debugVertices.push_back({to, color});
  }

  /**
   * @brief Choose whether debug lines are hidden by the scene in front of them (the default) or always drawn.
   * @param depthTested True to hide them behind what is nearer to the camera.
   */
  void setDebugLineDepthTest(bool depthTested) { debugLineDepthTest = depthTested; }

  /**
   * @brief Render and present one frame.
   * @param drawList What to draw. Its items move into the frame so its meshes and materials stay alive
   * until the GPU is done with them. On return it is empty but keeps its memory (it is swapped with a
   * list the renderer is finished with), so reusing the same vector every frame allocates nothing.
   * If the frame is skipped (e.g. the swap chain had to be recreated) it is left as it was.
   * @param view The camera's view matrix.
   * @param proj The camera's projection matrix.
   * @param shadow How the sun's shadow map is set up. If it isn't enabled, the shadow pass draws nothing and
   * nothing is in shadow.
   */
  void render(std::vector<DrawItem> &drawList, glm::mat4 const &view, glm::mat4 const &proj, SunShadow const &shadow);

  /**
   * @brief Set a function that records 2D drawing (e.g. a debug GUI) on top of the finished scene.
   *
   * It is called in its own rendering pass that draws straight onto the resolved swap chain image
   * (single sample, no depth attachment).
   * @param overlayFunction Receives the frame's command buffer. Pass nullptr to remove the overlay.
   */
  void setOverlay(std::function<void(vk::CommandBuffer)> overlayFunction) { overlay = std::move(overlayFunction); }

  /**
   * @brief Tell the renderer the framebuffer was resized, so the swap chain is recreated.
   */
  void notifyResized() { framebufferResized = true; }

  /**
   * @brief Get the extent of the swap chain images.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getExtent() const { return swapchain.getExtent(); }

  /**
   * @brief Get the format of the swap chain images (what an overlay renders into).
   * @return The color format.
   */
  vk::Format getColorFormat() const { return swapchain.getSurfaceFormat().format; }

  /**
   * @brief Get the number of swap chain images.
   * @return The image count.
   */
  uint32_t getImageCount() const { return static_cast<uint32_t>(swapchain.getImages().size()); }

  /**
   * @brief Get what was measured about the most recent frame.
   * @return The statistics.
   */
  RenderStats const &getStats() const { return stats; }

private:
  struct FrameData {
    vk::raii::CommandBuffer commandBuffer = nullptr;
    vk::raii::Semaphore presentCompleteSemaphore = nullptr;
    vk::raii::Fence inFlightFence = nullptr;
    std::vector<DrawItem> drawList;
    // This frame's draw commands and per-draw data, written by the CPU each frame; they grow on demand.
    Buffer indirectBuffer;
    Buffer instanceBuffer;
    uint32_t drawCapacity = 0;
    // This frame's debug line vertices (two per line), and how many the buffer has room for.
    Buffer debugBuffer;
    uint32_t debugCapacity = 0;
    uint32_t debugVertexCount = 0;
    // True while this slot has submitted timestamp queries whose results have not been read yet.
    bool timestampsPending = false;
  };

  Window const &window;
  Context const &context;
  Device const &device;
  uint32_t shadowMapSize;

  // Declared in creation order: C++ destroys members in reverse declaration order, and that reverse
  // order must match the dependency chain (frames, which keep meshes and materials alive, before the
  // descriptor pool their descriptor sets were allocated from, before the pipeline and swap chain).
  Swapchain swapchain;
  Pipeline pipeline;
  MeshPool meshPool;
  vk::raii::DescriptorPool descriptorPool = nullptr;
  std::vector<ShadowMap> shadowMaps; // one per frame in flight, so frames never share one
  std::vector<Buffer> globalUniformBuffers;
  std::vector<vk::raii::DescriptorSet> globalDescriptorSets;
  std::vector<vk::raii::Semaphore> renderFinishedSemaphores;
  std::vector<FrameData> frames;
  vk::raii::QueryPool timestampQueryPool = nullptr;
  bool timestampsSupported = false;
  float timestampPeriodMs = 0.0f;
  uint64_t timestampMask = 0;
  uint32_t maxDrawIndirectCount = 1;
  Lighting lighting;
  glm::vec3 sunDirection = glm::normalize(Lighting{}.sunDirection); // lighting.sunDirection, normalized
  // The draw items of a frame that share a material and pool page are drawn with one indirect draw call.
  struct Batch {
    Material const *material;
    uint32_t page;
    // Where the batch's draw commands start in the frame's indirect buffer, and how many there are.
    uint32_t firstCommand;
    uint32_t commandCount;
  };
  std::vector<Batch> batches;
  // The same for the shadow pass, where the material doesn't matter: its batches are per page only.
  std::vector<Batch> shadowBatches;
  // And for the translucent items, which are drawn after the opaque ones with the translucent pipeline.
  std::vector<Batch> translucentBatches;
  // Where each draw item of the frame went: its slot in the instance buffer, and its batch in each pass.
  struct ItemPlacement {
    uint32_t slot;
    uint32_t mainBatch;
    uint32_t translucentBatch;
    uint32_t shadowBatch;
  };
  std::vector<ItemPlacement> placements; // scratch, reused every frame
  SunShadow sunShadow;
  std::vector<DebugLineVertex> debugVertices; // lines added since the last frame was rendered
  bool debugLineDepthTest = true;
  RenderStats stats;
  std::function<void(vk::CommandBuffer)> overlay;
  uint32_t frameIndex = 0;
  bool framebufferResized = false;

  void createDescriptorPool();
  void createGlobalUniforms();
  void createSyncObjects();
  void createTimestampQueries();
  void readGpuTime(FrameData &frame);
  void buildDraws(FrameData &frame);
  void uploadDebugLines(FrameData &frame);
  void recordShadowPass(FrameData const &frame);
  void recordBatches(FrameData const &frame, std::vector<Batch> const &list);
  void recordCommandBuffer(FrameData &frame, uint32_t imageIndex);
};
