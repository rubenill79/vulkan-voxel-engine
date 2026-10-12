#include "Engine/Upscaler.hpp"

#include <algorithm>
#include <array>
#include <vector>

#include "Engine/ReadFile.hpp"

namespace {

// Matches UpscaleParams in upscale.slang.
struct UpscaleParams {
  float inputViewport[2];
  float inputSize[2];
  float outputSize[2];
  float sharpness; // RCAS's, in stops: 0 is the sharpest
  float srgbOutput;
};

} // namespace

Upscaler::Upscaler(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format outputFormat, uint32_t framesInFlight) : device(device) {
  std::filesystem::path const file = shaderDirectory / "upscale.spv";
  if (!std::filesystem::exists(file)) {
    return;
  }

  // What EASU makes and RCAS reads: gamma values, in a format a pass renders to and the next one samples.
  vk::FormatProperties const properties = device.getPhysicalDevice().getFormatProperties(intermediateFormat);
  if (!(properties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eColorAttachment) || !(properties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImage)) {
    return;
  }

  // Gather4 does not filter, but the sampler has to be there: a linear one that clamps at the edge.
  sampler = vk::raii::Sampler(device.getDevice(), vk::SamplerCreateInfo{.magFilter = vk::Filter::eLinear,
                                                                       .minFilter = vk::Filter::eLinear,
                                                                       .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                                                       .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                                       .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                                       .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                                                       .maxLod = 0.0f});
  vk::Sampler const immutable = *sampler;
  std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{{.binding = 0,
                                                           .descriptorType = vk::DescriptorType::eSampledImage,
                                                           .descriptorCount = 1,
                                                           .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                          {.binding = 1,
                                                           .descriptorType = vk::DescriptorType::eSampler,
                                                           .descriptorCount = 1,
                                                           .stageFlags = vk::ShaderStageFlagBits::eFragment,
                                                           .pImmutableSamplers = &immutable}}};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), vk::DescriptorSetLayoutCreateInfo{.bindingCount = static_cast<uint32_t>(bindings.size()),
                                                                                                   .pBindings = bindings.data()});
  vk::PushConstantRange pushRange{.stageFlags = vk::ShaderStageFlagBits::eFragment, .offset = 0, .size = sizeof(UpscaleParams)};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), vk::PipelineLayoutCreateInfo{.setLayoutCount = 1,
                                                                                              .pSetLayouts = &*setLayout,
                                                                                              .pushConstantRangeCount = 1,
                                                                                              .pPushConstantRanges = &pushRange});

  std::vector<char> const code = readFile(file);
  vk::raii::ShaderModule module(device.getDevice(),
                                vk::ShaderModuleCreateInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())});

  auto makePipeline = [&](char const *fragmentEntry, vk::Format colorFormat) {
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{{{.stage = vk::ShaderStageFlagBits::eVertex, .module = *module, .pName = "upscaleVertMain"},
                                                             {.stage = vk::ShaderStageFlagBits::eFragment, .module = *module, .pName = fragmentEntry}}};
    vk::PipelineVertexInputStateCreateInfo vertexInput{};
    vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
    vk::PipelineViewportStateCreateInfo viewportState{.viewportCount = 1, .scissorCount = 1};
    vk::PipelineRasterizationStateCreateInfo rasterization{.polygonMode = vk::PolygonMode::eFill,
                                                           .cullMode = vk::CullModeFlagBits::eNone,
                                                           .frontFace = vk::FrontFace::eCounterClockwise,
                                                           .lineWidth = 1.0f};
    vk::PipelineMultisampleStateCreateInfo multisample{.rasterizationSamples = vk::SampleCountFlagBits::e1};
    vk::PipelineColorBlendAttachmentState blendAttachment{.blendEnable = vk::False,
                                                          .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                                                                            vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
    vk::PipelineColorBlendStateCreateInfo blend{.attachmentCount = 1, .pAttachments = &blendAttachment};
    std::array<vk::DynamicState, 2> dynamicStates{vk::DynamicState::eViewport, vk::DynamicState::eScissor};
    vk::PipelineDynamicStateCreateInfo dynamic{.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()), .pDynamicStates = dynamicStates.data()};
    vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat};
    vk::GraphicsPipelineCreateInfo info{.pNext = &rendering,
                                        .stageCount = static_cast<uint32_t>(stages.size()),
                                        .pStages = stages.data(),
                                        .pVertexInputState = &vertexInput,
                                        .pInputAssemblyState = &inputAssembly,
                                        .pViewportState = &viewportState,
                                        .pRasterizationState = &rasterization,
                                        .pMultisampleState = &multisample,
                                        .pColorBlendState = &blend,
                                        .pDynamicState = &dynamic,
                                        .layout = *pipelineLayout};
    return vk::raii::Pipeline(device.getDevice(), nullptr, info);
  };
  easuPipeline = makePipeline("easuFragMain", intermediateFormat);
  rcasPipeline = makePipeline("rcasFragMain", outputFormat);

  std::array<vk::DescriptorPoolSize, 2> poolSizes{{{.type = vk::DescriptorType::eSampledImage, .descriptorCount = 2 * framesInFlight},
                                                   {.type = vk::DescriptorType::eSampler, .descriptorCount = 2 * framesInFlight}}};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), vk::DescriptorPoolCreateInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                                                             .maxSets = 2 * framesInFlight,
                                                                                             .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                                                                                             .pPoolSizes = poolSizes.data()});
  std::vector<vk::DescriptorSetLayout> layouts(2 * framesInFlight, *setLayout);
  std::vector<vk::raii::DescriptorSet> sets =
      device.getDevice().allocateDescriptorSets(vk::DescriptorSetAllocateInfo{.descriptorPool = *descriptorPool,
                                                                              .descriptorSetCount = static_cast<uint32_t>(layouts.size()),
                                                                              .pSetLayouts = layouts.data()});
  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    Slot slot;
    slot.easuSet = std::move(sets[2 * frame]);
    slot.rcasSet = std::move(sets[2 * frame + 1]);
    slots.push_back(std::move(slot));
  }
  supported = true;
}

