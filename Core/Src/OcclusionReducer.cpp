#include "Engine/OcclusionReducer.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Image.hpp"
#include "Engine/OcclusionBuffer.hpp"

namespace {

// Matches ReduceParams in occlusion.slang.
struct ReduceParams {
  uint32_t inputWidth;
  uint32_t inputHeight;
  uint32_t outputWidth;
  uint32_t outputHeight;
  float depthA;
  float depthB;
};

// The pass's thread groups are this many parts on a side (numthreads in the shader).
constexpr uint32_t GROUP_SIZE = 8;

std::vector<char> readFile(std::filesystem::path const &filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);
  if (!file.is_open()) {
    throw std::runtime_error("failed to open file: " + filename.string());
  }
  std::vector<char> buffer(file.tellg());
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  return buffer;
}

} // namespace

OcclusionReducer::OcclusionReducer(Device const &device, std::filesystem::path const &shaderDirectory,
                                   uint32_t framesInFlight)
    : device(device) {
  // The scene's depth is multisampled and has to be resolved to one sample to be read. Every Vulkan 1.2 GPU can take
  // the first sample; the farthest of them is what an occlusion test wants when the GPU offers it.
  auto properties = device.getPhysicalDevice()
                        .getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceDepthStencilResolveProperties>();
  vk::ResolveModeFlags supportedModes =
      properties.get<vk::PhysicalDeviceDepthStencilResolveProperties>().supportedDepthResolveModes;
  if (supportedModes & vk::ResolveModeFlagBits::eMax) {
    resolveMode = vk::ResolveModeFlagBits::eMax;
  } else if (supportedModes & vk::ResolveModeFlagBits::eSampleZero) {
    resolveMode = vk::ResolveModeFlagBits::eSampleZero;
  } else {
    return;
  }

  std::array<vk::DescriptorSetLayoutBinding, 2> bindings{
      {{.binding = 0,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute},
       {.binding = 1,
        .descriptorType = vk::DescriptorType::eStorageBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eCompute}}};
  vk::DescriptorSetLayoutCreateInfo layoutInfo{.bindingCount = static_cast<uint32_t>(bindings.size()),
                                               .pBindings = bindings.data()};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), layoutInfo);

  vk::PushConstantRange pushRange{
      .stageFlags = vk::ShaderStageFlagBits::eCompute, .offset = 0, .size = sizeof(ReduceParams)};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{
      .setLayoutCount = 1, .pSetLayouts = &*setLayout, .pushConstantRangeCount = 1, .pPushConstantRanges = &pushRange};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  std::vector<char> code = readFile(shaderDirectory / "occlusion.spv");
  vk::ShaderModuleCreateInfo moduleInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  vk::raii::ShaderModule shaderModule(device.getDevice(), moduleInfo);
  vk::ComputePipelineCreateInfo pipelineInfo{
      .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *shaderModule, .pName = "depthReduceMain"},
      .layout = *pipelineLayout};
  pipeline = vk::raii::Pipeline(device.getDevice(), nullptr, pipelineInfo);

  std::array<vk::DescriptorPoolSize, 2> poolSizes{{{.type = vk::DescriptorType::eSampledImage, .descriptorCount = framesInFlight},
                                                   {.type = vk::DescriptorType::eStorageBuffer, .descriptorCount = framesInFlight}}};
  vk::DescriptorPoolCreateInfo poolInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                        .maxSets = framesInFlight,
                                        .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                                        .pPoolSizes = poolSizes.data()};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), poolInfo);

  std::vector<vk::DescriptorSetLayout> layouts(framesInFlight, *setLayout);
  vk::DescriptorSetAllocateInfo allocInfo{
      .descriptorPool = *descriptorPool, .descriptorSetCount = framesInFlight, .pSetLayouts = layouts.data()};
  std::vector<vk::raii::DescriptorSet> sets = device.getDevice().allocateDescriptorSets(allocInfo);

  constexpr auto hostVisible = vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent;
  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    Slot slot;
    slot.buffer = Buffer(device, sizeof(float) * OcclusionBuffer::WIDTH * OcclusionBuffer::HEIGHT,
                         vk::BufferUsageFlagBits::eStorageBuffer, hostVisible);
    slot.buffer.map();
    slot.set = std::move(sets[frame]);
    slots.push_back(std::move(slot));
  }
  supported = true;
}

