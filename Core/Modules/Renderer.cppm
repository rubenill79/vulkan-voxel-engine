module;

#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

export module Engine.Renderer;

import Engine.Buffer;
import Engine.Context;
import Engine.Device;
import Engine.Image;
import Engine.Material;
import Engine.Mesh;
import Engine.Pipeline;
import Engine.Swapchain;
import Engine.Texture;
import Engine.Window;

namespace {

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
constexpr uint32_t MAX_MATERIALS = 1024;

struct GlobalUniforms {
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
};

} // namespace

/**
 * @brief One thing to draw this frame: a mesh, the material to draw it with, and where it is.
 *
 * The renderer keeps the shared pointers alive until the GPU has finished the frame, so whatever
 * built the draw list is free to drop its own references immediately.
 */
export struct DrawItem {
  std::shared_ptr<Mesh const> mesh;
  std::shared_ptr<Material const> material;
  glm::mat4 model;
};

/**
 * @brief Renders a flat list of draw items into the swap chain, one frame at a time.
 *
 * Knows nothing about entities or components: whatever owns the scene (entities today, terrain
 * chunks later) builds a DrawItem list and hands it over, already culled.
 */
export class Renderer {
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
   * @brief Tell the renderer the framebuffer was resized, so the swap chain is recreated.
   */
  void notifyResized() { framebufferResized = true; }

  /**
   * @brief Get the extent of the swap chain images.
   * @return The extent, in pixels.
   */
  vk::Extent2D const &getExtent() const { return swapchain.getExtent(); }

private:
  struct FrameData {
    vk::raii::CommandBuffer commandBuffer = nullptr;
    vk::raii::Semaphore presentCompleteSemaphore = nullptr;
    vk::raii::Fence inFlightFence = nullptr;
    std::vector<DrawItem> drawList;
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
  uint32_t frameIndex = 0;
  bool framebufferResized = false;

  void createDescriptorPool();
  void createGlobalUniforms();
  void createSyncObjects();
  void recordCommandBuffer(FrameData const &frame, uint32_t imageIndex);
};

Renderer::Renderer(Window const &window, Context const &context, Device const &device,
                   std::filesystem::path const &shaderPath)
    : window(window), context(context), device(device), swapchain(device, context, window),
      pipeline(device, swapchain, shaderPath) {
  createDescriptorPool();
  createGlobalUniforms();
  createSyncObjects();
}

Renderer::~Renderer() {
  device.waitIdle();
}

void Renderer::createDescriptorPool() {
  std::array<vk::DescriptorPoolSize, 2> poolSize{
      {{.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = MAX_FRAMES_IN_FLIGHT},
       {.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = MAX_MATERIALS}}};
  vk::DescriptorPoolCreateInfo poolInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                        .maxSets = MAX_FRAMES_IN_FLIGHT + MAX_MATERIALS,
                                        .poolSizeCount = static_cast<uint32_t>(poolSize.size()),
                                        .pPoolSizes = poolSize.data()};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), poolInfo);
}

void Renderer::createGlobalUniforms() {
  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    globalUniformBuffers.emplace_back(device, sizeof(GlobalUniforms), vk::BufferUsageFlagBits::eUniformBuffer,
                                      vk::MemoryPropertyFlagBits::eHostVisible |
                                          vk::MemoryPropertyFlagBits::eHostCoherent);
    globalUniformBuffers.back().map();
  }

  std::vector<vk::DescriptorSetLayout> layouts(MAX_FRAMES_IN_FLIGHT, *pipeline.getGlobalSetLayout());
  vk::DescriptorSetAllocateInfo allocInfo{.descriptorPool = descriptorPool,
                                          .descriptorSetCount = static_cast<uint32_t>(layouts.size()),
                                          .pSetLayouts = layouts.data()};
  globalDescriptorSets = device.getDevice().allocateDescriptorSets(allocInfo);

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    vk::DescriptorBufferInfo bufferInfo{
        .buffer = globalUniformBuffers[i].getBuffer(), .offset = 0, .range = sizeof(GlobalUniforms)};
    vk::WriteDescriptorSet descriptorWrite{.dstSet = *globalDescriptorSets[i],
                                           .dstBinding = 0,
                                           .dstArrayElement = 0,
                                           .descriptorCount = 1,
                                           .descriptorType = vk::DescriptorType::eUniformBuffer,
                                           .pBufferInfo = &bufferInfo};
    device.getDevice().updateDescriptorSets(descriptorWrite, {});
  }
}

