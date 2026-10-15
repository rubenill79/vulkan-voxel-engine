#include "Engine/Pipeline.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Mesh.hpp"
#include "Engine/ReadFile.hpp"
#include "Engine/ShadowMap.hpp"

namespace {

vk::raii::ShaderModule createShaderModule(Device const &device, const std::vector<char> &code) {
  vk::ShaderModuleCreateInfo createInfo{.codeSize = code.size(),
                                        .pCode = reinterpret_cast<const uint32_t *>(code.data())};
  return vk::raii::ShaderModule{device.getDevice(), createInfo};
}

} // namespace

Pipeline::Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
  createDescriptorSetLayouts(device);
  createGraphicsPipeline(device, swapchain, shaderDirectory, rayTracingShaders);
}

void Pipeline::recreate(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
  wireframeAvailable = false;
  createGraphicsPipeline(device, swapchain, shaderDirectory, rayTracingShaders);
}

void Pipeline::createDescriptorSetLayouts(Device const &device) {
  // The uniforms are also read by the compute shader that bakes the clouds' pattern (see CloudMap), and that pattern is read
  // by the scene's shaders (binding 2), and the shadow map and that pattern are read by the compute shader that works out the shafts
  // of light (see AirMap), whose result the scene's and the sky's shaders read (binding 4). Binding 3 holds the reflections of the
  // water (see MirrorMap), which the water reads. Binding 5 holds the sky's colors (see SkyMap), which the surfaces that mirror the sky read, and binding 8 the light it
  // gives to the surfaces facing each way.
  std::vector<vk::DescriptorSetLayoutBinding> globalBindings{
      {.binding = 0,
        .descriptorType = vk::DescriptorType::eUniformBuffer,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment |
                      vk::ShaderStageFlagBits::eCompute},
       {.binding = 1,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute},
       {.binding = 2,
        .descriptorType = vk::DescriptorType::eSampledImage,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eVertex | vk::ShaderStageFlagBits::eFragment |
                      vk::ShaderStageFlagBits::eCompute},
       {.binding = 3,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment},
       {.binding = 4,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment},
       // The sky's colors (see SkyMap), which the surfaces that mirror the sky read.
       {.binding = 5,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment},
       // The light the sky gives (the irradiance cube of the SkyMap), which the surfaces lit as materials read.
       {.binding = 8,
        .descriptorType = vk::DescriptorType::eCombinedImageSampler,
        .descriptorCount = 1,
        .stageFlags = vk::ShaderStageFlagBits::eFragment}};
  if (device.supportsRayTracing()) {
    // The acceleration structure that the shaders trace rays against (see RayTracing), and the table of what its instances are made from.
    globalBindings.push_back({.binding = 6,
                              .descriptorType = vk::DescriptorType::eAccelerationStructureKHR,
                              .descriptorCount = 1,
                              .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute});
    globalBindings.push_back({.binding = 7,
                              .descriptorType = vk::DescriptorType::eStorageBuffer,
                              .descriptorCount = 1,
                              .stageFlags = vk::ShaderStageFlagBits::eFragment | vk::ShaderStageFlagBits::eCompute});
  }
  vk::DescriptorSetLayoutCreateInfo globalLayoutInfo{.bindingCount = static_cast<uint32_t>(globalBindings.size()),
                                                     .pBindings = globalBindings.data()};
  globalSetLayout = vk::raii::DescriptorSetLayout(device.getDevice(), globalLayoutInfo);

  // The material: the picture of the tiles, and the numbers about their surfaces.
  std::array<vk::DescriptorSetLayoutBinding, 2> materialBindings{
      vk::DescriptorSetLayoutBinding{.binding = 0,
                                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                     .descriptorCount = 1,
                                     .stageFlags = vk::ShaderStageFlagBits::eFragment},
      vk::DescriptorSetLayoutBinding{.binding = 1,
                                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                     .descriptorCount = 1,
                                     .stageFlags = vk::ShaderStageFlagBits::eFragment}};
  vk::DescriptorSetLayoutCreateInfo materialLayoutInfo{.bindingCount = static_cast<uint32_t>(materialBindings.size()), .pBindings = materialBindings.data()};
  materialSetLayout = vk::raii::DescriptorSetLayout(device.getDevice(), materialLayoutInfo);
}

