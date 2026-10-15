#include "Engine/HdrOutput.hpp"

#include <algorithm>
#include <array>

#include "Engine/ReadFile.hpp"

namespace {

// Matches OutputParams in hdr.slang.
struct OutputParams {
  float targetSize[2];
  float paperScale;
  float headroom;
};

} // namespace

HdrOutput::HdrOutput(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format targetFormat, uint32_t framesInFlight) : device(device) {
  std::filesystem::path const file = shaderDirectory / "hdr.spv";
  if (!std::filesystem::exists(file)) {
    return;
  }

  sampler = vk::raii::Sampler(device.getDevice(), vk::SamplerCreateInfo{.magFilter = vk::Filter::eLinear,
                                                                       .minFilter = vk::Filter::eLinear,
                                                                       .mipmapMode = vk::SamplerMipmapMode::eNearest,
                                                                       .addressModeU = vk::SamplerAddressMode::eClampToEdge,
                                                                       .addressModeV = vk::SamplerAddressMode::eClampToEdge,
                                                                       .addressModeW = vk::SamplerAddressMode::eClampToEdge,
                                                                       .maxLod = 0.0f});
  vk::Sampler const immutable = *sampler;
  std::array<vk::DescriptorSetLayoutBinding, 3> bindings{{{.binding = 0, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                           .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                          {.binding = 1, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                           .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                          {.binding = 2, .descriptorType = vk::DescriptorType::eSampler, .descriptorCount = 1,
                                                           .stageFlags = vk::ShaderStageFlagBits::eFragment, .pImmutableSamplers = &immutable}}};
  setLayout = vk::raii::DescriptorSetLayout(device.getDevice(), vk::DescriptorSetLayoutCreateInfo{.bindingCount = static_cast<uint32_t>(bindings.size()),
                                                                                                   .pBindings = bindings.data()});
  vk::PushConstantRange pushRange{.stageFlags = vk::ShaderStageFlagBits::eFragment, .offset = 0, .size = sizeof(OutputParams)};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), vk::PipelineLayoutCreateInfo{.setLayoutCount = 1,
                                                                                              .pSetLayouts = &*setLayout,
                                                                                              .pushConstantRangeCount = 1,
                                                                                              .pPushConstantRanges = &pushRange});

  std::vector<char> const code = readFile(file);
  vk::raii::ShaderModule module(device.getDevice(),
                                vk::ShaderModuleCreateInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())});
  std::array<vk::PipelineShaderStageCreateInfo, 2> stages{{{.stage = vk::ShaderStageFlagBits::eVertex, .module = *module, .pName = "hdrVertMain"},
                                                           {.stage = vk::ShaderStageFlagBits::eFragment, .module = *module, .pName = "hdrFragMain"}}};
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
  vk::PipelineRenderingCreateInfo rendering{.colorAttachmentCount = 1, .pColorAttachmentFormats = &targetFormat};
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
  pipeline = vk::raii::Pipeline(device.getDevice(), nullptr, info);

  std::array<vk::DescriptorPoolSize, 2> poolSizes{{{.type = vk::DescriptorType::eSampledImage, .descriptorCount = 2 * framesInFlight},
                                                   {.type = vk::DescriptorType::eSampler, .descriptorCount = framesInFlight}}};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), vk::DescriptorPoolCreateInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                                                             .maxSets = framesInFlight,
                                                                                             .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                                                                                             .pPoolSizes = poolSizes.data()});
  std::vector<vk::DescriptorSetLayout> layouts(framesInFlight, *setLayout);
  sets = device.getDevice().allocateDescriptorSets(vk::DescriptorSetAllocateInfo{.descriptorPool = *descriptorPool,
                                                                                 .descriptorSetCount = framesInFlight,
                                                                                 .pSetLayouts = layouts.data()});
  supported = true;
}

void HdrOutput::record(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::ImageView source, vk::ImageView ui, vk::ImageView target,
                       vk::Extent2D extent, float paperScale, float headroom) {
  // The slot's last use is finished (its fence was waited on): its descriptors can name this frame's pictures.
  vk::DescriptorImageInfo const sourceInfo{.imageView = source, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo const uiInfo{.imageView = ui, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  device.getDevice().updateDescriptorSets({vk::WriteDescriptorSet{.dstSet = *sets[frame],
                                                                  .dstBinding = 0,
                                                                  .descriptorCount = 1,
                                                                  .descriptorType = vk::DescriptorType::eSampledImage,
                                                                  .pImageInfo = &sourceInfo},
                                           vk::WriteDescriptorSet{.dstSet = *sets[frame],
                                                                  .dstBinding = 1,
                                                                  .descriptorCount = 1,
                                                                  .descriptorType = vk::DescriptorType::eSampledImage,
                                                                  .pImageInfo = &uiInfo}},
                                          nullptr);

  OutputParams const params{{static_cast<float>(extent.width), static_cast<float>(extent.height)}, paperScale, std::max(headroom, 1.0f)};
  vk::Rect2D const area{.offset = {0, 0}, .extent = extent};
  vk::Viewport const viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
  vk::RenderingAttachmentInfo attachment{.imageView = target,
                                         .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                         .loadOp = vk::AttachmentLoadOp::eDontCare,
                                         .storeOp = vk::AttachmentStoreOp::eStore};
  commandBuffer.beginRendering(vk::RenderingInfo{.renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &attachment});
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *pipeline);
  commandBuffer.setViewport(0, viewport);
  commandBuffer.setScissor(0, area);
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout, 0, *sets[frame], nullptr);
  commandBuffer.pushConstants<OutputParams>(*pipelineLayout, vk::ShaderStageFlagBits::eFragment, 0, params);
  commandBuffer.draw(3, 1, 0, 0);
  commandBuffer.endRendering();
}
