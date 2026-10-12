#include "Engine/ModelRenderer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <utility>

#include "Engine/Frustum.hpp"
#include "Engine/Pipeline.hpp"
#include "Engine/ReadFile.hpp"
#include "Engine/ShadowMap.hpp"

namespace {

// What the fragment shader reads of a material (model.slang has the same): four numbers' worth of each of three vectors.
struct MaterialBlock {
  glm::vec4 baseColor;
  glm::vec4 emissive; // rgb: the glow, a: how strong the normal map is
  glm::vec4 params;   // x: metallic, y: roughness, z: occlusion strength, w: the alpha under which a pixel is left out (negative: none)
};

struct ModelVertexInput {
  static vk::VertexInputBindingDescription binding() {
    return {.binding = 0, .stride = sizeof(ModelVertex), .inputRate = vk::VertexInputRate::eVertex};
  }
  static std::array<vk::VertexInputAttributeDescription, 3> attributes() {
    return {{{.location = 0, .binding = 0, .format = vk::Format::eR32G32B32Sfloat, .offset = offsetof(ModelVertex, position)},
             {.location = 1, .binding = 0, .format = vk::Format::eR32G32B32Sfloat, .offset = offsetof(ModelVertex, normal)},
             {.location = 2, .binding = 0, .format = vk::Format::eR32G32Sfloat, .offset = offsetof(ModelVertex, texCoord)}}};
  }
};

// What the vectors' shader reads for each copy the camera sees: this frame's clip space matrix for it and the last frame's (model.slang has the same).
struct MotionData {
  glm::mat4 current;
  glm::mat4 previous;
};

vk::raii::ShaderModule createShaderModule(Device const &device, std::vector<char> const &code) {
  vk::ShaderModuleCreateInfo createInfo{.codeSize = code.size(), .pCode = reinterpret_cast<uint32_t const *>(code.data())};
  return vk::raii::ShaderModule{device.getDevice(), createInfo};
}

std::shared_ptr<Texture const> onePixel(Device const &device, std::array<uint8_t, 4> const &rgba, vk::Format format) {
  return std::make_shared<Texture const>(device, 1, 1, 1, std::span<uint8_t const>(rgba), vk::Filter::eLinear, format);
}

} // namespace

