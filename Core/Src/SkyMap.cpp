#include "Engine/SkyMap.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <vector>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/ReadFile.hpp"

namespace {

// The pass's thread groups are this many texels on a side (numthreads in the shader).
constexpr uint32_t GROUP_SIZE = 8;

} // namespace

SkyMap::SkyMap(Device const &device, std::filesystem::path const &shaderDirectory,
               vk::raii::DescriptorSetLayout const &globalSetLayout, uint32_t framesInFlight)
    : device(device) {
  // Set 0 is the global one, for the frame's uniforms; set 1 holds the picture to write.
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

  std::vector<char> code = readFile(shaderDirectory / "skymap.spv");
  vk::ShaderModuleCreateInfo moduleInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  vk::raii::ShaderModule shaderModule(device.getDevice(), moduleInfo);
  vk::ComputePipelineCreateInfo pipelineInfo{
      .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *shaderModule, .pName = "skyMapBakeMain"},
      .layout = *pipelineLayout};
  pipeline = vk::raii::Pipeline(device.getDevice(), nullptr, pipelineInfo);

  vk::SamplerCreateInfo samplerInfo{.magFilter = vk::Filter::eLinear,
                                    .minFilter = vk::Filter::eLinear,
                                    .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                    .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                    .maxLod = 0.0f};
  sampler = vk::raii::Sampler(device.getDevice(), samplerInfo);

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
    // Half floats: the glow of the sun is brighter than one.
    Slot slot;
    slot.image = Image(device, WIDTH, HEIGHT, 1, vk::SampleCountFlagBits::e1, vk::Format::eR16G16B16A16Sfloat,
                       vk::ImageTiling::eOptimal, vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled,
                       vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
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

void SkyMap::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet) {
  Slot &slot = slots[frame];

  // The picture is written in full every frame, so what it held is not needed. (The frame slot's last use is finished: its fence was
  // waited on.)
  transitionImageLayout(commandBuffer, slot.image.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, {},
                        vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eNone,
                        vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eColor);

  commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipelineLayout, 0, {globalSet, *slot.set}, nullptr);
  commandBuffer.dispatch((WIDTH + GROUP_SIZE - 1) / GROUP_SIZE, (HEIGHT + GROUP_SIZE - 1) / GROUP_SIZE, 1);

  // What the pass wrote is read by the scene's fragment shaders (the reflections of the water too), which run after it.
  transitionImageLayout(commandBuffer, slot.image.getImage(), vk::ImageLayout::eGeneral, vk::ImageLayout::eGeneral,
                        vk::AccessFlagBits2::eShaderStorageWrite, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::PipelineStageFlagBits2::eComputeShader,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                        vk::ImageAspectFlagBits::eColor);
}
