#include "Engine/AirMap.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/ReadFile.hpp"

namespace {

// The pass's thread groups are this many rays on a side (numthreads in the shader).
constexpr uint32_t GROUP_SIZE = 8;

} // namespace

AirMap::AirMap(Device const &device, std::filesystem::path const &shaderDirectory,
               vk::raii::DescriptorSetLayout const &globalSetLayout, uint32_t framesInFlight)
    : device(device) {
  // Set 0 is the global one; set 1 holds the picture to write.
  vk::DescriptorSetLayoutBinding binding{.binding = 0,
                                         .descriptorType = vk::DescriptorType::eStorageImage,
                                         .descriptorCount = 1,
                                         .stageFlags = vk::ShaderStageFlagBits::eCompute};
  vk::DescriptorSetLayoutCreateInfo layoutInfo{.bindingCount = 1, .pBindings = &binding};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), layoutInfo);

  std::array<vk::DescriptorSetLayout, 2> setLayouts{*globalSetLayout, *setLayout};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{.setLayoutCount = static_cast<uint32_t>(setLayouts.size()),
                                                  .pSetLayouts = setLayouts.data()};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  createPipeline(shaderDirectory, false);

  vk::DescriptorPoolSize poolSize{.type = vk::DescriptorType::eStorageImage, .descriptorCount = framesInFlight};
  vk::DescriptorPoolCreateInfo poolInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                        .maxSets = framesInFlight,
                                        .poolSizeCount = 1,
                                        .pPoolSizes = &poolSize};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), poolInfo);

  std::vector<vk::DescriptorSetLayout> layouts(framesInFlight, *setLayout);
  vk::DescriptorSetAllocateInfo allocInfo{
      .descriptorPool = *descriptorPool, .descriptorSetCount = framesInFlight, .pSetLayouts = layouts.data()};
  std::vector<vk::raii::DescriptorSet> sets = device.getDevice().allocateDescriptorSets(allocInfo);

  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    // Four 8-bit channels (the share is in the first) are what every Vulkan GPU can write as a storage image.
    Slot slot;
    slot.image = Image(device, WIDTH, HEIGHT, 1, vk::SampleCountFlagBits::e1, vk::Format::eR8G8B8A8Unorm,
                       vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
                       vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor, DEPTH,
                       vk::ImageViewType::e2DArray);
    slot.set = std::move(sets[frame]);

    vk::DescriptorImageInfo imageInfo{.imageView = slot.image.getImageView(), .imageLayout = vk::ImageLayout::eGeneral};
    device.getDevice().updateDescriptorSets(
        vk::WriteDescriptorSet{.dstSet = *slot.set,
                               .dstBinding = 0,
                               .dstArrayElement = 0,
                               .descriptorCount = 1,
                               .descriptorType = vk::DescriptorType::eStorageImage,
                               .pImageInfo = &imageInfo},
        {});
    slots.push_back(std::move(slot));
  }
}

void AirMap::createPipeline(std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
  std::vector<char> code = readFile(shaderDirectory / (rayTracingShaders ? "airmap_rt.spv" : "airmap.spv"));
  vk::ShaderModuleCreateInfo moduleInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  vk::raii::ShaderModule shaderModule(device.getDevice(), moduleInfo);
  vk::ComputePipelineCreateInfo pipelineInfo{
      .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *shaderModule, .pName = "airMapBakeMain"},
      .layout = *pipelineLayout};
  pipeline = vk::raii::Pipeline(device.getDevice(), nullptr, pipelineInfo);
}

void AirMap::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet, bool bake) {
  Slot &slot = slots[frame];

  // The picture is written in full every frame, so what it held is not needed: this also puts a picture that was never used in the
  // layout the scene's descriptors say it is in. (The frame slot's last use is finished: its fence was waited on.)
  transitionImageLayout(commandBuffer, slot.image.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, {},
                        vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eNone,
                        vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eColor, DEPTH);
  if (!bake) {
    return;
  }

  commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipelineLayout, 0, {globalSet, *slot.set}, nullptr);
  commandBuffer.dispatch((WIDTH + GROUP_SIZE - 1) / GROUP_SIZE, (HEIGHT + GROUP_SIZE - 1) / GROUP_SIZE, 1);

  // What the pass wrote is read by the scene's and the sky's fragment shaders, which run after it.
  transitionImageLayout(commandBuffer, slot.image.getImage(), vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                        vk::AccessFlagBits2::eShaderStorageWrite, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eComputeShader, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::ImageAspectFlagBits::eColor, DEPTH);
}
