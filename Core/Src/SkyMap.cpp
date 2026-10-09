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

// A cube map has six faces, which are the layers of its image.
constexpr uint32_t FACES = 6;

// The sky cube's levels and the irradiance cube are written as storage images, one binding each.
constexpr uint32_t STORAGE_IMAGES = SkyMap::LEVELS + 1;

// Half floats: the glow of the sun is brighter than one.
constexpr vk::Format FORMAT = vk::Format::eR16G16B16A16Sfloat;

// The filtering pass has a group of threads for each texel of the sky cube's levels after the first, and of the irradiance cube (see skyFilterMain).
constexpr uint32_t filterGroups() {
  uint32_t count = FACES * SkyMap::IRRADIANCE_SIZE * SkyMap::IRRADIANCE_SIZE;
  for (uint32_t level = 1; level < SkyMap::LEVELS; ++level) {
    uint32_t const size = SkyMap::SIZE >> level;
    count += FACES * size * size;
  }
  return count;
}

} // namespace

SkyMap::SkyMap(Device const &device, std::filesystem::path const &shaderDirectory,
               vk::raii::DescriptorSetLayout const &globalSetLayout, uint32_t framesInFlight)
    : device(device) {
  // Set 0 is the global one, for the frame's uniforms; set 1 holds the images to write.
  std::array<vk::DescriptorSetLayoutBinding, STORAGE_IMAGES> bindings;
  for (uint32_t i = 0; i < STORAGE_IMAGES; ++i) {
    bindings[i] = vk::DescriptorSetLayoutBinding{
        .binding = i, .descriptorType = vk::DescriptorType::eStorageImage, .descriptorCount = 1, .stageFlags = vk::ShaderStageFlagBits::eCompute};
  }
  vk::DescriptorSetLayoutCreateInfo layoutInfo{.bindingCount = static_cast<uint32_t>(bindings.size()), .pBindings = bindings.data()};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), layoutInfo);

  std::array<vk::DescriptorSetLayout, 2> setLayouts{*globalSetLayout, *setLayout};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{.setLayoutCount = static_cast<uint32_t>(setLayouts.size()),
                                                  .pSetLayouts = setLayouts.data()};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  std::vector<char> code = readFile(shaderDirectory / "skymap.spv");
  vk::ShaderModuleCreateInfo moduleInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  vk::raii::ShaderModule shaderModule(device.getDevice(), moduleInfo);
  vk::ComputePipelineCreateInfo pipelineInfo{
      .stage = {.stage = vk::ShaderStageFlagBits::eCompute, .module = *shaderModule, .pName = "skyBakeMain"},
      .layout = *pipelineLayout};
  pipeline = vk::raii::Pipeline(device.getDevice(), nullptr, pipelineInfo);
  pipelineInfo.stage.pName = "skyFilterMain";
  filterPipeline = vk::raii::Pipeline(device.getDevice(), nullptr, pipelineInfo);

  vk::SamplerCreateInfo samplerInfo{.magFilter = vk::Filter::eLinear,
                                    .minFilter = vk::Filter::eLinear,
                                    .mipmapMode = vk::SamplerMipmapMode::eLinear,
                                    .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                    .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                    .maxLod = static_cast<float>(LEVELS - 1)};
  sampler = vk::raii::Sampler(device.getDevice(), samplerInfo);

  vk::DescriptorPoolSize poolSize{.type = vk::DescriptorType::eStorageImage, .descriptorCount = framesInFlight * STORAGE_IMAGES};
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
    Slot slot;
    slot.sky = Image(device, SIZE, SIZE, LEVELS, vk::SampleCountFlagBits::e1, FORMAT, vk::ImageTiling::eOptimal,
                     vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                     vk::ImageAspectFlagBits::eColor, FACES, vk::ImageViewType::eCube, vk::ImageCreateFlagBits::eCubeCompatible);
    slot.irradiance = Image(device, IRRADIANCE_SIZE, IRRADIANCE_SIZE, 1, vk::SampleCountFlagBits::e1, FORMAT, vk::ImageTiling::eOptimal,
                            vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                            vk::ImageAspectFlagBits::eColor, FACES, vk::ImageViewType::eCube, vk::ImageCreateFlagBits::eCubeCompatible);
    slot.set = std::move(sets[frame]);

    // The pass writes each level of the sky cube and the irradiance cube through a view of its own, as an array of the six faces.
    for (uint32_t i = 0; i < STORAGE_IMAGES; ++i) {
      bool const irradiance = i == LEVELS;
      vk::ImageViewCreateInfo viewInfo{.image = irradiance ? slot.irradiance.getImage() : slot.sky.getImage(),
                                       .viewType = vk::ImageViewType::e2DArray,
                                       .format = FORMAT,
                                       .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                            .baseMipLevel = irradiance ? 0u : i,
                                                            .levelCount = 1,
                                                            .baseArrayLayer = 0,
                                                            .layerCount = FACES}};
      slot.storageViews.emplace_back(device.getDevice(), viewInfo);
    }
    std::array<vk::DescriptorImageInfo, STORAGE_IMAGES> imageInfos;
    std::array<vk::WriteDescriptorSet, STORAGE_IMAGES> writes;
    for (uint32_t i = 0; i < STORAGE_IMAGES; ++i) {
      imageInfos[i] = vk::DescriptorImageInfo{.imageView = *slot.storageViews[i], .imageLayout = vk::ImageLayout::eGeneral};
      writes[i] = vk::WriteDescriptorSet{.dstSet = *slot.set,
                                         .dstBinding = i,
                                         .dstArrayElement = 0,
                                         .descriptorCount = 1,
                                         .descriptorType = vk::DescriptorType::eStorageImage,
                                         .pImageInfo = &imageInfos[i]};
    }
    device.getDevice().updateDescriptorSets(writes, {});
    slots.push_back(std::move(slot));
  }
}

