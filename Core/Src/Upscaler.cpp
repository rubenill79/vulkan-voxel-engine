#include "Engine/Upscaler.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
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
  float linearInput;
};

// Matches TemporalParams in temporal.slang.
struct TemporalParams {
  float renderSize[2];
  float outputSize[2];
  float jitterPixels[2];
  float jitterNdc[2];
  float reproject[16];
  float reset;
  float linearInput;
  float padding[2];
};
static_assert(sizeof(TemporalParams) == 112);

} // namespace

Upscaler::Upscaler(Device const &device, std::filesystem::path const &shaderDirectory, vk::Format outputFormat, uint32_t framesInFlight, bool linearScene)
    : device(device), linearScene(linearScene) {
  // (Values above 1 are kept in the HDR mode.)
  intermediateFormat = linearScene ? vk::Format::eR16G16B16A16Sfloat : vk::Format::eR8G8B8A8Unorm;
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

  auto makePipeline = [&](vk::ShaderModule module, char const *vertexEntry, char const *fragmentEntry, vk::Format colorFormat, vk::PipelineLayout layout) {
    std::array<vk::PipelineShaderStageCreateInfo, 2> stages{{{.stage = vk::ShaderStageFlagBits::eVertex, .module = module, .pName = vertexEntry},
                                                             {.stage = vk::ShaderStageFlagBits::eFragment, .module = module, .pName = fragmentEntry}}};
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
                                        .layout = layout};
    return vk::raii::Pipeline(device.getDevice(), nullptr, info);
  };

  {
    std::vector<char> const code = readFile(file);
    vk::raii::ShaderModule module(device.getDevice(),
                                  vk::ShaderModuleCreateInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())});
    easuPipeline = makePipeline(*module, "upscaleVertMain", "easuFragMain", intermediateFormat, *pipelineLayout);
    rcasPipeline = makePipeline(*module, "upscaleVertMain", "rcasFragMain", outputFormat, *pipelineLayout);
  }

  // The temporal passes: four pictures and a sampler in a set of their own.
  std::filesystem::path const temporalFile = shaderDirectory / "temporal.spv";
  vk::FormatProperties const historyProperties = device.getPhysicalDevice().getFormatProperties(historyFormat);
  vk::FormatProperties const motionProperties = device.getPhysicalDevice().getFormatProperties(motionFormat);
  vk::FormatFeatureFlags const needed = vk::FormatFeatureFlagBits::eColorAttachment | vk::FormatFeatureFlagBits::eSampledImage;
  if (std::filesystem::exists(temporalFile) && (historyProperties.optimalTilingFeatures & needed) == needed &&
      (historyProperties.optimalTilingFeatures & vk::FormatFeatureFlagBits::eSampledImageFilterLinear) && (motionProperties.optimalTilingFeatures & needed) == needed) {
    std::array<vk::DescriptorSetLayoutBinding, 5> temporalBindings{{{.binding = 0, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                                     .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                                    {.binding = 1, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                                     .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                                    {.binding = 2, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                                     .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                                    {.binding = 3, .descriptorType = vk::DescriptorType::eSampledImage, .descriptorCount = 1,
                                                                     .stageFlags = vk::ShaderStageFlagBits::eFragment},
                                                                    {.binding = 4, .descriptorType = vk::DescriptorType::eSampler, .descriptorCount = 1,
                                                                     .stageFlags = vk::ShaderStageFlagBits::eFragment, .pImmutableSamplers = &immutable}}};
    temporalSetLayout = vk::raii::DescriptorSetLayout(device.getDevice(), vk::DescriptorSetLayoutCreateInfo{.bindingCount = static_cast<uint32_t>(temporalBindings.size()),
                                                                                                             .pBindings = temporalBindings.data()});
    vk::PushConstantRange temporalRange{.stageFlags = vk::ShaderStageFlagBits::eFragment, .offset = 0, .size = sizeof(TemporalParams)};
    temporalPipelineLayout = vk::raii::PipelineLayout(device.getDevice(), vk::PipelineLayoutCreateInfo{.setLayoutCount = 1,
                                                                                                         .pSetLayouts = &*temporalSetLayout,
                                                                                                         .pushConstantRangeCount = 1,
                                                                                                         .pPushConstantRanges = &temporalRange});
    std::vector<char> const code = readFile(temporalFile);
    vk::raii::ShaderModule module(device.getDevice(),
                                  vk::ShaderModuleCreateInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())});
    motionPipeline = makePipeline(*module, "temporalVertMain", "motionFragMain", motionFormat, *temporalPipelineLayout);
    temporalPipeline = makePipeline(*module, "temporalVertMain", "taauFragMain", historyFormat, *temporalPipelineLayout);
    temporalSupported = true;
  }

  uint32_t const imagesPerFrame = 2 + (temporalSupported ? 4 : 0);
  uint32_t const samplersPerFrame = 2 + (temporalSupported ? 1 : 0);
  uint32_t const setsPerFrame = 2 + (temporalSupported ? 1 : 0);
  std::array<vk::DescriptorPoolSize, 2> poolSizes{{{.type = vk::DescriptorType::eSampledImage, .descriptorCount = imagesPerFrame * framesInFlight},
                                                   {.type = vk::DescriptorType::eSampler, .descriptorCount = samplersPerFrame * framesInFlight}}};
  descriptorPool = vk::raii::DescriptorPool(device.getDevice(), vk::DescriptorPoolCreateInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                                                             .maxSets = setsPerFrame * framesInFlight,
                                                                                             .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                                                                                             .pPoolSizes = poolSizes.data()});
  for (uint32_t frame = 0; frame < framesInFlight; ++frame) {
    Slot slot;
    std::array<vk::DescriptorSetLayout, 2> layouts{*setLayout, *setLayout};
    std::vector<vk::raii::DescriptorSet> sets =
        device.getDevice().allocateDescriptorSets(vk::DescriptorSetAllocateInfo{.descriptorPool = *descriptorPool,
                                                                                .descriptorSetCount = static_cast<uint32_t>(layouts.size()),
                                                                                .pSetLayouts = layouts.data()});
    slot.easuSet = std::move(sets[0]);
    slot.rcasSet = std::move(sets[1]);
    if (temporalSupported) {
      vk::DescriptorSetLayout const temporalLayout = *temporalSetLayout;
      std::vector<vk::raii::DescriptorSet> temporal =
          device.getDevice().allocateDescriptorSets(vk::DescriptorSetAllocateInfo{.descriptorPool = *descriptorPool,
                                                                                  .descriptorSetCount = 1,
                                                                                  .pSetLayouts = &temporalLayout});
      slot.temporalSet = std::move(temporal[0]);
    }
    slots.push_back(std::move(slot));
  }
  supported = true;
}