ModelRenderer::ModelRenderer(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory,
                             vk::DescriptorSetLayout globalSetLayout, uint32_t framesInFlight)
    : device(device) {
  // Set 1: the five pictures of a material, and its factors.
  std::array<vk::DescriptorSetLayoutBinding, 6> bindings{};
  for (uint32_t i = 0; i < 5; ++i) {
    bindings[i] = {.binding = i,
                   .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                   .descriptorCount = 1,
                   .stageFlags = vk::ShaderStageFlagBits::eFragment};
  }
  bindings[5] = {.binding = 5,
                 .descriptorType = vk::DescriptorType::eUniformBuffer,
                 .descriptorCount = 1,
                 .stageFlags = vk::ShaderStageFlagBits::eFragment};
  materialLayout = vk::raii::DescriptorSetLayout(
      device.getDevice(), vk::DescriptorSetLayoutCreateInfo{.bindingCount = static_cast<uint32_t>(bindings.size()), .pBindings = bindings.data()});

  // Set 0 is the same layout as the rest of the scene's, so what the renderer has bound stays bound.
  std::array<vk::DescriptorSetLayout, 2> setLayouts{globalSetLayout, *materialLayout};
  pipelineLayout = vk::raii::PipelineLayout(
      device.getDevice(), vk::PipelineLayoutCreateInfo{.setLayoutCount = static_cast<uint32_t>(setLayouts.size()), .pSetLayouts = setLayouts.data()});

  std::array<vk::DescriptorPoolSize, 2> poolSizes{{{.type = vk::DescriptorType::eCombinedImageSampler, .descriptorCount = 5 * MAX_PARTS},
                                                   {.type = vk::DescriptorType::eUniformBuffer, .descriptorCount = MAX_PARTS}}};
  pool = vk::raii::DescriptorPool(device.getDevice(), vk::DescriptorPoolCreateInfo{.flags = vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet,
                                                                                   .maxSets = MAX_PARTS,
                                                                                   .poolSizeCount = static_cast<uint32_t>(poolSizes.size()),
                                                                                   .pPoolSizes = poolSizes.data()});

  vk::DeviceSize const alignment = device.getPhysicalDevice().getProperties().limits.minUniformBufferOffsetAlignment;
  materialStride = std::max<vk::DeviceSize>(alignment, 1);
  materialStride = (sizeof(MaterialBlock) + materialStride - 1) / materialStride * materialStride;
  materialBuffer = Buffer(device, materialStride * MAX_PARTS, vk::BufferUsageFlagBits::eUniformBuffer,
                          vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
  std::memset(materialBuffer.map(), 0, static_cast<std::size_t>(materialStride * MAX_PARTS));

  whiteColor = onePixel(device, {255, 255, 255, 255}, vk::Format::eR8G8B8A8Srgb);
  whiteNumbers = onePixel(device, {255, 255, 255, 255}, vk::Format::eR8G8B8A8Unorm);
  flatNormal = onePixel(device, {128, 128, 255, 255}, vk::Format::eR8G8B8A8Unorm);
  frameBuffers.resize(framesInFlight);

  createPipelines(swapchain, shaderDirectory, false);
}

void ModelRenderer::createPipelines(Swapchain const &swapchain, std::filesystem::path const &shaderDirectory, bool rayTracingShaders) {
  // The pipelines. The scene's: the world's depth test, one opaque color (a material can be double sided: the cull mode is set for each).
  vk::raii::ShaderModule module = createShaderModule(device, readFile(shaderDirectory / (rayTracingShaders ? "model_rt.spv" : "model.spv")));
  vk::PipelineShaderStageCreateInfo sceneStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = module, .pName = "modelVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = module, .pName = "modelFragMain"}};
  vk::PipelineShaderStageCreateInfo shadowStage{.stage = vk::ShaderStageFlagBits::eVertex, .module = module, .pName = "modelShadowVertMain"};
  vk::PipelineShaderStageCreateInfo motionStages[] = {
      {.stage = vk::ShaderStageFlagBits::eVertex, .module = module, .pName = "modelMotionVertMain"},
      {.stage = vk::ShaderStageFlagBits::eFragment, .module = module, .pName = "modelMotionFragMain"}};

  std::array<vk::VertexInputBindingDescription, 2> bindingDescriptions = {ModelVertexInput::binding(), InstanceData::getBindingDescription()};
  std::vector<vk::VertexInputAttributeDescription> sceneAttributes;
  for (auto const &attribute : ModelVertexInput::attributes()) {
    sceneAttributes.push_back(attribute);
  }
  std::vector<vk::VertexInputAttributeDescription> shadowAttributes = {sceneAttributes[0]};
  for (auto const &attribute : InstanceData::getAttributeDescriptions()) {
    sceneAttributes.push_back(attribute);
    shadowAttributes.push_back(attribute);
  }
  vk::PipelineVertexInputStateCreateInfo sceneInput{.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size()),
                                                    .pVertexBindingDescriptions = bindingDescriptions.data(),
                                                    .vertexAttributeDescriptionCount = static_cast<uint32_t>(sceneAttributes.size()),
                                                    .pVertexAttributeDescriptions = sceneAttributes.data()};
  vk::PipelineVertexInputStateCreateInfo shadowInput = sceneInput;
  shadowInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(shadowAttributes.size());
  shadowInput.pVertexAttributeDescriptions = shadowAttributes.data();

  vk::PipelineInputAssemblyStateCreateInfo inputAssembly{.topology = vk::PrimitiveTopology::eTriangleList};
  vk::PipelineViewportStateCreateInfo viewportState{.viewportCount = 1, .scissorCount = 1};
  vk::PipelineRasterizationStateCreateInfo rasterizer{.depthClampEnable = vk::False,
                                                      .rasterizerDiscardEnable = vk::False,
                                                      .polygonMode = vk::PolygonMode::eFill,
                                                      .cullMode = vk::CullModeFlagBits::eBack,
                                                      .frontFace = vk::FrontFace::eCounterClockwise,
                                                      .depthBiasEnable = vk::False,
                                                      .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo multisampling{.rasterizationSamples = device.getMsaaSamples(), .sampleShadingEnable = vk::False};
  vk::PipelineDepthStencilStateCreateInfo depthStencil{.depthTestEnable = vk::True,
                                                       .depthWriteEnable = vk::True,
                                                       .depthCompareOp = vk::CompareOp::eLess,
                                                       .depthBoundsTestEnable = vk::False,
                                                       .stencilTestEnable = vk::False};
  vk::PipelineColorBlendAttachmentState colorBlendAttachment{
      .blendEnable = vk::False,
      .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA};
  vk::PipelineColorBlendStateCreateInfo colorBlending{.logicOpEnable = vk::False, .attachmentCount = 1, .pAttachments = &colorBlendAttachment};
  std::array<vk::DynamicState, 3> dynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor, vk::DynamicState::eCullMode};
  vk::PipelineDynamicStateCreateInfo dynamicState{.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size()), .pDynamicStates = dynamicStates.data()};

  vk::Format colorFormat = swapchain.getSurfaceFormat().format;
  vk::Format depthFormat = swapchain.getDepthFormat();
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> sceneChain = {
      {.stageCount = 2,
       .pStages = sceneStages,
       .pVertexInputState = &sceneInput,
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
  scenePipeline = vk::raii::Pipeline(device.getDevice(), nullptr, sceneChain.get<vk::GraphicsPipelineCreateInfo>());

  // The shadow map's: depth only, both faces (a model need not be closed), with the same bias as the world's.
  vk::PipelineRasterizationStateCreateInfo shadowRasterizer{.depthClampEnable = vk::False,
                                                            .rasterizerDiscardEnable = vk::False,
                                                            .polygonMode = vk::PolygonMode::eFill,
                                                            .cullMode = vk::CullModeFlagBits::eNone,
                                                            .frontFace = vk::FrontFace::eCounterClockwise,
                                                            .depthBiasEnable = vk::True,
                                                            .depthBiasConstantFactor = 1.0f,
                                                            .depthBiasSlopeFactor = 1.5f,
                                                            .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo shadowMultisampling{.rasterizationSamples = vk::SampleCountFlagBits::e1, .sampleShadingEnable = vk::False};
  vk::PipelineColorBlendStateCreateInfo shadowBlending{.logicOpEnable = vk::False, .attachmentCount = 0};
  std::array<vk::DynamicState, 2> shadowDynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
  vk::PipelineDynamicStateCreateInfo shadowDynamicState{.dynamicStateCount = static_cast<uint32_t>(shadowDynamicStates.size()),
                                                        .pDynamicStates = shadowDynamicStates.data()};
  vk::Format shadowDepthFormat = ShadowMap::getFormat();
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> shadowChain = {
      {.stageCount = 1,
       .pStages = &shadowStage,
       .pVertexInputState = &shadowInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &shadowRasterizer,
       .pMultisampleState = &shadowMultisampling,
       .pDepthStencilState = &depthStencil,
       .pColorBlendState = &shadowBlending,
       .pDynamicState = &shadowDynamicState,
       .layout = pipelineLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 0, .depthAttachmentFormat = shadowDepthFormat}};
  shadowPipeline = vk::raii::Pipeline(device.getDevice(), nullptr, shadowChain.get<vk::GraphicsPipelineCreateInfo>());

  // The motion vectors': drawn into a picture of two floats over the camera's own vectors, with the scene's depth read (not written) and a test that lets a
  // copy through where it is the nearest thing (the scene's resolved depth is the one of a sample, so "not behind it" with a little to spare).
  if (*motionLayout == vk::PipelineLayout{}) {
    vk::PushConstantRange const range{.stageFlags = vk::ShaderStageFlagBits::eVertex, .offset = 0, .size = sizeof(glm::vec4)};
    motionLayout = vk::raii::PipelineLayout(device.getDevice(), vk::PipelineLayoutCreateInfo{.pushConstantRangeCount = 1, .pPushConstantRanges = &range});
  }
  vk::VertexInputBindingDescription const motionBindings[2] = {ModelVertexInput::binding(),
                                                               {.binding = 1, .stride = sizeof(MotionData), .inputRate = vk::VertexInputRate::eInstance}};
  std::array<vk::VertexInputAttributeDescription, 9> motionAttributes;
  motionAttributes[0] = sceneAttributes[0];
  for (uint32_t i = 0; i < 8; ++i) {
    motionAttributes[1 + i] = {.location = 5 + i, .binding = 1, .format = vk::Format::eR32G32B32A32Sfloat, .offset = i * static_cast<uint32_t>(sizeof(glm::vec4))};
  }
  vk::PipelineVertexInputStateCreateInfo motionInput{.vertexBindingDescriptionCount = 2,
                                                     .pVertexBindingDescriptions = motionBindings,
                                                     .vertexAttributeDescriptionCount = static_cast<uint32_t>(motionAttributes.size()),
                                                     .pVertexAttributeDescriptions = motionAttributes.data()};
  vk::PipelineRasterizationStateCreateInfo motionRasterizer{.polygonMode = vk::PolygonMode::eFill,
                                                            .cullMode = vk::CullModeFlagBits::eNone,
                                                            .frontFace = vk::FrontFace::eCounterClockwise,
                                                            .lineWidth = 1.0f};
  vk::PipelineMultisampleStateCreateInfo motionMultisampling{.rasterizationSamples = vk::SampleCountFlagBits::e1};
  vk::PipelineDepthStencilStateCreateInfo motionDepth{.depthTestEnable = vk::True,
                                                      .depthWriteEnable = vk::False,
                                                      .depthCompareOp = vk::CompareOp::eLessOrEqual,
                                                      .depthBoundsTestEnable = vk::False,
                                                      .stencilTestEnable = vk::False};
  vk::PipelineColorBlendAttachmentState motionBlendAttachment{.blendEnable = vk::False,
                                                              .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG};
  vk::PipelineColorBlendStateCreateInfo motionBlending{.attachmentCount = 1, .pAttachments = &motionBlendAttachment};
  std::array<vk::DynamicState, 2> motionDynamicStates = {vk::DynamicState::eViewport, vk::DynamicState::eScissor};
  vk::PipelineDynamicStateCreateInfo motionDynamic{.dynamicStateCount = static_cast<uint32_t>(motionDynamicStates.size()),
                                                   .pDynamicStates = motionDynamicStates.data()};
  vk::Format motionFormat = vk::Format::eR16G16Sfloat; // (Upscaler::motionFormat)
  vk::StructureChain<vk::GraphicsPipelineCreateInfo, vk::PipelineRenderingCreateInfo> motionChain = {
      {.stageCount = 2,
       .pStages = motionStages,
       .pVertexInputState = &motionInput,
       .pInputAssemblyState = &inputAssembly,
       .pViewportState = &viewportState,
       .pRasterizationState = &motionRasterizer,
       .pMultisampleState = &motionMultisampling,
       .pDepthStencilState = &motionDepth,
       .pColorBlendState = &motionBlending,
       .pDynamicState = &motionDynamic,
       .layout = motionLayout,
       .renderPass = nullptr},
      {.colorAttachmentCount = 1, .pColorAttachmentFormats = &motionFormat, .depthAttachmentFormat = depthFormat}};
  motionPipeline = vk::raii::Pipeline(device.getDevice(), nullptr, motionChain.get<vk::GraphicsPipelineCreateInfo>());
}

std::shared_ptr<Model const> ModelRenderer::createModel(ModelData const &data) {
  if (data.vertices.empty() || data.indices.empty() || data.primitives.empty()) {
    throw std::runtime_error("model " + data.name + " has nothing to draw");
  }
  if (partsUsed + data.primitives.size() > MAX_PARTS) {
    throw std::runtime_error("model " + data.name + ": there are too many materials in the models (" + std::to_string(MAX_PARTS) + " at most)");
  }
  auto model = std::make_shared<Model>(data.name, data.boundsMin, data.boundsMax, static_cast<uint32_t>(data.indices.size() / 3));
  model->vertexCount = static_cast<uint32_t>(data.vertices.size());
  // With ray tracing the buffers can also be the input of an acceleration structure build, and are read through their addresses by the shaders.
  vk::BufferUsageFlags const rayTracingUsage = device.supportsRayTracing()
                                                   ? vk::BufferUsageFlagBits::eShaderDeviceAddress | vk::BufferUsageFlagBits::eAccelerationStructureBuildInputReadOnlyKHR
                                                   : vk::BufferUsageFlags{};
  model->vertexBuffer = Buffer::createDeviceLocal(device, std::span<ModelVertex const>(data.vertices), vk::BufferUsageFlagBits::eVertexBuffer | rayTracingUsage);
  model->indexBuffer = Buffer::createDeviceLocal(device, std::span<uint32_t const>(data.indices), vk::BufferUsageFlagBits::eIndexBuffer | rayTracingUsage);

  // A picture becomes a texture once, in the way its use reads it: colors are sRGB, numbers are not.
  std::map<std::pair<int, bool>, std::shared_ptr<Texture const>> made;
  auto textureFor = [&](int image, bool color, std::shared_ptr<Texture const> const &standIn) {
    if (image < 0 || static_cast<std::size_t>(image) >= data.images.size()) {
      return standIn;
    }
    auto &texture = made[{image, color}];
    if (!texture) {
      ModelImage const &source = data.images[static_cast<std::size_t>(image)];
      texture = std::make_shared<Texture const>(device, source.width, source.height, 1, std::span<uint8_t const>(source.rgba), vk::Filter::eLinear,
                                                color ? vk::Format::eR8G8B8A8Srgb : vk::Format::eR8G8B8A8Unorm);
      model->textures.push_back(texture);
    }
    return texture;
  };

  for (ModelPrimitive const &primitive : data.primitives) {
    if (primitive.material >= data.materials.size() || std::size_t{primitive.firstIndex} + primitive.indexCount > data.indices.size()) {
      throw std::runtime_error("model " + data.name + " has a part that reaches past its data");
    }
    ModelMaterial const &material = data.materials[primitive.material];
    Model::Part part;
    part.firstIndex = primitive.firstIndex;
    part.indexCount = primitive.indexCount;
    part.doubleSided = material.doubleSided;

    vk::DescriptorSetAllocateInfo allocInfo{.descriptorPool = *pool, .descriptorSetCount = 1, .pSetLayouts = &*materialLayout};
    part.descriptorSet = std::move(device.getDevice().allocateDescriptorSets(allocInfo).front());

    std::array<std::shared_ptr<Texture const>, 5> textures = {textureFor(material.baseColorImage, true, whiteColor),
                                                              textureFor(material.metallicRoughnessImage, false, whiteNumbers),
                                                              textureFor(material.normalImage, false, flatNormal),
                                                              textureFor(material.occlusionImage, false, whiteNumbers),
                                                              textureFor(material.emissiveImage, true, whiteColor)};
    part.pictures = textures;
    std::array<vk::DescriptorImageInfo, 5> imageInfos;
    std::array<vk::WriteDescriptorSet, 6> writes;
    for (uint32_t i = 0; i < 5; ++i) {
      imageInfos[i] = {.sampler = textures[i]->getSampler(), .imageView = textures[i]->getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
      writes[i] = {.dstSet = *part.descriptorSet,
                   .dstBinding = i,
                   .dstArrayElement = 0,
                   .descriptorCount = 1,
                   .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                   .pImageInfo = &imageInfos[i]};
    }
    MaterialBlock block{.baseColor = material.baseColor,
                        .emissive = glm::vec4(material.emissive, material.normalScale),
                        .params = glm::vec4(material.metallic, material.roughness, material.occlusionStrength,
                                            material.alphaMask ? material.alphaCutoff : -1.0f)};
    std::memcpy(static_cast<char *>(materialBuffer.map()) + partsUsed * materialStride, &block, sizeof(block));
    vk::DescriptorBufferInfo bufferInfo{.buffer = materialBuffer.getBuffer(), .offset = partsUsed * materialStride, .range = sizeof(MaterialBlock)};
    writes[5] = {.dstSet = *part.descriptorSet,
                 .dstBinding = 5,
                 .dstArrayElement = 0,
                 .descriptorCount = 1,
                 .descriptorType = vk::DescriptorType::eUniformBuffer,
                 .pBufferInfo = &bufferInfo};
    device.getDevice().updateDescriptorSets(writes, {});
    ++partsUsed;
    model->parts.push_back(std::move(part));
  }
  // The model's average color, for the rays that hit it from afar: the parts' base colors times the mean of their pictures, by their share of the triangles.
  glm::vec3 sum(0.0f);
  float weight = 0.0f;
  for (ModelPrimitive const &primitive : data.primitives) {
    ModelMaterial const &material = data.materials[primitive.material];
    glm::vec3 color(material.baseColor);
    if (material.baseColorImage >= 0 && static_cast<std::size_t>(material.baseColorImage) < data.images.size()) {
      ModelImage const &image = data.images[static_cast<std::size_t>(material.baseColorImage)];
      glm::vec3 mean(0.0f);
      std::size_t const pixels = image.rgba.size() / 4;
      std::size_t const step = std::max<std::size_t>(1, pixels / 4096);
      std::size_t taken = 0;
      for (std::size_t i = 0; i < pixels; i += step, ++taken) {
        glm::vec3 const texel(image.rgba[i * 4] / 255.0f, image.rgba[i * 4 + 1] / 255.0f, image.rgba[i * 4 + 2] / 255.0f);
        mean += texel * texel; // (squared: sRGB to linear, near enough for an average)
      }
      color *= mean / static_cast<float>(std::max<std::size_t>(taken, 1));
    }
    sum += color * static_cast<float>(primitive.indexCount);
    weight += static_cast<float>(primitive.indexCount);
  }
  model->averageColor = sum / std::max(weight, 1.0f);
  models.push_back(model);
  return model;
}

void ModelRenderer::setAnisotropy(float level) {
  for (std::shared_ptr<Model const> const &model : models) {
    for (std::shared_ptr<Texture const> const &texture : model->textures) {
      texture->setAnisotropy(device, level);
    }
    for (Model::Part const &part : model->parts) {
      std::array<vk::DescriptorImageInfo, 5> imageInfos;
      std::array<vk::WriteDescriptorSet, 5> writes;
      for (uint32_t i = 0; i < 5; ++i) {
        imageInfos[i] = {.sampler = part.pictures[i]->getSampler(), .imageView = part.pictures[i]->getImageView(), .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal};
        writes[i] = {.dstSet = *part.descriptorSet,
                     .dstBinding = i,
                     .dstArrayElement = 0,
                     .descriptorCount = 1,
                     .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                     .pImageInfo = &imageInfos[i]};
      }
      device.getDevice().updateDescriptorSets(writes, {});
    }
  }
}

void ModelRenderer::prepare(uint32_t frame, glm::mat4 const &viewProjection, bool motion, glm::mat4 const &previousViewProjection) {
  allRuns.clear();
  visibleRuns.clear();
  previous.swap(prepared);
  prepared.clear();
  instanceCount = static_cast<uint32_t>(pending.size());
  visibleCount = 0;
  if (pending.empty()) {
    return;
  }
  // The copies of one model next to each other, so that each model is one run.
  std::ranges::stable_sort(pending, [](Instance const &a, Instance const &b) { return a.model < b.model; });

  // Which ones the camera can see: a sphere round each, as big as the model's box is.
  Frustum const frustum(viewProjection);
  visibleScratch.clear();
  for (std::size_t i = 0; i < pending.size(); ++i) {
    Instance const &instance = pending[i];
    glm::vec3 const middle = 0.5f * (instance.model->getBoundsMin() + instance.model->getBoundsMax());
    float const radius = 0.5f * glm::length(instance.model->getBoundsMax() - instance.model->getBoundsMin());
    float const scale = std::max({glm::length(glm::vec3(instance.transform[0])), glm::length(glm::vec3(instance.transform[1])),
                                  glm::length(glm::vec3(instance.transform[2]))});
    glm::vec3 const center = glm::vec3(instance.transform * glm::vec4(middle, 1.0f));
    glm::vec3 const reach(radius * scale);
    if (frustum.intersectsBox(center - reach, center + reach)) {
      visibleScratch.push_back(static_cast<uint32_t>(i));
    }
  }
  visibleCount = static_cast<uint32_t>(visibleScratch.size());

  FrameBuffer &buffer = frameBuffers[frame];
  uint32_t const needed = instanceCount + visibleCount;
  if (needed > buffer.capacity) {
    // (The frame slot's fence was waited on, so the GPU is done with the old buffer.)
    uint32_t const capacity = std::max({needed, buffer.capacity * 2, 256u});
    buffer.instances = Buffer(device, vk::DeviceSize{capacity} * sizeof(InstanceData), vk::BufferUsageFlagBits::eVertexBuffer,
                              vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
    buffer.capacity = capacity;
  }
  auto *out = static_cast<InstanceData *>(buffer.instances.map());
  auto addRun = [](std::vector<Run> &runs, Model const *model, uint32_t first) {
    if (!runs.empty() && runs.back().model == model) {
      ++runs.back().count;
    } else {
      runs.push_back({model, first, 1});
    }
  };
  for (uint32_t i = 0; i < instanceCount; ++i) {
    out[i].model = pending[i].transform;
    addRun(allRuns, pending[i].model, i);
  }
  for (uint32_t i = 0; i < visibleCount; ++i) {
    Instance const &instance = pending[visibleScratch[i]];
    out[instanceCount + i].model = instance.transform;
    addRun(visibleRuns, instance.model, instanceCount + i);
  }
  prepared.swap(pending);
  pending.clear();

  if (motion && visibleCount > 0) {
    // Where each copy the camera sees was in the last frame: the nearest copy of the same model there (within a block and a half), since the copies have no
    // identity from frame to frame. A copy that stood still finds itself; one that moved a little (an item on a belt, a part that turns) finds where it was; one
    // that is new has no past, and its vector is the camera's alone.
    if (visibleCount > buffer.motionCapacity) {
      uint32_t const capacity = std::max({visibleCount, buffer.motionCapacity * 2, 256u});
      buffer.motion = Buffer(device, vk::DeviceSize{capacity} * sizeof(MotionData), vk::BufferUsageFlagBits::eVertexBuffer,
                             vk::MemoryPropertyFlagBits::eHostVisible | vk::MemoryPropertyFlagBits::eHostCoherent);
      buffer.motionCapacity = capacity;
    }
    auto *vectors = static_cast<MotionData *>(buffer.motion.map());
    glm::dmat4 const currentVp(viewProjection);
    glm::dmat4 const previousVp(previousViewProjection);
    constexpr float REACH = 1.5f;
    std::size_t previousFirst = 0;
    Model const *group = nullptr;
    std::size_t previousEnd = 0;
    for (uint32_t i = 0; i < visibleCount; ++i) {
      Instance const &instance = prepared[visibleScratch[i]];
      if (instance.model != group) {
        // The copies of this model in the last frame, by x (both lists are sorted by the model's address).
        group = instance.model;
        auto const first = std::ranges::lower_bound(previous, group, std::less<>(), &Instance::model);
        previousFirst = static_cast<std::size_t>(first - previous.begin());
        previousEnd = previousFirst;
        while (previousEnd < previous.size() && previous[previousEnd].model == group) {
          ++previousEnd;
        }
        previousByX.clear();
        for (std::size_t j = previousFirst; j < previousEnd; ++j) {
          previousByX.emplace_back(previous[j].transform[3].x, static_cast<uint32_t>(j));
        }
        std::ranges::sort(previousByX);
      }
      glm::vec3 const position(instance.transform[3]);
      glm::mat4 const *match = &instance.transform;
      float best = REACH * REACH;
      auto candidate = std::ranges::lower_bound(previousByX, std::make_pair(position.x - REACH, 0u));
      for (; candidate != previousByX.end() && candidate->first <= position.x + REACH; ++candidate) {
        glm::vec3 const delta = glm::vec3(previous[candidate->second].transform[3]) - position;
        float const distance2 = glm::dot(delta, delta);
        if (distance2 <= best) {
          best = distance2;
          match = &previous[candidate->second].transform;
        }
      }
      vectors[i].current = glm::mat4(currentVp * glm::dmat4(instance.transform));
      vectors[i].previous = glm::mat4(previousVp * glm::dmat4(*match));
    }
  }
}

void ModelRenderer::drawRuns(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, std::vector<Run> const &runs, bool withMaterials) const {
  for (Run const &run : runs) {
    Model const &model = *run.model;
    std::array<vk::Buffer, 2> vertexBuffers = {model.vertexBuffer.getBuffer(), frameBuffers[frame].instances.getBuffer()};
    std::array<vk::DeviceSize, 2> offsets = {0, 0};
    commandBuffer.bindVertexBuffers(0, vertexBuffers, offsets);
    commandBuffer.bindIndexBuffer(model.indexBuffer.getBuffer(), 0, vk::IndexType::eUint32);
    for (Model::Part const &part : model.parts) {
      if (withMaterials) {
        commandBuffer.bindDescriptorSets(vk::PipelineBindPoint::eGraphics, *pipelineLayout, 1, *part.descriptorSet, nullptr);
        commandBuffer.setCullMode(part.doubleSided ? vk::CullModeFlagBits::eNone : vk::CullModeFlagBits::eBack);
      }
      commandBuffer.drawIndexed(part.indexCount, run.count, part.firstIndex, 0, run.first);
    }
  }
}

void ModelRenderer::recordMotion(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, vk::Extent2D extent, glm::vec2 jitterNdc, vk::ImageView motionView,
                                 vk::ImageView depthView) const {
  if (visibleRuns.empty() || frameBuffers[frame].motionCapacity == 0) {
    return;
  }
  vk::Rect2D const area{.offset = {0, 0}, .extent = extent};
  vk::RenderingAttachmentInfo color{.imageView = motionView,
                                    .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                                    .loadOp = vk::AttachmentLoadOp::eLoad,
                                    .storeOp = vk::AttachmentStoreOp::eStore};
  vk::RenderingAttachmentInfo depth{.imageView = depthView,
                                    .imageLayout = vk::ImageLayout::eDepthStencilReadOnlyOptimal,
                                    .loadOp = vk::AttachmentLoadOp::eLoad,
                                    .storeOp = vk::AttachmentStoreOp::eNone};
  commandBuffer.beginRendering(vk::RenderingInfo{
      .renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color, .pDepthAttachment = &depth});
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *motionPipeline);
  // (The scene's flipped viewport: clip y goes up while the picture's rows go down.)
  commandBuffer.setViewport(0, vk::Viewport(0.0f, static_cast<float>(extent.height), static_cast<float>(extent.width), -static_cast<float>(extent.height), 0.0f, 1.0f));
  commandBuffer.setScissor(0, area);
  glm::vec4 const push(jitterNdc.x, jitterNdc.y, 0.0f, 0.0f);
  commandBuffer.pushConstants<glm::vec4>(*motionLayout, vk::ShaderStageFlagBits::eVertex, 0, push);
  // The vectors are in the order of the visible copies, which are the visible runs' (a run's first is counted from the end of the whole list).
  uint32_t motionIndex = 0;
  for (Run const &run : visibleRuns) {
    Model const &model = *run.model;
    std::array<vk::Buffer, 2> vertexBuffers = {model.vertexBuffer.getBuffer(), frameBuffers[frame].motion.getBuffer()};
    std::array<vk::DeviceSize, 2> offsets = {0, 0};
    commandBuffer.bindVertexBuffers(0, vertexBuffers, offsets);
    commandBuffer.bindIndexBuffer(model.indexBuffer.getBuffer(), 0, vk::IndexType::eUint32);
    for (Model::Part const &part : model.parts) {
      commandBuffer.drawIndexed(part.indexCount, run.count, part.firstIndex, 0, motionIndex);
    }
    motionIndex += run.count;
  }
  commandBuffer.endRendering();
}

void ModelRenderer::recordShadow(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame) const {
  if (allRuns.empty()) {
    return;
  }
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *shadowPipeline);
  drawRuns(commandBuffer, frame, allRuns, false);
}

void ModelRenderer::recordScene(vk::raii::CommandBuffer const &commandBuffer, uint32_t frame, bool onlyVisible) const {
  std::vector<Run> const &runs = onlyVisible ? visibleRuns : allRuns;
  if (runs.empty()) {
    return;
  }
  commandBuffer.bindPipeline(vk::PipelineBindPoint::eGraphics, *scenePipeline);
  drawRuns(commandBuffer, frame, runs, true);
}