void OcclusionReducer::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::Image depthImage,
                              vk::ImageView depthView, vk::Extent2D extent, glm::mat4 const &viewProjection,
                              glm::mat4 const &projection) {
  Slot &slot = slots[frame];

  // The scene pass has resolved its depth into the image: from now on it is read, by this shader.
  transitionImageLayout(commandBuffer, depthImage, vk::ImageLayout::eDepthAttachmentOptimal,
                        vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                        vk::AccessFlagBits2::eDepthStencilAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eAllGraphics,
                        vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eDepth);

  // This slot's last use is finished (its fence was waited on), and the depth image may be a new one since then, so its
  // descriptors can be pointed at the current image.
  vk::DescriptorImageInfo imageInfo{.imageView = depthView, .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
  vk::DescriptorBufferInfo bufferInfo{.buffer = slot.buffer.getBuffer(), .offset = 0, .range = VK_WHOLE_SIZE};
  device.getDevice().updateDescriptorSets(
      {vk::WriteDescriptorSet{.dstSet = *slot.set,
                              .dstBinding = 0,
                              .dstArrayElement = 0,
                              .descriptorCount = 1,
                              .descriptorType = vk::DescriptorType::eSampledImage,
                              .pImageInfo = &imageInfo},
       vk::WriteDescriptorSet{.dstSet = *slot.set,
                              .dstBinding = 1,
                              .dstArrayElement = 0,
                              .descriptorCount = 1,
                              .descriptorType = vk::DescriptorType::eStorageBuffer,
                              .pBufferInfo = &bufferInfo}},
      {});

  ReduceParams params{.inputWidth = extent.width,
                      .inputHeight = extent.height,
                      .outputWidth = OcclusionBuffer::WIDTH,
                      .outputHeight = OcclusionBuffer::HEIGHT,
                      .depthA = projection[2][2],
                      .depthB = projection[3][2]};
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipelineLayout, 0, *slot.set, nullptr);
  commandBuffer.pushConstants<ReduceParams>(*pipelineLayout, vk::ShaderStageFlagBits::eCompute, 0, params);
  commandBuffer.dispatch((OcclusionBuffer::WIDTH + GROUP_SIZE - 1) / GROUP_SIZE,
                         (OcclusionBuffer::HEIGHT + GROUP_SIZE - 1) / GROUP_SIZE, 1);

  // What the shader wrote is for the CPU to read once the frame's fence is signalled.
  vk::MemoryBarrier2 toHost{.srcStageMask = vk::PipelineStageFlagBits2::eComputeShader,
                            .srcAccessMask = vk::AccessFlagBits2::eShaderStorageWrite,
                            .dstStageMask = vk::PipelineStageFlagBits2::eHost,
                            .dstAccessMask = vk::AccessFlagBits2::eHostRead};
  commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &toHost});

  slot.viewProjection = viewProjection;
  slot.pending = true;
}

bool OcclusionReducer::read(uint32_t frame, std::vector<float> &distances, glm::mat4 &viewProjection) {
  if (!supported) {
    return false;
  }
  Slot &slot = slots[frame];
  if (!slot.pending) {
    return false;
  }
  slot.pending = false;
  distances.resize(static_cast<std::size_t>(OcclusionBuffer::WIDTH) * OcclusionBuffer::HEIGHT);
  std::memcpy(distances.data(), slot.buffer.map(), distances.size() * sizeof(float));
  viewProjection = slot.viewProjection;
  return true;
}