void Upscaler::drawFullscreen(vk::raii::CommandBuffer const &commandBuffer, vk::ImageView target, vk::Extent2D extent, vk::Pipeline pipeline,
                              vk::PipelineLayout layout, vk::DescriptorSet set, void const *constants, uint32_t constantSize,
                              vk::ShaderStageFlags constantStages) {
  vk::Rect2D const area{.offset = {0, 0}, .extent = extent};
  vk::Viewport const viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
  vk::RenderingAttachmentInfo attachment{.imageView = target,
                                         .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                         .loadOp = vk::AttachmentLoadOp::eDontCare,
                                         .storeOp = vk::AttachmentStoreOp::eStore};
  commandBuffer.beginRendering(vk::RenderingInfo{.renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &attachment});
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline);
  commandBuffer.setViewport(0, viewport);
  commandBuffer.setScissor(0, area);
  commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, layout, 0, set, nullptr);
  commandBuffer.pushConstants(layout, constantStages, 0, vk::ArrayProxy<uint8_t const>(constantSize, static_cast<uint8_t const *>(constants)));
  commandBuffer.draw(3, 1, 0, 0);
  commandBuffer.endRendering();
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
                       outputIsSrgb ? 1.0f : 0.0f,
                       linearScene ? 1.0f : 0.0f};
  drawFullscreen(commandBuffer, intermediate.getImageView(), outputExtent, *easuPipeline, *pipelineLayout, *slot.easuSet, &params, sizeof(params),
                 vk::ShaderStageFlagBits::eFragment);
  // (What EASU made is already the display's values, in every mode.)
  params.linearInput = 0.0f;

  transitionImageLayout(commandBuffer, intermediate.getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
  // The swap chain image was written by nothing yet in this frame: the pass is the first to draw into it (the menus are drawn over it next).
  drawFullscreen(commandBuffer, outputView, outputExtent, *rcasPipeline, *pipelineLayout, *slot.rcasSet, &params, sizeof(params),
                 vk::ShaderStageFlagBits::eFragment);
}

