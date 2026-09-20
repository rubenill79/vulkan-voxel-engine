#include "Engine/Renderer.hpp"

#include <algorithm>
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

#include "Engine/Image.hpp"

namespace {

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;
constexpr uint32_t MAX_MATERIALS = 1024;
// The per-frame draw buffers start with room for this many draws and double when they fill up.
constexpr uint32_t MIN_DRAW_CAPACITY = 1024;

// Matches GlobalUniforms in the shader. The lights are vec4s (w unused) so that the layout is the same under
// every packing rule.
struct GlobalUniforms {
  alignas(16) glm::mat4 view;
  alignas(16) glm::mat4 proj;
  alignas(16) glm::vec4 sunDirection;
  alignas(16) glm::vec4 sunColor;
  alignas(16) glm::vec4 ambientColor;
  alignas(16) glm::mat4 sunViewProjection;
  // x: how far to push a surface along its normal before looking it up in the shadow map (world units),
  // y: the size of a shadow map texel in texture coordinates, z: a depth bias (in the map's 0 to 1 depth
  // units), w: 1 if the sun casts shadows.
  alignas(16) glm::vec4 shadowParams;
};

// How far along its normal, in shadow map texels, a surface is moved before the shadow lookup, and how much
// closer to the sun, in texels' worth of depth, it is pushed. Both fight shadow acne.
constexpr float SHADOW_NORMAL_OFFSET_TEXELS = 1.5f;
constexpr float SHADOW_DEPTH_BIAS_TEXELS = 1.0f;
constexpr uint32_t NO_BATCH = UINT32_MAX;

} // namespace

Renderer::Renderer(Window const &window, Context const &context, Device const &device,
                   std::filesystem::path const &shaderDirectory, uint32_t shadowMapSize)
    : window(window), context(context), device(device), shadowMapSize(shadowMapSize),
      swapchain(device, context, window), pipeline(device, swapchain, shaderDirectory), meshPool(device, MAX_FRAMES_IN_FLIGHT + 1) {
  maxDrawIndirectCount = device.getPhysicalDevice().getProperties().limits.maxDrawIndirectCount;
  createDescriptorPool();
  createGlobalUniforms();
  createSyncObjects();
  createTimestampQueries();
}

Renderer::~Renderer() {
  device.waitIdle();
}