void SkyMap::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::DescriptorSet globalSet) {
  Slot &slot = slots[frame];

  // The cubes are written in full every frame, so what they held is not needed. (The frame slot's last use is finished: its fence was waited on.)
  auto barrier = [&](vk::Image image, uint32_t levels, vk::ImageLayout oldLayout, vk::AccessFlags2 srcAccess, vk::AccessFlags2 dstAccess,
                     vk::PipelineStageFlags2 srcStage, vk::PipelineStageFlags2 dstStage) {
    return vk::ImageMemoryBarrier2{.srcStageMask = srcStage,
                                   .srcAccessMask = srcAccess,
                                   .dstStageMask = dstStage,
                                   .dstAccessMask = dstAccess,
                                   .oldLayout = oldLayout,
                                   .newLayout = vk::ImageLayout::eGeneral,
                                   .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                                   .image = image,
                                   .subresourceRange = {.aspectMask = vk::ImageAspectFlagBits::eColor,
                                                        .baseMipLevel = 0,
                                                        .levelCount = levels,
                                                        .baseArrayLayer = 0,
                                                        .layerCount = FACES}};
  };
  auto submit = [&](std::array<vk::ImageMemoryBarrier2, 2> const &barriers) {
    commandBuffer.pipelineBarrier2(vk::DependencyInfo{.imageMemoryBarrierCount = static_cast<uint32_t>(barriers.size()), .pImageMemoryBarriers = barriers.data()});
  };
  submit({barrier(slot.sky.getImage(), LEVELS, vk::ImageLayout::eUndefined, {}, vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eNone,
                  vk::PipelineStageFlagBits2::eComputeShader),
          barrier(slot.irradiance.getImage(), 1, vk::ImageLayout::eUndefined, {}, vk::AccessFlagBits2::eShaderStorageWrite, vk::PipelineStageFlagBits2::eNone,
                  vk::PipelineStageFlagBits2::eComputeShader)});

  // The first level of the sky cube, then the other levels and the irradiance cube (they write other levels and another image: no barrier between).
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pipelineLayout, 0, {globalSet, *slot.set}, nullptr);
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *pipeline);
  commandBuffer.dispatch((SIZE + GROUP_SIZE - 1) / GROUP_SIZE, (SIZE + GROUP_SIZE - 1) / GROUP_SIZE, FACES);
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eCompute, *filterPipeline);
  commandBuffer.dispatch(filterGroups(), 1, 1);

  // What the pass wrote is read by the scene's fragment shaders (the reflections of the water too), which run after it.
  submit({barrier(slot.sky.getImage(), LEVELS, vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderStorageWrite, vk::AccessFlagBits2::eShaderSampledRead,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader),
          barrier(slot.irradiance.getImage(), 1, vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderStorageWrite, vk::AccessFlagBits2::eShaderSampledRead,
                  vk::PipelineStageFlagBits2::eComputeShader, vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader)});
}
