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
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/Pipeline.hpp"
#include "Engine/Swapchain.hpp"
#include "Engine/Texture.hpp"
#include "Engine/Window.hpp"

/**
 * @brief One thing to draw this frame: a mesh, the material to draw it with, and where it is.
 *
 * The renderer keeps the shared pointers alive until the GPU has finished the frame, so whatever
 * built the draw list is free to drop its own references immediately.
 */
struct DrawItem {
  std::shared_ptr<Mesh const> mesh;
  std::shared_ptr<Material const> material;
  glm::mat4 model;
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
  /** @brief Draw calls recorded in the frame. */
  uint32_t drawCalls = 0;
  /** @brief Triangles submitted in the frame. */
  uint32_t triangles = 0;
};

/**
 * @brief Renders a flat list of draw items into the swap chain, one frame at a time.
 *
 * Knows nothing about entities or components: whatever owns the scene (entities today, terrain
 * chunks later) builds a DrawItem list and hands it over, already culled.
 */
class Renderer {
public:
  /**
   * @brief Create the swap chain, pipeline, descriptor pool and per-frame synchronization objects.
   * @param window The window to present to (must outlive the renderer).
   * @param context The Vulkan instance/surface (must outlive the renderer).
   * @param device The device to render on (must outlive the renderer).
   * @param shaderPath Path to the compiled SPIR-V shader used by the forward pipeline.
   */
  Renderer(Window const &window, Context const &context, Device const &device,
           std::filesystem::path const &shaderPath);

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
   * @brief Render and present one frame.
   * @param drawList What to draw. Moved into the frame so its meshes and materials stay alive until
   * the GPU is done with them.
   * @param view The camera's view matrix.
   * @param proj The camera's projection matrix.
   */
  void render(std::vector<DrawItem> &&drawList, glm::mat4 const &view, glm::mat4 const &proj);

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
    // True while this slot has submitted timestamp queries whose results have not been read yet.
    bool timestampsPending = false;
  };

  Window const &window;
  Context const &context;
  Device const &device;

  // Declared in creation order: C++ destroys members in reverse declaration order, and that reverse
  // order must match the dependency chain (frames, which keep meshes and materials alive, before the
  // descriptor pool their descriptor sets were allocated from, before the pipeline and swap chain).
  Swapchain swapchain;
  Pipeline pipeline;
  vk::raii::DescriptorPool descriptorPool = nullptr;
  std::vector<Buffer> globalUniformBuffers;
  std::vector<vk::raii::DescriptorSet> globalDescriptorSets;
  std::vector<vk::raii::Semaphore> renderFinishedSemaphores;
  std::vector<FrameData> frames;
  vk::raii::QueryPool timestampQueryPool = nullptr;
  bool timestampsSupported = false;
  float timestampPeriodMs = 0.0f;
  uint64_t timestampMask = 0;
  RenderStats stats;
  std::function<void(vk::CommandBuffer)> overlay;
  uint32_t frameIndex = 0;
  bool framebufferResized = false;

  void createDescriptorPool();
  void createGlobalUniforms();
  void createSyncObjects();
  void createTimestampQueries();
  void readGpuTime(FrameData &frame);
  void recordCommandBuffer(FrameData const &frame, uint32_t imageIndex);
};