void Renderer::createDescriptorPool() {
  std::array<vk::DescriptorPoolSize, 2> poolSize{
      {{.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = MAX_FRAMES_IN_FLIGHT},
       {.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = MAX_MATERIALS + MAX_FRAMES_IN_FLIGHT}}};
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
    shadowMaps.emplace_back(device, shadowMapSize);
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

    // The shadow map is left in this layout by the shadow pass, before the scene samples it.
    vk::DescriptorImageInfo shadowInfo{.sampler = shadowMaps[i].getSampler(),
                                       .imageView = shadowMaps[i].getImageView(),
                                       .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
    vk::WriteDescriptorSet shadowWrite{.dstSet = *globalDescriptorSets[i],
                                       .dstBinding = 1,
                                       .dstArrayElement = 0,
                                       .descriptorCount = 1,
                                       .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                       .pImageInfo = &shadowInfo};
    device.getDevice().updateDescriptorSets({descriptorWrite, shadowWrite}, {});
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

void Renderer::createTimestampQueries() {
  vk::PhysicalDeviceProperties properties = device.getPhysicalDevice().getProperties();
  std::vector<vk::QueueFamilyProperties> queueFamilies = device.getPhysicalDevice().getQueueFamilyProperties();
  uint32_t validBits = queueFamilies[device.getQueueFamilyIndex()].timestampValidBits;
  if (validBits == 0) {
    return;
  }

  timestampPeriodMs = properties.limits.timestampPeriod * 1e-6f;
  timestampMask = validBits >= 64 ? ~uint64_t{0} : (uint64_t{1} << validBits) - 1;

  // Two timestamps (start and end of the frame's commands) per frame in flight.
  vk::QueryPoolCreateInfo queryPoolInfo{.queryType = vk::QueryType::eTimestamp, .queryCount = 2 * MAX_FRAMES_IN_FLIGHT};
  timestampQueryPool = vk::raii::QueryPool(device.getDevice(), queryPoolInfo);
  timestampsSupported = true;
}

std::shared_ptr<Material> Renderer::createMaterial(std::shared_ptr<Texture const> texture) const {
  return std::make_shared<Material>(device, descriptorPool, pipeline.getMaterialSetLayout(), std::move(texture));
}

std::shared_ptr<Mesh> Renderer::createMesh(MeshData const &data) {
  return std::make_shared<Mesh>(meshPool, data);
}

void Renderer::setLighting(Lighting const &newLighting) {
  lighting = newLighting;
  // A zero-length direction would turn every normalized dot product into NaN; keep the sun overhead instead.
  float length = glm::length(lighting.sunDirection);
  sunDirection = length > 1e-6f ? lighting.sunDirection / length : glm::vec3(0.0f, 0.0f, 1.0f);
}

void Renderer::readGpuTime(FrameData &frame) {
  if (!frame.timestampsPending) {
    return;
  }
  frame.timestampsPending = false;

  auto [queryResult, timestamps] = timestampQueryPool.getResults<uint64_t>(
      frameIndex * 2, 2, 2 * sizeof(uint64_t), sizeof(uint64_t), vk::QueryResultFlagBits::e64);
  if (queryResult == vk::Result::eSuccess) {
    stats.gpuMs = static_cast<float>((timestamps[1] - timestamps[0]) & timestampMask) * timestampPeriodMs;
  }
}

void Renderer::render(std::vector<DrawItem> &drawList, glm::mat4 const &view, glm::mat4 const &proj,
                      SunShadow const &shadow) {
  using Clock = std::chrono::steady_clock;
  auto elapsedMs = [](Clock::time_point from, Clock::time_point to) {
    return std::chrono::duration<float, std::milli>(to - from).count();
  };

  vk::raii::Device const &vulkanDevice = device.getDevice();
  FrameData &frame = frames[frameIndex];

  // Note: the fence, present-complete semaphore and command buffer are per frame in flight (indexed by
  // frameIndex), while renderFinishedSemaphores is indexed by imageIndex
  auto fenceWaitStart = Clock::now();
  auto fenceResult = vulkanDevice.waitForFences(*frame.inFlightFence, vk::True, UINT64_MAX);
  if (fenceResult != vk::Result::eSuccess) {
    throw std::runtime_error("failed to wait for fence!");
  }
  stats.fenceWaitMs = elapsedMs(fenceWaitStart, Clock::now());

  // The fence is signaled, so the timestamps this slot wrote last time are ready.
  readGpuTime(frame);

  auto acquireStart = Clock::now();
  auto [result, imageIndex] =
      swapchain.getSwapChain().acquireNextImage(UINT64_MAX, *frame.presentCompleteSemaphore, nullptr);
  stats.acquireWaitMs = elapsedMs(acquireStart, Clock::now());

  // Due to VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS being defined, eErrorOutOfDateKHR can be
  // checked as a result here and does not need to be caught by an exception.
  if (result == vk::Result::eErrorOutOfDateKHR) {
    debugVertices.clear();
    swapchain.recreate(device, context, window);
    return;
  }
  // On other success codes than eSuccess and eSuboptimalKHR we just throw an exception.
  // On any error code, aquireNextImage already threw an exception.
  if (result != vk::Result::eSuccess && result != vk::Result::eSuboptimalKHR) {
    assert(result == vk::Result::eTimeout || result == vk::Result::eNotReady);
    throw std::runtime_error("failed to acquire swap chain image!");
  }

  auto recordStart = Clock::now();

  // The fence wait above means the GPU is done with the previous use of this frame slot, so its old
  // draw list (and the meshes/materials it kept alive) can go now. The swap hands the caller the old
  // list's memory back, and this frame's items take its place.
  frame.drawList.clear();
  std::swap(frame.drawList, drawList);

  sunShadow = shadow;
  GlobalUniforms uniforms{
      .view = view,
      .proj = proj,
      .sunDirection = glm::vec4(sunDirection, 0.0f),
      .sunColor = glm::vec4(lighting.sunColor, 0.0f),
      .ambientColor = glm::vec4(lighting.ambientColor, 0.0f),
      .sunViewProjection = shadow.viewProjection,
      .shadowParams = glm::vec4(shadow.texelSize * SHADOW_NORMAL_OFFSET_TEXELS,
                                1.0f / static_cast<float>(shadowMapSize),
                                shadow.texelSize * SHADOW_DEPTH_BIAS_TEXELS / shadow.depthRange,
                                shadow.enabled ? 1.0f : 0.0f)};
  std::memcpy(globalUniformBuffers[frameIndex].map(), &uniforms, sizeof(uniforms));

  // Only reset the fence if we are submitting work
  vulkanDevice.resetFences(*frame.inFlightFence);

  frame.commandBuffer.reset();
  recordCommandBuffer(frame, imageIndex);
  // The overlay's share was measured on its own inside recordCommandBuffer(); what is left is the scene.
  stats.recordMs = elapsedMs(recordStart, Clock::now()) - stats.overlayMs;

  auto presentStart = Clock::now();
  vk::PipelineStageFlags waitDestinationStageMask(vk::PipelineStageFlagBits::eColorAttachmentOutput);
  const vk::SubmitInfo submitInfo{.waitSemaphoreCount = 1,
                                  .pWaitSemaphores = &*frame.presentCompleteSemaphore,
                                  .pWaitDstStageMask = &waitDestinationStageMask,
                                  .commandBufferCount = 1,
                                  .pCommandBuffers = &*frame.commandBuffer,
                                  .signalSemaphoreCount = 1,
                                  .pSignalSemaphores = &*renderFinishedSemaphores[imageIndex]};
  device.getQueue().submit(submitInfo, *frame.inFlightFence);
  frame.timestampsPending = timestampsSupported;
  meshPool.endFrame();

  const vk::PresentInfoKHR presentInfoKHR{.waitSemaphoreCount = 1,
                                          .pWaitSemaphores = &*renderFinishedSemaphores[imageIndex],
                                          .swapchainCount = 1,
                                          .pSwapchains = &*swapchain.getSwapChain(),
                                          .pImageIndices = &imageIndex};
  result = device.getQueue().presentKHR(presentInfoKHR);
  stats.presentMs = elapsedMs(presentStart, Clock::now());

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

void Renderer::buildDraws(FrameData &frame) {
  batches.clear();
  translucentBatches.clear();
  shadowBatches.clear();
  placements.clear();
  placements.reserve(frame.drawList.size());

  // Group the draw items into batches that share a material and a pool page (in the shadow pass: only a
  // page), and count each batch's items. Consecutive items almost always share a batch, so the previous
  // one is tried first.
  auto findBatch = [](std::vector<Batch> &list, size_t &last, Material const *material, uint32_t page) {
    auto matches = [&](Batch const &batch) { return batch.material == material && batch.page == page; };
    if (!list.empty() && matches(list[last])) {
      return static_cast<uint32_t>(last);
    }
    auto found = std::ranges::find_if(list, matches);
    if (found == list.end()) {
      list.push_back(Batch{.material = material, .page = page, .firstCommand = 0, .commandCount = 0});
      found = list.end() - 1;
    }
    last = static_cast<size_t>(found - list.begin());
    return static_cast<uint32_t>(last);
  };

  size_t lastMainBatch = 0;
  size_t lastTranslucentBatch = 0;
  size_t lastShadowBatch = 0;
  uint32_t slotCount = 0;
  uint32_t mainCount = 0;
  uint32_t translucentCount = 0;
  uint32_t shadowCount = 0;
  for (DrawItem const &item : frame.drawList) {
    ItemPlacement placement{NO_BATCH, NO_BATCH, NO_BATCH, NO_BATCH};
    if (item.mesh) {
      uint32_t page = item.mesh->getPage();
      if ((item.passes & DRAW_MAIN) && item.material) {
        placement.mainBatch = findBatch(batches, lastMainBatch, item.material.get(), page);
        ++batches[placement.mainBatch].commandCount;
        ++mainCount;
      }
      if ((item.passes & DRAW_TRANSLUCENT) && item.material) {
        placement.translucentBatch = findBatch(translucentBatches, lastTranslucentBatch, item.material.get(), page);
        ++translucentBatches[placement.translucentBatch].commandCount;
        ++translucentCount;
      }
      if ((item.passes & DRAW_SHADOW) && sunShadow.enabled) {
        placement.shadowBatch = findBatch(shadowBatches, lastShadowBatch, nullptr, page);
        ++shadowBatches[placement.shadowBatch].commandCount;
        ++shadowCount;
      }
      if (placement.mainBatch != NO_BATCH || placement.translucentBatch != NO_BATCH ||
          placement.shadowBatch != NO_BATCH) {
        placement.slot = slotCount++;
      }
    }
    placements.push_back(placement);
  }

  stats.drawCalls = 0;
  stats.meshesDrawn = mainCount + translucentCount;
  stats.triangles = 0;
  stats.shadowDrawCalls = 0;
  stats.shadowMeshes = shadowCount;
  stats.shadowTriangles = 0;
  if (slotCount == 0) {
    return;
  }

  // Every batch gets a contiguous run of the frame's draw commands: the opaque ones first, then the
  // translucent, then the shadow pass's. commandCount is reused as the running fill position below, and ends
  // up as the batch's size again.
  uint32_t nextCommand = 0;
  for (auto *list : {&batches, &translucentBatches, &shadowBatches}) {
    for (Batch &batch : *list) {
      batch.firstCommand = nextCommand;
      nextCommand += batch.commandCount;
      batch.commandCount = 0;
    }
  }

  // The fence wait means the GPU is done with this frame slot's buffers, so they can be replaced. There are
  // never more instance slots than draw commands.
  uint32_t commandCount = mainCount + translucentCount + shadowCount;
  if (commandCount > frame.drawCapacity) {
    uint32_t capacity = std::max({commandCount, frame.drawCapacity * 2, MIN_DRAW_CAPACITY});
    constexpr auto hostVisible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
    frame.indirectBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(vk::DrawIndexedIndirectCommand),
                                  vk::BufferUsageFlagBits::eIndirectBuffer, hostVisible);
    frame.instanceBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(InstanceData),
                                  vk::BufferUsageFlagBits::eVertexBuffer, hostVisible);
    frame.drawCapacity = capacity;
  }

  auto *commands = static_cast<vk::DrawIndexedIndirectCommand *>(frame.indirectBuffer.map());
  auto *instances = static_cast<InstanceData *>(frame.instanceBuffer.map());
  for (size_t i = 0; i < frame.drawList.size(); ++i) {
    ItemPlacement const &placement = placements[i];
    if (placement.slot == NO_BATCH) {
      continue;
    }
    DrawItem const &item = frame.drawList[i];
    instances[placement.slot].model = item.model;

    // A draw's firstInstance picks its element of the instance buffer, so both passes' commands for an item
    // name the same slot.
    auto writeCommand = [&](Batch &batch) {
      commands[batch.firstCommand + batch.commandCount++] =
          vk::DrawIndexedIndirectCommand{.indexCount = item.mesh->getIndexCount(),
                                         .instanceCount = 1,
                                         .firstIndex = item.mesh->getFirstIndex(),
                                         .vertexOffset = static_cast<int32_t>(item.mesh->getFirstVertex()),
                                         .firstInstance = placement.slot};
    };
    if (placement.mainBatch != NO_BATCH) {
      writeCommand(batches[placement.mainBatch]);
      stats.triangles += item.mesh->getIndexCount() / 3;
    }
    if (placement.translucentBatch != NO_BATCH) {
      writeCommand(translucentBatches[placement.translucentBatch]);
      stats.triangles += item.mesh->getIndexCount() / 3;
    }
    if (placement.shadowBatch != NO_BATCH) {
      writeCommand(shadowBatches[placement.shadowBatch]);
      stats.shadowTriangles += item.mesh->getIndexCount() / 3;
    }
  }
}

void Renderer::uploadDebugLines(FrameData &frame) {
  frame.debugVertexCount = static_cast<uint32_t>(debugVertices.size());
  if (debugVertices.empty()) {
    return;
  }
  // The fence wait means the GPU is done with this frame slot's buffer, so it can be replaced.
  if (frame.debugVertexCount > frame.debugCapacity) {
    uint32_t capacity = std::max(frame.debugVertexCount, frame.debugCapacity * 2);
    frame.debugBuffer = Buffer(device, vk::DeviceSize{capacity} * sizeof(DebugLineVertex),
                               vk::BufferUsageFlagBits::eVertexBuffer,
                               vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    frame.debugCapacity = capacity;
  }
  std::memcpy(frame.debugBuffer.map(), debugVertices.data(), debugVertices.size() * sizeof(DebugLineVertex));
  debugVertices.clear();
}

void Renderer::recordShadowPass(FrameData const &frame) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  ShadowMap const &shadowMap = shadowMaps[frameIndex];

  // Nothing of this frame slot's previous use is still running (its fence was waited on), so the old contents
  // can be discarded.
  transitionImageLayout(commandBuffer, shadowMap.getImage(), vk::ImageLayout::eUndefined,
                        vk::ImageLayout::eDepthAttachmentOptimal, {}, vk::AccessFlagBits2::eDepthStencilAttachmentWrite,
                        vk::PipelineStageFlagBits2::eTopOfPipe,
                        vk::PipelineStageFlagBits2::eEarlyFragmentTests | vk::PipelineStageFlagBits2::eLateFragmentTests,
                        vk::ImageAspectFlagBits::eDepth);

  vk::RenderingAttachmentInfo depthAttachmentInfo = {.imageView = shadowMap.getImageView(),
                                                     .imageLayout = vk::ImageLayout::eDepthAttachmentOptimal,
                                                     .loadOp = vk::AttachmentLoadOp::eClear,
                                                     .storeOp = vk::AttachmentStoreOp::eStore,
                                                     .clearValue = vk::ClearDepthStencilValue(1.0f, 0)};
  vk::Extent2D extent{shadowMap.getSize(), shadowMap.getSize()};
  vk::RenderingInfo renderingInfo = {.renderArea = {.offset = {0, 0}, .extent = extent},
                                     .layerCount = 1,
                                     .colorAttachmentCount = 0,
                                     .pDepthAttachment = &depthAttachmentInfo};
  commandBuffer.beginRendering(renderingInfo);

  if (!shadowBatches.empty()) {
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getShadowPipeline());
    // Unlike the scene, the shadow map isn't drawn with a flipped viewport: the shader turns clip space into
    // texture coordinates the same way this maps it to texels.
    commandBuffer.setViewport(0, vk::Viewport(0.0f, 0.0f, static_cast<float>(extent.width),
                                              static_cast<float>(extent.height), 0.0f, 1.0f));
    commandBuffer.setScissor(0, vk::Rect2D(vk::Offset2D(0, 0), extent));
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 0,
                                     *globalDescriptorSets[frameIndex], nullptr);

    for (Batch const &batch : shadowBatches) {
      std::array<vk::Buffer, 2> vertexBuffers = {meshPool.getVertexBuffer(batch.page),
                                                 frame.instanceBuffer.getBuffer()};
      std::array<vk::DeviceSize, 2> vertexOffsets = {0, 0};
      commandBuffer.bindVertexBuffers(0, vertexBuffers, vertexOffsets);
      commandBuffer.bindIndexBuffer(meshPool.getIndexBuffer(batch.page), 0, vk::IndexType::eUint32);
      for (uint32_t drawn = 0; drawn < batch.commandCount; drawn += maxDrawIndirectCount) {
        uint32_t count = std::min(batch.commandCount - drawn, maxDrawIndirectCount);
        commandBuffer.drawIndexedIndirect(
            frame.indirectBuffer.getBuffer(),
            vk::DeviceSize{batch.firstCommand + drawn} * sizeof(vk::DrawIndexedIndirectCommand), count,
            sizeof(vk::DrawIndexedIndirectCommand));
        stats.shadowDrawCalls++;
      }
    }
  }
  commandBuffer.endRendering();

  // The scene's fragment shader samples the map next.
  transitionImageLayout(commandBuffer, shadowMap.getImage(), vk::ImageLayout::eDepthAttachmentOptimal,
                        vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite, vk::AccessFlagBits2::eShaderRead,
                        vk::PipelineStageFlagBits2::eLateFragmentTests, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::ImageAspectFlagBits::eDepth);
}