void Upscaler::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView input, vk::Image inputImage, vk::Extent2D inputExtent,
                      vk::ImageView outputView, vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb) {
  if (intermediateExtent != outputExtent) {
    // (Only after the swap chain was made again, which waited for the device to be idle.)
    intermediate = Image(device, outputExtent.width, outputExtent.height, 1, vk::SampleCountFlagBits::e1, intermediateFormat, vk::ImageTiling::eOptimal,
                         vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                         vk::ImageAspectFlagBits::eColor);
    intermediateExtent = outputExtent;
  }
  Slot &slot = slots[frame];
  // The slot's last use is finished (its fence was waited on): its descriptors can name this frame's picture.
  vk::DescriptorImageInfo easuInput{.imageView = input, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo rcasInput{.imageView = intermediate.getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  device.getDevice().updateDescriptorSets({vk::WriteDescriptorSet{.dstSet = *slot.easuSet,
                                                                  .dstBinding = 0,
                                                                  .descriptorCount = 1,
                                                                  .descriptorType = vk::DescriptorType::eSampledImage,
                                                                  .pImageInfo = &easuInput},
                                           vk::WriteDescriptorSet{.dstSet = *slot.rcasSet,
                                                                  .dstBinding = 0,
                                                                  .descriptorCount = 1,
                                                                  .descriptorType = vk::DescriptorType::eSampledImage,
                                                                  .pImageInfo = &rcasInput}},
                                          nullptr);

  // The scene's picture is read now, the picture EASU makes is written (what RCAS of the frame before read of it has finished by this barrier: it is earlier in the queue).
  transitionImageLayout(commandBuffer, inputImage, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
  transitionImageLayout(commandBuffer, intermediate.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::AccessFlagBits2::eShaderSampledRead, vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);

  UpscaleParams params{{static_cast<float>(inputExtent.width), static_cast<float>(inputExtent.height)},
                       {static_cast<float>(inputExtent.width), static_cast<float>(inputExtent.height)},
                       {static_cast<float>(outputExtent.width), static_cast<float>(outputExtent.height)},
                       // (From a share of the sharpening to RCAS's stops: all of it is 0, none of it is two stops, a quarter.)
                       (1.0f - std::clamp(sharpness, 0.0f, 1.0f)) * 2.0f,
                       outputIsSrgb ? 1.0f : 0.0f};
  vk::Rect2D const area{.offset = {0, 0}, .extent = outputExtent};
  vk::Viewport const viewport{0.0f, 0.0f, static_cast<float>(outputExtent.width), static_cast<float>(outputExtent.height), 0.0f, 1.0f};

  auto pass = [&](vk::ImageView target, vk::Pipeline pipeline, vk::DescriptorSet set) {
    vk::RenderingAttachmentInfo attachment{.imageView = target,
                                           .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                           .loadOp = vk::AttachmentLoadOp::eDontCare,
                                           .storeOp = vk::AttachmentStoreOp::eStore};
    commandBuffer.beginRendering(vk::RenderingInfo{.renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &attachment});
    commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
    commandBuffer.setViewport(0, viewport);
    commandBuffer.setScissor(0, area);
    commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout, 0, set, nullptr);
    commandBuffer.pushConstants<UpscaleParams>(*pipelineLayout, vk::ShaderStageFlagBits::eFragment, 0, params);
    commandBuffer.draw(3, 1, 0, 0);
    commandBuffer.endRendering();
  };
  pass(intermediate.getImageView(), *easuPipeline, *slot.easuSet);

  transitionImageLayout(commandBuffer, intermediate.getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
  // The swap chain image was written by nothing yet in this frame: the pass is the first to draw into it (the menus are drawn over it next).
  pass(outputView, *rcasPipeline, *slot.rcasSet);
}