bool Upscaler::ensureMotionImage(vk::Extent2D renderExtent) {
  if (motionExtent == renderExtent) {
    return false;
  }
  // (Only after the pictures of the scene were made again, which waited for the device to be idle.)
  motion = Image(device, renderExtent.width, renderExtent.height, 1, vk::SampleCountFlagBits::e1, motionFormat, vk::ImageTiling::eOptimal,
                 vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                 vk::ImageAspectFlagBits::eColor);
  motionExtent = renderExtent;
  return true;
}

// The motion vectors: the scene's color is read from now on (the motion pass reads the depth and its set holds the color too), the vectors are drawn and left
// readable. The depth is already readable (the occlusion pass waited for it).
void Upscaler::recordMotion(vk::raii::CommandBuffer const &commandBuffer, Slot &slot, TemporalInputs const &inputs, void const *params, uint32_t paramsSize) {
  transitionImageLayout(commandBuffer, inputs.colorImage, vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eColor);
  transitionImageLayout(commandBuffer, motion.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::AccessFlagBits2::eShaderSampledRead, vk::AccessFlagBits2::eColorAttachmentWrite,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
  drawFullscreen(commandBuffer, motion.getImageView(), inputs.renderExtent, *motionPipeline, *temporalPipelineLayout, *slot.temporalSet, params, paramsSize,
                 vk::ShaderStageFlagBits::eFragment);
  if (inputs.drawObjectMotion) {
    // What moves by itself is drawn over the camera's vectors: the writes of the pass above are what it loads and tests against.
    vk::MemoryBarrier2 const barrier{.srcStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     .srcAccessMask = vk::AccessFlagBits2::eColorAttachmentWrite,
                                     .dstStageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                     .dstAccessMask = vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite};
    commandBuffer.pipelineBarrier2(vk::DependencyInfo{.memoryBarrierCount = 1, .pMemoryBarriers = &barrier});
    inputs.drawObjectMotion(commandBuffer, motion.getImageView());
  }
  transitionImageLayout(commandBuffer, motion.getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader | vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eColor);
}

bool Upscaler::recordTemporal(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, TemporalInputs const &inputs, vk::ImageView outputView,
                              vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb) {
  bool reset = inputs.reset || historyFresh || lastTemporalPath != this;
  lastTemporalPath = this;
  if (ensureMotionImage(inputs.renderExtent)) {
    reset = true;
  }
  if (historyExtent != outputExtent) {
    for (Image &image : history) {
      image = Image(device, outputExtent.width, outputExtent.height, 1, vk::SampleCountFlagBits::e1, historyFormat, vk::ImageTiling::eOptimal,
                    vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eSampled, vk::MemoryPropertyFlagBits::eDeviceLocal,
                    vk::ImageAspectFlagBits::eColor);
    }
    historyExtent = outputExtent;
    reset = true;
    // The one that is read as the last frame's has to be in the layout the descriptor says: nothing was written to it, and nothing is read from it (reset).
    for (Image const &image : history) {
      transitionImageLayout(commandBuffer, image.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eShaderReadOnlyOptimal, {}, vk::AccessFlagBits2::eShaderSampledRead,
                            vk::PipelineStageFlagBits2::eTopOfPipe, vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
    }
  }
  historyFresh = false;

  uint32_t const current = historyIndex ^ 1;
  uint32_t const previous = historyIndex;
  historyIndex = current;

  Slot &slot = slots[frame];
  vk::DescriptorImageInfo colorInfo{.imageView = inputs.color, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo depthInfo{.imageView = inputs.depth, .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
  vk::DescriptorImageInfo motionInfo{.imageView = motion.getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo historyInfo{.imageView = history[previous].getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo sharpenInfo{.imageView = history[current].getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  auto write = [&](vk::DescriptorSet set, uint32_t binding, vk::DescriptorImageInfo const *info) {
    return vk::WriteDescriptorSet{.dstSet = set, .dstBinding = binding, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eSampledImage, .pImageInfo = info};
  };
  device.getDevice().updateDescriptorSets({write(*slot.temporalSet, 0, &colorInfo), write(*slot.temporalSet, 1, &depthInfo),
                                           write(*slot.temporalSet, 2, &motionInfo), write(*slot.temporalSet, 3, &historyInfo),
                                           write(*slot.rcasSet, 0, &sharpenInfo)},
                                          nullptr);

  TemporalParams params{};
  params.renderSize[0] = static_cast<float>(inputs.renderExtent.width);
  params.renderSize[1] = static_cast<float>(inputs.renderExtent.height);
  params.outputSize[0] = static_cast<float>(outputExtent.width);
  params.outputSize[1] = static_cast<float>(outputExtent.height);
  params.jitterPixels[0] = inputs.jitterPixels.x;
  params.jitterPixels[1] = inputs.jitterPixels.y;
  params.jitterNdc[0] = inputs.jitterNdc.x;
  params.jitterNdc[1] = inputs.jitterNdc.y;
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      params.reproject[column * 4 + row] = inputs.reproject[column][row];
    }
  }
  params.reset = reset ? 1.0f : 0.0f;
  params.linearInput = linearScene ? 1.0f : 0.0f;

  // The motion vectors (and the scene's color made readable).
  recordMotion(commandBuffer, slot, inputs, &params, sizeof(params));
  // The new history: what the last frame's was read to make (that frame's pass is earlier in the queue).
  transitionImageLayout(commandBuffer, history[current].getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eColorAttachmentOptimal,
                        vk::AccessFlagBits2::eShaderSampledRead, vk::AccessFlagBits2::eColorAttachmentWrite, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::PipelineStageFlagBits2::eColorAttachmentOutput, vk::ImageAspectFlagBits::eColor);
  drawFullscreen(commandBuffer, history[current].getImageView(), outputExtent, *temporalPipeline, *temporalPipelineLayout, *slot.temporalSet, &params,
                 sizeof(params), vk::ShaderStageFlagBits::eFragment);
  transitionImageLayout(commandBuffer, history[current].getImage(), vk::ImageLayout::eColorAttachmentOptimal, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eColorAttachmentWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);

  // The sharpening pass, from the new history (the display's values) into the swap chain image.
  UpscaleParams sharpen{{params.renderSize[0], params.renderSize[1]},
                        {params.renderSize[0], params.renderSize[1]},
                        {params.outputSize[0], params.outputSize[1]},
                        (1.0f - std::clamp(sharpness, 0.0f, 1.0f)) * 2.0f,
                        outputIsSrgb ? 1.0f : 0.0f,
                        0.0f};
  drawFullscreen(commandBuffer, outputView, outputExtent, *rcasPipeline, *pipelineLayout, *slot.rcasSet, &sharpen, sizeof(sharpen),
                 vk::ShaderStageFlagBits::eFragment);
  return reset;
}

bool Upscaler::recordBackend(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, TemporalInputs const &inputs, TemporalBackend &backend,
                             vk::ImageView outputView, vk::Extent2D outputExtent, float sharpness, bool outputIsSrgb) {
  bool reset = inputs.reset || lastTemporalPath != &backend;
  lastTemporalPath = &backend;
  if (ensureMotionImage(inputs.renderExtent)) {
    reset = true;
  }
  if (backendOutputExtent != outputExtent) {
    // What the library writes (a storage image; the sharpening pass reads it). Made again only with the device idle, like the scene's pictures.
    backendOutput = Image(device, outputExtent.width, outputExtent.height, 1, vk::SampleCountFlagBits::e1, historyFormat, vk::ImageTiling::eOptimal,
                       vk::ImageUsageFlagBits::eStorage | vk::ImageUsageFlagBits::eSampled | vk::ImageUsageFlagBits::eTransferDst,
                       vk::MemoryPropertyFlagBits::eDeviceLocal, vk::ImageAspectFlagBits::eColor);
    backendOutputExtent = outputExtent;
    reset = true;
  }

  Slot &slot = slots[frame];
  vk::DescriptorImageInfo colorInfo{.imageView = inputs.color, .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo depthInfo{.imageView = inputs.depth, .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal};
  vk::DescriptorImageInfo motionInfo{.imageView = motion.getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  vk::DescriptorImageInfo sharpenInfo{.imageView = backendOutput.getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
  auto write = [&](vk::DescriptorSet set, uint32_t binding, vk::DescriptorImageInfo const *info) {
    return vk::WriteDescriptorSet{.dstSet = set, .dstBinding = binding, .descriptorCount = 1, .descriptorType = vk::DescriptorType::eSampledImage, .pImageInfo = info};
  };
  // (The history of the built-in blend, binding 3, is not used by the motion pass: it is not written.)
  device.getDevice().updateDescriptorSets({write(*slot.temporalSet, 0, &colorInfo), write(*slot.temporalSet, 1, &depthInfo),
                                           write(*slot.temporalSet, 2, &motionInfo), write(*slot.rcasSet, 0, &sharpenInfo)},
                                          nullptr);

  TemporalParams params{};
  params.renderSize[0] = static_cast<float>(inputs.renderExtent.width);
  params.renderSize[1] = static_cast<float>(inputs.renderExtent.height);
  params.outputSize[0] = static_cast<float>(outputExtent.width);
  params.outputSize[1] = static_cast<float>(outputExtent.height);
  params.jitterPixels[0] = inputs.jitterPixels.x;
  params.jitterPixels[1] = inputs.jitterPixels.y;
  params.jitterNdc[0] = inputs.jitterNdc.x;
  params.jitterNdc[1] = inputs.jitterNdc.y;
  for (int column = 0; column < 4; ++column) {
    for (int row = 0; row < 4; ++row) {
      params.reproject[column * 4 + row] = inputs.reproject[column][row];
    }
  }
  params.reset = reset ? 1.0f : 0.0f;
  params.linearInput = linearScene ? 1.0f : 0.0f;
  recordMotion(commandBuffer, slot, inputs, &params, sizeof(params));

  // The library writes its picture into a storage image (what it held was read by the last frame's sharpening pass, which is earlier in the queue).
  transitionImageLayout(commandBuffer, backendOutput.getImage(), vk::ImageLayout::eUndefined, vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderSampledRead,
                        vk::AccessFlagBits2::eShaderStorageWrite | vk::AccessFlagBits2::eShaderStorageRead, vk::PipelineStageFlagBits2::eFragmentShader,
                        vk::PipelineStageFlagBits2::eComputeShader, vk::ImageAspectFlagBits::eColor);
  // (XeSS reads the depth as ShaderReadOnlyOptimal: for a depth image that is the same data, and another name.)
  bool const depthRelabelled = backend.wantsShaderReadOnlyDepth();
  if (depthRelabelled) {
    transitionImageLayout(commandBuffer, inputs.depthImage, vk::ImageLayout::eDepthStencilReadOnlyOptimal, vk::ImageLayout::eShaderReadOnlyOptimal, {}, {},
                          vk::PipelineStageFlagBits2::eAllCommands, vk::PipelineStageFlagBits2::eAllCommands, vk::ImageAspectFlagBits::eDepth);
  }
  TemporalBackendInputs frameInputs;
  frameInputs.color = inputs.color;
  frameInputs.colorImage = inputs.colorImage;
  frameInputs.colorFormat = inputs.colorFormat;
  // (GAME_NO_HDR_INPUT=1 tells the libraries the picture is LDR, as before they were told otherwise, to compare.)
  static bool const noHdrInput = std::getenv("GAME_NO_HDR_INPUT") != nullptr;
  frameInputs.hdr = linearScene && !noHdrInput;
  frameInputs.depth = inputs.depth;
  frameInputs.depthImage = inputs.depthImage;
  frameInputs.depthFormat = inputs.depthFormat;
  frameInputs.motion = motion.getImageView();
  frameInputs.motionImage = motion.getImage();
  frameInputs.motionFormat = motionFormat;
  frameInputs.output = backendOutput.getImageView();
  frameInputs.outputImage = backendOutput.getImage();
  frameInputs.outputFormat = historyFormat;
  frameInputs.renderExtent = inputs.renderExtent;
  frameInputs.outputExtent = outputExtent;
  frameInputs.jitterPixels = inputs.jitterPixels;
  frameInputs.reset = reset;
  frameInputs.cameraNear = inputs.cameraNear;
  frameInputs.cameraFar = inputs.cameraFar;
  frameInputs.cameraFovY = inputs.cameraFovY;
  bool const ok = backend.evaluate(*commandBuffer, frameInputs);
  if (depthRelabelled) {
    transitionImageLayout(commandBuffer, inputs.depthImage, vk::ImageLayout::eShaderReadOnlyOptimal, vk::ImageLayout::eDepthStencilReadOnlyOptimal, {}, {},
                          vk::PipelineStageFlagBits2::eAllCommands, vk::PipelineStageFlagBits2::eAllCommands, vk::ImageAspectFlagBits::eDepth);
  }
  transitionImageLayout(commandBuffer, backendOutput.getImage(), vk::ImageLayout::eGeneral, vk::ImageLayout::eShaderReadOnlyOptimal,
                        vk::AccessFlagBits2::eShaderStorageWrite, vk::AccessFlagBits2::eShaderSampledRead, vk::PipelineStageFlagBits2::eComputeShader,
                        vk::PipelineStageFlagBits2::eFragmentShader, vk::ImageAspectFlagBits::eColor);
  if (!ok) {
    return false;
  }

  // (The library's picture is in the scene's values: the display's in SDR, linear light in the HDR mode, where RCAS applies the curve to what it reads.)
  UpscaleParams sharpen{{params.renderSize[0], params.renderSize[1]},
                        {params.renderSize[0], params.renderSize[1]},
                        {params.outputSize[0], params.outputSize[1]},
                        (1.0f - std::clamp(sharpness, 0.0f, 1.0f)) * 2.0f,
                        outputIsSrgb ? 1.0f : 0.0f,
                        linearScene ? 1.0f : 0.0f};
  drawFullscreen(commandBuffer, outputView, outputExtent, *rcasPipeline, *pipelineLayout, *slot.rcasSet, &sharpen, sizeof(sharpen),
                 vk::ShaderStageFlagBits::eFragment);
  return true;
}