void Renderer::recordBatches(FrameData const &frame, std::vector<Batch> const &list) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;
  Material const *boundMaterial = nullptr;
  for (Batch const &batch : list) {
    if (batch.material != boundMaterial) {
      commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipeline.getPipelineLayout(), 1,
                                       batch.material->getDescriptorSet(), nullptr);
      boundMaterial = batch.material;
    }
    // The page's vertices at binding 0, this frame's per-draw data at binding 1.
    std::array<vk::Buffer, 2> vertexBuffers = {meshPool.getVertexBuffer(batch.page), frame.instanceBuffer.getBuffer()};
    std::array<vk::DeviceSize, 2> vertexOffsets = {0, 0};
    commandBuffer.bindVertexBuffers(0, vertexBuffers, vertexOffsets);
    commandBuffer.bindIndexBuffer(meshPool.getIndexBuffer(batch.page), 0, vk::IndexType::eUint32);

    // One indirect draw call draws the batch's meshes (more only if the device limits how many one call may draw).
    for (uint32_t drawn = 0; drawn < batch.commandCount; drawn += maxDrawIndirectCount) {
      uint32_t count = std::min(batch.commandCount - drawn, maxDrawIndirectCount);
      commandBuffer.drawIndexedIndirect(frame.indirectBuffer.getBuffer(),
                                        vk::DeviceSize{batch.firstCommand + drawn} * sizeof(vk::DrawIndexedIndirectCommand),
                                        count, sizeof(vk::DrawIndexedIndirectCommand));
      stats.drawCalls++;
    }
  }
}