void Renderer::createSyncObjects() {
  assert(renderFinishedSemaphores.empty() && frames.empty());

  for (size_t i = 0; i < swapchain.getImages().size(); i++) {
    renderFinishedSemaphores.emplace_back(device.getDevice(), vk::SemaphoreCreateInfo());
  }

  vk::CommandBufferAllocateInfo allocInfo{.commandPool = device.getCommandPool(),
                                          .level = vk::CommandBufferLevel::ePrimary,
                                          .commandBufferCount = MAX_FRAMES_IN_FLIGHT};
  vk::raii::CommandBuffers commandBuffers(device.getDevice(), allocInfo);

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    frames.push_back(FrameData{
        .commandBuffer = std::move(commandBuffers[i]),
        .presentCompleteSemaphore = vk::raii::Semaphore(device.getDevice(), vk::SemaphoreCreateInfo()),
        .inFlightFence =
            vk::raii::Fence(device.getDevice(), vk::FenceCreateInfo{.flags = vk::FenceCreateFlagBits::eSignaled})});
  }
}

std::shared_ptr<Material> Renderer::createMaterial(std::shared_ptr<Texture const> texture) const {
  return std::make_shared<Material>(device, descriptorPool, pipeline.getMaterialSetLayout(), std::move(texture));
}

void Renderer::render(std::vector<DrawItem> &&drawList, glm::mat4 const &view, glm::mat4 const &proj) {
  vk::raii::Device const &vulkanDevice = device.getDevice();
  FrameData &frame = frames[frameIndex];

  // Note: the fence, present-complete semaphore and command buffer are per frame in flight (indexed by
  // frameIndex), while renderFinishedSemaphores is indexed by imageIndex
  auto fenceResult = vulkanDevice.waitForFences(*frame.inFlightFence, vk::True, UINT64_MAX);
  if (fenceResult != vk::Result::eSuccess) {
    throw std::runtime_error("failed to wait for fence!");
  }

  auto [result, imageIndex] =
      swapchain.getSwapChain().acquireNextImage(UINT64_MAX, *frame.presentCompleteSemaphore, nullptr);

  // Due to VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS being defined, eErrorOutOfDateKHR can be
  // checked as a result here and does not need to be caught by an exception.
  if (result == vk::Result::eErrorOutOfDateKHR) {
    swapchain.recreate(device, context, window);
    return;
  }
  // On other success codes than eSuccess and eSuboptimalKHR we just throw an exception.
  // On any error code, aquireNextImage already threw an exception.
  if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
    assert(result == vk::Result::eTimeout || result == vk::Result::eNotReady);
    throw std::runtime_error("failed to acquire swap chain image!");
  }

  // The fence wait above means the GPU is done with the previous use of this frame slot, so its old
  // draw list (and the meshes/materials it kept alive) can go now.
  frame.drawList = std::move(drawList);

  GlobalUniforms uniforms{.view = view, .proj = proj};
  std::memcpy(globalUniformBuffers[frameIndex].map(), &uniforms, sizeof(uniforms));

  // Only reset the fence if we are submitting work
  vulkanDevice.resetFences(*frame.inFlightFence);

  frame.commandBuffer.reset();
  recordCommandBuffer(frame, imageIndex);

  vk::PipelineStageFlags waitDestinationStageMask(vk::PipelineStageFlagBits::eColorAttachmentOutput);
  const vk::SubmitInfo submitInfo{.waitSemaphoreCount = 1,
                                  .pWaitSemaphores = &*frame.presentCompleteSemaphore,
                                  .pWaitDstStageMask = &waitDestinationStageMask,
                                  .commandBufferCount = 1,
                                  .pCommandBuffers = &*frame.commandBuffer,
                                  .signalSemaphoreCount = 1,
                                  .pSignalSemaphores = &*renderFinishedSemaphores[imageIndex]};
  device.getQueue().submit(submitInfo, *frame.inFlightFence);

  const vk::PresentInfoKHR presentInfoKHR{.waitSemaphoreCount = 1,
                                          .pWaitSemaphores = &*renderFinishedSemaphores[imageIndex],
                                          .swapchainCount = 1,
                                          .pSwapchains = &*swapchain.getSwapChain(),
                                          .pImageIndices = &imageIndex};
  result = device.getQueue().presentKHR(presentInfoKHR);
  // Due to VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS being defined, eErrorOutOfDateKHR can be
  // checked as a result here and does not need to be caught by an exception.
  if ((result == vk::Result::eSuboptimalKHR) || (result == vk::Result::eErrorOutOfDateKHR) || framebufferResized) {
    framebufferResized = false;
    swapchain.recreate(device, context, window);
  } else {
    // There are no other success codes than eSuccess; on any error code, presentKHR already threw an
    // exception.
    assert(result == vk::Result::eSuccess);
  }
  frameIndex = (frameIndex + 1) % MAX_FRAMES_IN_FLIGHT;
}