void Pipeline::createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                                      std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
  // One SPIR-V module per shader file: the scene, the shadow pass and the debug lines. (The scene's has a variant that traces rays: the same code with
  // the ray queries compiled in, which costs the shader registers even where they are not used, so it is only loaded while they are.)
  vk::raii::ShaderModule sceneModule = createShaderModule(device, readFile(shaderDirectory / (rayTracingShaders ? "scene_rt.spv" : "scene.spv")));
  vk::raii::ShaderModule shadowModule = createShaderModule(device, readFile(shaderDirectory / "shadow.spv"));
  vk::raii::ShaderModule lineModule = createShaderModule(device, readFile(shaderDirectory / "lines.spv"));
  vk::raii::ShaderModule cloudModule = createShaderModule(device, readFile(shaderDirectory / "cloud.spv"));
  vk::raii::ShaderModule skyModule = createShaderModule(device, readFile(shaderDirectory / "sky.spv"));
  vk::raii::ShaderModule precipitationModule = createShaderModule(device, readFile(shaderDirectory / "precip.spv"));
  vk::raii::ShaderModule glowModule = createShaderModule(device, readFile(shaderDirectory / "glow.spv"));
  vk::raii::ShaderModule particlesModule = createShaderModule(device, readFile(shaderDirectory / "particles.spv"));

  vk::PipelineShaderStageCreateInfo vertShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eVertex, .module = sceneModule, .pName = "vertMain"};
  vk::PipelineShaderStageCreateInfo fragShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eFragment, .module = sceneModule, .pName = "fragMain"};
  vk::PipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

  // Binding 0 is the mesh's vertices, binding 1 the per-draw instance data.
  std::array<vk::VertexInputBindingDescription, 2> bindingDescriptions = {Vertex::getBindingDescription(),
                                                                          InstanceData::getBindingDescription()};
  std::vector<vk::VertexInputAttributeDescription> attributeDescriptions;
  for (auto const &attribute : Vertex::getAttributeDescriptions()) {
    attributeDescriptions.push_back(attribute);
  }
  for (auto const &attribute : InstanceData::getAttributeDescriptions()) {
    attributeDescriptions.push_back(attribute);
  }
  vk::PipelineVertexInputStateCreateInfo vertexInputInfo{
      .vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size()),
      .pVertexBindingDescriptions = bindingDescriptions.data(),
      .vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size()),
      .pVertexAttributeDescriptions = attributeDescriptions.data()};
  vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
  vk::PipelineViewportStateCreateInfo viewportState{.viewportCount = 1, .scissorCount = 1};

  vk::PipelineRasterizationStateCreateInfo rasterizer{.depthClampEnable = vk::False,
                                                      .rasterizerDiscardEnable = vk::False,
                                                      .polygonMode = vk::PolygonMode::eFill,
                                                      .cullMode = vk::CullModeFlagBits::eBack,
                                                      .frontFace = vk::FrontFace::eCounterClockwise,
                                                      .depthBiasEnable = vk::False,
                                                      .lineWidth = 1.0f};

  vk::PipelineMultisampleStateCreateInfo multisampling{.rasterizationSamples = device.getMsaaSamples(),
                                                       .sampleShadingEnable = vk::False};

  vk::PipelineDepthStencilStateCreateInfo depthStencil{.depthTestEnable = vk::True,
                                                       .depthWriteEnable = vk::True,
                                                       .depthCompareOp = vk::CompareOp::eLess,
                                                       .depthBoundsTestEnable = vk::False,
                                                       .stencilTestEnable = vk::False};
  vk::PipelineColorBlendAttachmentState colorBlendAttachment{
      .blendEnable = vk::False,
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};

  vk::PipelineColorBlendStateCreateInfo colorBlending{.logicOpEnable = vk::False,
                                                      .logicOp = vk::LogicOp::eCopy,
                                                      .attachmentCount = 1,
                                                      .pAttachments = &colorBlendAttachment};

  std::vector<vk::DynamicState> dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
  vk::PipelineDynamicStateCreateInfo dynamicState{.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()),
                                                  .pDynamicStates = dynamicStates.data()};

  std::array<vk::DescriptorSetLayout, 2> setLayouts{*globalSetLayout, *materialSetLayout};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{.setLayoutCount = static_cast<uint32_t>(setLayouts.size()),
                                                  .pSetLayouts = setLayouts.data()};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  vk::Format colorFormat = swapchain.getSceneFormat();
  vk::Format depthFormat = swapchain.getDepthFormat();

  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> pipelineCreateInfoChain = {
      {.stageCount = 2,
       .pStages = shaderStages,
       .pVertexInputState = &vertexInputInfo,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &rasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &depthStencil,
       .pColorBlendState = &colorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};

  graphicsPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                        pipelineCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The same with the lamps' code in: scene.slang's LAMPS_ENABLED (specialization constant 0) is true. The frames that have lamps use these.
  uint32_t const lampsOn = VK_TRUE;
  vk::SpecializationMapEntry const lampsEntry{.constantID = 0, .offset = 0, .size = sizeof(uint32_t)};
  vk::SpecializationInfo const lampsSpecialization{.mapEntryCount = 1, .pMapEntries = &lampsEntry, .dataSize = sizeof(lampsOn), .pData = &lampsOn};
  vk::PipelineShaderStageCreateInfo lampsFragStageInfo = fragShaderStageInfo;
  lampsFragStageInfo.pSpecializationInfo = &lampsSpecialization;
  vk::PipelineShaderStageCreateInfo lampsShaderStages[] = {vertShaderStageInfo, lampsFragStageInfo};
  vk::GraphicsPipelineCreateInfo &mainInfo = pipelineCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>();
  mainInfo.pStages = lampsShaderStages;
  graphicsPipelineLamps = vk::raii::Pipeline(device.getDevice(), nullptr, mainInfo);

  // The pipeline for the chunks that dissolve into the far terrain: the same, with the fragment's alpha (worked out by fragMainFade
  // from how far the fragment is from the edge) used as which samples of the pixel it covers.
  vk::PipelineShaderStageCreateInfo fadeFragShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eFragment, .module = sceneModule, .pName = "fragMainFade"};
  vk::PipelineShaderStageCreateInfo fadeShaderStages[] = {vertShaderStageInfo, fadeFragShaderStageInfo};
  vk::PipelineMultisampleStateCreateInfo fadeMultisampling = multisampling;
  fadeMultisampling.alphaToCoverageEnable = vk::True;
  vk::GraphicsPipelineCreateInfo &fadeInfo = pipelineCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>();
  fadeInfo.pStages = fadeShaderStages;
  fadeInfo.pMultisampleState = &fadeMultisampling;
  fadePipeline = vk::raii::Pipeline(device.getDevice(), nullptr, fadeInfo);
  vk::PipelineShaderStageCreateInfo lampsFadeFragStageInfo = fadeFragShaderStageInfo;
  lampsFadeFragStageInfo.pSpecializationInfo = &lampsSpecialization;
  vk::PipelineShaderStageCreateInfo lampsFadeShaderStages[] = {vertShaderStageInfo, lampsFadeFragStageInfo};
  fadeInfo.pStages = lampsFadeShaderStages;
  fadePipelineLamps = vk::raii::Pipeline(device.getDevice(), nullptr, fadeInfo);

  // The translucent pipeline: the same, except that the fragment color is blended over what is already there
  // and depth is tested but not written. Its fragment shader fades the alpha out where the chunks dissolve into the far terrain.
  vk::PipelineShaderStageCreateInfo translucentFragShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eFragment, .module = sceneModule, .pName = "fragMainTranslucent"};
  vk::PipelineShaderStageCreateInfo translucentShaderStages[] = {vertShaderStageInfo, translucentFragShaderStageInfo};
  vk::PipelineColorBlendAttachmentState translucentBlendAttachment{
      .blendEnable = vk::True,
      .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
      .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
      .colorBlendOp = vk::BlendOp::eAdd,
      .srcAlphaBlendFactor = vk::BlendFactor::eOne,
      .dstAlphaBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
      .alphaBlendOp = vk::BlendOp::eAdd,
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
  vk::PipelineColorBlendStateCreateInfo translucentColorBlending{
      .logicOpEnable = vk::False, .attachmentCount = 1, .pAttachments = &translucentBlendAttachment};
  vk::PipelineDepthStencilStateCreateInfo translucentDepthStencil{.depthTestEnable = vk::True,
                                                                  .depthWriteEnable = vk::False,
                                                                  .depthCompareOp = vk::CompareOp::eLess,
                                                                  .depthBoundsTestEnable = vk::False,
                                                                  .stencilTestEnable = vk::False};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> translucentCreateInfoChain = {
      {.stageCount = 2,
       .pStages = translucentShaderStages,
       .pVertexInputState = &vertexInputInfo,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &rasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &translucentDepthStencil,
       .pColorBlendState = &translucentColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  translucentPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                           translucentCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());
  // The same with the lamps' code in: the water and the ice show the lamps' shine (see lampGlint() in common.slang). The frames that have lamps use this one.
  vk::PipelineShaderStageCreateInfo lampsTranslucentFragStageInfo = translucentFragShaderStageInfo;
  lampsTranslucentFragStageInfo.pSpecializationInfo = &lampsSpecialization;
  vk::PipelineShaderStageCreateInfo lampsTranslucentShaderStages[] = {vertShaderStageInfo, lampsTranslucentFragStageInfo};
  vk::GraphicsPipelineCreateInfo &translucentInfo = translucentCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>();
  translucentInfo.pStages = lampsTranslucentShaderStages;
  translucentPipelineLamps = vk::raii::Pipeline(device.getDevice(), nullptr, translucentInfo);

  // The shadow pipeline: only depth is written (no fragment shader, no color attachment), single sampled, and
  // both faces are drawn. The slope-scaled depth bias keeps surfaces from shadowing themselves at steep angles.
  vk::PipelineShaderStageCreateInfo shadowStageInfo{
      .stage = vk::ShaderStageFlagBits::eVertex, .module = shadowModule, .pName = "shadowVertMain"};

  // The depth-only shader reads just each vertex's position (location 0) and the draw's model matrix, so that
  // is all the pipeline's vertex input describes. The vertex buffer is still bound with the full vertex stride.
  std::vector<vk::VertexInputAttributeDescription> shadowAttributeDescriptions = {
      Vertex::getAttributeDescriptions()[0]};
  for (auto const &attribute : InstanceData::getAttributeDescriptions()) {
    shadowAttributeDescriptions.push_back(attribute);
  }
  vk::PipelineVertexInputStateCreateInfo shadowVertexInput{
      .vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size()),
      .pVertexBindingDescriptions = bindingDescriptions.data(),
      .vertexAttributeDescriptionCount = static_cast<uint32_t>(shadowAttributeDescriptions.size()),
      .pVertexAttributeDescriptions = shadowAttributeDescriptions.data()};
  vk::PipelineRasterizationStateCreateInfo shadowRasterizer{.depthClampEnable = vk::False,
                                                            .rasterizerDiscardEnable = vk::False,
                                                            .polygonMode = vk::PolygonMode::eFill,
                                                            .cullMode = vk::CullModeFlagBits::eNone,
                                                            .frontFace = vk::FrontFace::eCounterClockwise,
                                                            .depthBiasEnable = vk::True,
                                                            .depthBiasConstantFactor = 1.0f,
                                                            .depthBiasSlopeFactor = 1.5f,
                                                            .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo shadowMultisampling{.rasterizationSamples = vk::SampleCountFlagBits::e1,
                                                             .sampleShadingEnable = vk::False};
  vk::PipelineColorBlendStateCreateInfo shadowColorBlending{.logicOpEnable = vk::False, .attachmentCount = 0};
  // Which faces are skipped is set while recording, so that it can be changed while the game runs.
  std::vector<vk::DynamicState> shadowDynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                                                       vk::DynamicState::eCullMode};
  vk::PipelineDynamicStateCreateInfo shadowDynamicState{
      .dynamicStateCount = static_cast<uint32_t>(shadowDynamicStates.size()),
      .pDynamicStates = shadowDynamicStates.data()};
  vk::Format shadowDepthFormat = ShadowMap::getFormat();

  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> shadowCreateInfoChain = {
      {.stageCount = 1,
       .pStages = &shadowStageInfo,
       .pVertexInputState = &shadowVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &shadowRasterizer,
       .pMultisampleState = &shadowMultisampling,
       .pDepthStencilState = &depthStencil,
       .pColorBlendState = &shadowColorBlending,
       .pDynamicState = &shadowDynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 0, .depthAttachmentFormat = shadowDepthFormat}};
  shadowPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                      shadowCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The line pipeline: a list of line segments with their own vertex format. Depth is tested against the scene
  // but never written, and whether it is tested at all is set while recording, so the same pipeline draws lines
  // that are hidden by the terrain and lines that show through it.
  vk::PipelineShaderStageCreateInfo lineStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = lineModule, .pName = "lineVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = lineModule, .pName = "lineFragMain"}};
  auto lineBinding = DebugLineVertex::getBindingDescription();
  auto lineAttributes = DebugLineVertex::getAttributeDescriptions();
  vk::PipelineVertexInputStateCreateInfo lineVertexInput{
      .vertexBindingDescriptionCount = 1,
      .pVertexBindingDescriptions = &lineBinding,
      .vertexAttributeDescriptionCount = static_cast<uint32_t>(lineAttributes.size()),
      .pVertexAttributeDescriptions = lineAttributes.data()};
  vk::PipelineInputAssemblyStateCreateInfo lineInputAssembly{.topology = vk::PrimitiveTopology::eLineList};
  vk::PipelineRasterizationStateCreateInfo lineRasterizer{.depthClampEnable = vk::False,
                                                          .rasterizerDiscardEnable = vk::False,
                                                          .polygonMode = vk::PolygonMode::eFill,
                                                          .cullMode = vk::CullModeFlagBits::eNone,
                                                          .frontFace = vk::FrontFace::eCounterClockwise,
                                                          .depthBiasEnable = vk::False,
                                                          .lineWidth = 1.0f};
  vk::PipelineDepthStencilStateCreateInfo lineDepthStencil{.depthTestEnable = vk::True,
                                                           .depthWriteEnable = vk::False,
                                                           .depthCompareOp = vk::CompareOp::eLessOrEqual,
                                                           .depthBoundsTestEnable = vk::False,
                                                           .stencilTestEnable = vk::False};
  std::vector<vk::DynamicState> lineDynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor,
                                                     vk::DynamicState::eDepthTestEnable};
  vk::PipelineDynamicStateCreateInfo lineDynamicState{
      .dynamicStateCount = static_cast<uint32_t>(lineDynamicStates.size()),
      .pDynamicStates = lineDynamicStates.data()};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> lineCreateInfoChain = {
      {.stageCount = 2,
       .pStages = lineStages,
       .pVertexInputState = &lineVertexInput,
       .pInputAssemblyState = &lineInputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &lineRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &lineDepthStencil,
       .pColorBlendState = &colorBlending,
       .pDynamicState = &lineDynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  linePipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                    lineCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The cloud pipeline: sheets of triangles with just a position (x, y, sheet) each, blended over what is there,
  // depth tested but not written, and both faces drawn (the camera can be above or below a sheet).
  vk::PipelineShaderStageCreateInfo cloudStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = cloudModule, .pName = "cloudVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = cloudModule, .pName = "cloudFragMain"}};
  vk::VertexInputBindingDescription cloudBinding{
      .binding = 0, .stride = sizeof(glm::vec3), .inputRate = vk::VertexInputRate::eVertex};
  vk::VertexInputAttributeDescription cloudAttribute{
      .location = 0, .binding = 0, .format = vk::Format::eR32G32B32Sfloat, .offset = 0};
  vk::PipelineVertexInputStateCreateInfo cloudVertexInput{.vertexBindingDescriptionCount = 1,
                                                          .pVertexBindingDescriptions = &cloudBinding,
                                                          .vertexAttributeDescriptionCount = 1,
                                                          .pVertexAttributeDescriptions = &cloudAttribute};
  vk::PipelineRasterizationStateCreateInfo cloudRasterizer = rasterizer;
  cloudRasterizer.cullMode = vk::CullModeFlagBits::eNone;
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> cloudCreateInfoChain = {
      {.stageCount = 2,
       .pStages = cloudStages,
       .pVertexInputState = &cloudVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &cloudRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &translucentDepthStencil,
       .pColorBlendState = &translucentColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  cloudPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                     cloudCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The sky pipeline: one triangle that covers the whole picture, with no vertex input (the shader makes its corners from
  // the vertex number). It paints every pixel it covers, so nothing is blended, and it neither tests nor writes depth:
  // it is drawn first, and everything else paints over it.
  vk::PipelineShaderStageCreateInfo skyStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = skyModule, .pName = "skyVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = skyModule, .pName = "skyFragMain"}};
  vk::PipelineVertexInputStateCreateInfo skyVertexInput{};
  vk::PipelineRasterizationStateCreateInfo skyRasterizer = rasterizer;
  skyRasterizer.cullMode = vk::CullModeFlagBits::eNone;
  vk::PipelineDepthStencilStateCreateInfo skyDepthStencil{.depthTestEnable = vk::False,
                                                          .depthWriteEnable = vk::False,
                                                          .depthBoundsTestEnable = vk::False,
                                                          .stencilTestEnable = vk::False};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> skyCreateInfoChain = {
      {.stageCount = 2,
       .pStages = skyStages,
       .pVertexInputState = &skyVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &skyRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &skyDepthStencil,
       .pColorBlendState = &colorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  skyPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                   skyCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The rain and the snow: no vertex input (the shader makes the cylinders' corners from the vertex and instance numbers), blended over
  // what is there like the clouds, depth tested but not written, and both faces drawn.
  vk::PipelineShaderStageCreateInfo precipitationStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = precipitationModule, .pName = "precipVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = precipitationModule, .pName = "precipFragMain"}};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> precipitationCreateInfoChain = {
      {.stageCount = 2,
       .pStages = precipitationStages,
       .pVertexInputState = &skyVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &cloudRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &translucentDepthStencil,
       .pColorBlendState = &translucentColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  precipitationPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                             precipitationCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The glow of the lamps: the same (no vertex input, depth tested but not written, both faces), but added to what is there instead of blended over it.
  vk::PipelineShaderStageCreateInfo glowStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = glowModule, .pName = "glowVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = glowModule, .pName = "glowFragMain"}};
  vk::PipelineColorBlendAttachmentState glowBlendAttachment{
      .blendEnable = vk::True,
      .srcColorBlendFactor = vk::BlendFactor::eOne,
      .dstColorBlendFactor = vk::BlendFactor::eOne,
      .colorBlendOp = vk::BlendOp::eAdd,
      .srcAlphaBlendFactor = vk::BlendFactor::eZero,
      .dstAlphaBlendFactor = vk::BlendFactor::eOne,
      .alphaBlendOp = vk::BlendOp::eAdd,
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
  vk::PipelineColorBlendStateCreateInfo glowColorBlending{
      .logicOpEnable = vk::False, .attachmentCount = 1, .pAttachments = &glowBlendAttachment};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> glowCreateInfoChain = {
      {.stageCount = 2,
       .pStages = glowStages,
       .pVertexInputState = &skyVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &cloudRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &translucentDepthStencil,
       .pColorBlendState = &glowColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  glowPipeline = vk::raii::Pipeline(device.getDevice(), nullptr, glowCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The smoke, the steam and the sparks of the machines: the same again, blended as premultiplied color: what is there times what the particle lets through, plus the
  // particle's color (which is already times its opacity), so that a spark with an alpha of 0 only adds.
  vk::PipelineShaderStageCreateInfo particleStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = particlesModule, .pName = "particlesVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = particlesModule, .pName = "particlesFragMain"}};
  vk::PipelineColorBlendAttachmentState particleBlendAttachment{
      .blendEnable = vk::True,
      .srcColorBlendFactor = vk::BlendFactor::eOne,
      .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
      .colorBlendOp = vk::BlendOp::eAdd,
      .srcAlphaBlendFactor = vk::BlendFactor::eZero,
      .dstAlphaBlendFactor = vk::BlendFactor::eOne,
      .alphaBlendOp = vk::BlendOp::eAdd,
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG |
                        vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
  vk::PipelineColorBlendStateCreateInfo particleColorBlending{
      .logicOpEnable = vk::False, .attachmentCount = 1, .pAttachments = &particleBlendAttachment};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> particleCreateInfoChain = {
      {.stageCount = 2,
       .pStages = particleStages,
       .pVertexInputState = &skyVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &cloudRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &translucentDepthStencil,
       .pColorBlendState = &particleColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  particlePipeline = vk::raii::Pipeline(device.getDevice(), nullptr, particleCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  if (!device.supportsWireframe()) {
    return;
  }

  // The wireframe pipelines: the meshes' triangles drawn as lines, each mesh in a color of its own. Like the shadow pass
  // they only need each vertex's position, so they share its vertex input.
  vk::raii::ShaderModule wireModule = createShaderModule(device, readFile(shaderDirectory / "wireframe.spv"));
  vk::PipelineShaderStageCreateInfo wireStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = wireModule, .pName = "wireVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = wireModule, .pName = "wireFragMain"}};

  // Over the scene: only what the camera can see. The lines are exactly where the surfaces' edges are, so they are
  // moved a little toward the camera, and the test lets equal depths through.
  vk::PipelineRasterizationStateCreateInfo wireOverlayRasterizer = rasterizer;
  wireOverlayRasterizer.polygonMode = vk::PolygonMode::eLine;
  wireOverlayRasterizer.depthBiasEnable = vk::True;
  wireOverlayRasterizer.depthBiasConstantFactor = -2.0f;
  wireOverlayRasterizer.depthBiasSlopeFactor = -2.0f;
  vk::PipelineDepthStencilStateCreateInfo wireOverlayDepthStencil{.depthTestEnable = vk::True,
                                                                  .depthWriteEnable = vk::False,
                                                                  .depthCompareOp = vk::CompareOp::eLessOrEqual,
                                                                  .depthBoundsTestEnable = vk::False,
                                                                  .stencilTestEnable = vk::False};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> wireOverlayCreateInfoChain = {
      {.stageCount = 2,
       .pStages = wireStages,
       .pVertexInputState = &shadowVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &wireOverlayRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &wireOverlayDepthStencil,
       .pColorBlendState = &colorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  wireframeOverlayPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                                wireOverlayCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // On its own: every triangle, whichever way it faces, and nothing hides anything.
  vk::PipelineRasterizationStateCreateInfo wireOnlyRasterizer = rasterizer;
  wireOnlyRasterizer.polygonMode = vk::PolygonMode::eLine;
  wireOnlyRasterizer.cullMode = vk::CullModeFlagBits::eNone;
  vk::PipelineDepthStencilStateCreateInfo wireOnlyDepthStencil{.depthTestEnable = vk::False,
                                                               .depthWriteEnable = vk::False,
                                                               .depthBoundsTestEnable = vk::False,
                                                               .stencilTestEnable = vk::False};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> wireOnlyCreateInfoChain = {
      {.stageCount = 2,
       .pStages = wireStages,
       .pVertexInputState = &shadowVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &wireOnlyRasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &wireOnlyDepthStencil,
       .pColorBlendState = &colorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  wireframeOnlyPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                             wireOnlyCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());

  // The chunks' depth alone (for the wireframe-only view, whose lines write no depth, while occlusion culling works from the
  // depth of what was drawn): filled, depth tested and written, with the position-only vertex shader and nothing to shade.
  vk::PipelineColorBlendAttachmentState noColorAttachment{.blendEnable = vk::False, .colorWriteMask = {}};
  vk::PipelineColorBlendStateCreateInfo noColorBlending{
      .logicOpEnable = vk::False, .attachmentCount = 1, .pAttachments = &noColorAttachment};
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> wireDepthCreateInfoChain = {
      {.stageCount = 1,
       .pStages = &wireStages[0],
       .pVertexInputState = &shadowVertexInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &rasterizer,
       .pMultisampleState = &multisampling,
       .pDepthStencilState = &depthStencil,
       .pColorBlendState = &noColorBlending,
       .pDynamicState = &dynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &colorFormat, .depthAttachmentFormat = depthFormat}};
  wireframeDepthPipeline = vk::raii::Pipeline(device.getDevice(), nullptr,
                                              wireDepthCreateInfoChain.get<vk::GraphicsPipelineCreateInfo>());
  wireframeAvailable = true;
}