void Renderer::recordCommandBuffer(FrameData &frame, uint32_t imageIndex) {
  vk::raii::CommandBuffer const &commandBuffer = frame.commandBuffer;

  buildDraws(frame);
  uploadDebugLines(frame);

  commandBuffer.begin({});

  if (timestampsSupported) {
    commandBuffer.resetQueryPool(*timestampQueryPool, frameIndex * 2, 2);
    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits::eTopOfPipe, *timestampQueryPool, frameIndex * 2);
  }

  // Copy the meshes created since the last frame into the pool before anything draws them.
  meshPool.recordUploads(commandBuffer);

  recordShadowPass(frame);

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

  vk::ClearValue clearColor = vk::ClearColorValue(lighting.skyColor.r, lighting.skyColor.g, lighting.skyColor.b, 1.0f);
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

  stats.overlayMs = 0.0f;
  recordBatches(frame, batches);
  if (!translucentBatches.empty()) {
    // See-through surfaces go on top of everything opaque. The dynamic viewport and scissor and the bound
    // descriptor sets carry over: the layouts are the same.
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getTranslucentPipeline());
    recordBatches(frame, translucentBatches);
  }
  if (frame.debugVertexCount > 0) {
    // Debug lines go on top of everything. The bound descriptor set 0 (the camera) carries over.
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline.getLinePipeline());
    commandBuffer.setDepthTestEnable(debugLineDepthTest ? vk::True : vk::False);
    commandBuffer.bindVertexBuffers(0, frame.debugBuffer.getBuffer(), vk::DeviceSize{0});
    commandBuffer.draw(frame.debugVertexCount, 1, 0, 0);
  }
  commandBuffer.endRendering();

  if (overlay) {
    auto overlayStart = std::chrono::steady_clock::now();

    // The scene pass resolved into the swapchain image; the overlay pass loads it, so the resolve's
    // writes must be visible to the overlay's attachment reads and writes.
    transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eColorAttachmentOptimal,
                          vk::ImageLayout::eColorAttachmentOptimal, vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                          vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);

    vk::RenderingAttachmentInfo overlayColorAttachmentInfo = {.imageView = swapchain.getImageViews()[imageIndex],
                                                              .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                                              .loadOp = vk::AttachmentLoadOp::eLoad,
                                                              .storeOp = vk::AttachmentStoreOp::eStore};
    vk::RenderingInfo overlayRenderingInfo = {.renderArea = {.offset = {0, 0}, .extent = swapchain.getExtent()},
                                              .layerCount = 1,
                                              .colorAttachmentCount = 1,
                                              .pColorAttachments = &overlayColorAttachmentInfo};
    commandBuffer.beginRendering(overlayRenderingInfo);
    overlay(*commandBuffer);
    commandBuffer.endRendering();

    stats.overlayMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - overlayStart).count();
  }

  // After rendering, transition the swapchain image to vk::ImageLayout::ePresentSrcKHR
  transitionImageLayout(commandBuffer, swapchain.getImages()[imageIndex], vk::ImageLayout::eColorAttachmentOptimal,
                        vk::ImageLayout::ePresentSrcKHR,
                        vk::AccessFlagBits2::eColorAttachmentWrite,         // srcAccessMask
                        {},                                                 // dstAccessMask
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, // srcStage
                        vk::PipelineStageFlagBits2::eBottomOfPipe,          // dstStage
                        vk::ImageAspectFlagBits::eColor);

  if (timestampsSupported) {
    commandBuffer.writeTimestamp(vk::PipelineStageFlagBits::eBottomOfPipe, *timestampQueryPool, frameIndex * 2 + 1);
  }
  commandBuffer.end();
}