void Renderer::recordCommandBuffer(FrameData const &frame, uint32_t imageIndex) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;

  commandBuffer.begin({});

  // Before starting rendering, transition the swapchain image to vk::ImageLayout::eColorAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal,
                        {}, // srcAccessMask (no need to wait for previous operations)
                        vk::AccessFlagBits2::eColorAttachmentWrite,         // dstAccessMask
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // dstStage
                        vk::ImageAspectFlagBits::eColor);

  // Transition the multisampled color image to vk::ImageLayout::eColorAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getColorImage().getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);

  // Transition the depth image to vk::ImageLayout::eDepthAttachmentOptimal
  transitionImageLayout(commandBuffer, swapchain.getDepthImage().getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eDepthAttachmentOptimal, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::ImageAspectFlagBits::eDepth);

  vk::ClearValue clearColor = vk::ClearColorValue(0.0f, 0.0f, 0.0f, 1.0f);
  vk::ClearValue clearDepth = vk::ClearDepthStencilValue(1.0f, 0);

  // Color attachment (multisampled) with resolve attachment
  vk::RenderingAttachmentInfo colorAttachmentInfo = {.imageView = swapchain.getColorImage().getImageView(),
                                                     .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                     .resolveMode = vk::ResolveModeFlagBits::eAverage,
                                                     .resolveImageView = swapchain.getImageViews()[imageIndex],
                                                     .resolveImageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     .storeOp = vk::AttachmentStoreOp::eStore,
                                                     .clearValue = clearColor};

  // Depth attachment
  vk::RenderingAttachmentInfo depthAttachmentInfo = {.imageView = swapchain.getDepthImage().getImageView(),
                                                     .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     .storeOp = vk::AttachmentStoreOp::eDontCare,
                                                     .clearValue = clearDepth};

  vk::RenderingInfo renderingInfo = {.renderArea = {.offset = {0, 0}, .extent = swapchain.getExtent()},
                                     .layerCount = 1,
                                     .colorAttachmentCount = 1,
                                     .pColorAttachments = &colorAttachmentInfo,
                                     .pDepthAttachment = &depthAttachmentInfo};

  commandBuffer.beginRendering(renderingInfo);
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getPipeline());
  // Negative height flips Y for Vulkan.
  commandBuffer.setViewport(0, vk::Viewport(0.0f, static_cast<float>(swapchain.getExtent().height),
                                            static_cast<float>(swapchain.getExtent().width),
                                            -static_cast<float>(swapchain.getExtent().height), 0.0f, 1.0f));
  commandBuffer.setScissor(0, vk::Rect2D(vk::Offset2D(0, 0), swapchain.getExtent()));
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 0,
                                   *globalDescriptorSets[frameIndex], nullptr);

  Material const *boundMaterial = nullptr;
  for (DrawItem const &item : frame.drawList) {
    if (!item.mesh || !item.material) {
      continue;
    }
    if (item.material.get() != boundMaterial) {
      commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 1,
                                       item.material->getDescriptorSet(), nullptr);
      boundMaterial = item.material.get();
    }
    commandBuffer.pushConstants<glm::mat4>(*pipeline.getPipelineLayout(), vk::ShaderStageFlagBits::eVertex, 0,
                                           item.model);
    commandBuffer.bindVertexBuffers(0, item.mesh->getVertexBuffer().getBuffer(), {0});
    commandBuffer.bindIndexBuffer(item.mesh->getIndexBuffer().getBuffer(), 0, vk::IndexType::eUint32);
    commandBuffer.drawIndexed(item.mesh->getIndexCount(), 1, 0, 0, 0);
  }
  commandBuffer.endRendering();

  // After rendering, transition the swapchain image to vk::ImageLayout::ePresentSrcKHR
  transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::ePresentSrcKHR,
                        vk::AccessFlagBits2::eColorAttachmentWrite,         // srcAccessMask
                        {},                                                 // dstAccessMask
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
                        vk::PipelineStageFlagBits2::eBottomOfPipe,          // dstStage
                        vk::ImageAspectFlagBits::eColor);
  commandBuffer.end();
}
