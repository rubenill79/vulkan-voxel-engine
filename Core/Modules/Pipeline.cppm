module;

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

export module Engine.Pipeline;

import Engine.Device;
import Engine.Mesh;
import Engine.Swapchain;

namespace {

std::vector<char> readFile(std::filesystem::path const &filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);
  if (!file.is_open()) {
    throw std::runtime_error("failed to open file: " + filename.string());
  }
  std::vector<char> buffer(file.tellg());
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  file.close();
  return buffer;
}

vk::raii::ShaderModule createShaderModule(Device const &device, const std::vector<char> &code) {
  vk::ShaderModuleCreateInfo createInfo{.codeSize = code.size(),
                                        .pCode = reinterpret_cast<const uint32_t *>(code.data())};
  return vk::raii::ShaderModule{device.getDevice(), createInfo};
}

} // namespace

/**
 * @brief The forward-rendering graphics pipeline and the descriptor set layouts / push constants it
 * expects.
 *
 * Shader interface: set 0 binding 0 is a per-frame uniform buffer (view/proj, vertex stage); set 1
 * binding 0 is a per-material combined image sampler (fragment stage); the per-draw model matrix is
 * a push constant (vertex stage).
 */
export class Pipeline {
public:
  /**
   * @brief Create the descriptor set layouts, pipeline layout and graphics pipeline.
   * @param device The device to create them on.
   * @param swapchain Supplies the color/depth attachment formats the pipeline renders to.
   * @param shaderPath Path to the compiled SPIR-V shader (entry points vertMain / fragMain).
   */
  Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderPath);

  /**
   * @brief Get the graphics pipeline.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getPipeline() const { return graphicsPipeline; }

  /**
   * @brief Get the pipeline layout (both descriptor set layouts plus the model push constant).
   * @return The pipeline layout.
   */
  vk::raii::PipelineLayout const &getPipelineLayout() const { return pipelineLayout; }

  /**
   * @brief Get the layout of set 0, the per-frame global uniforms.
   * @return The descriptor set layout.
   */
  vk::raii::DescriptorSetLayout const &getGlobalSetLayout() const { return globalSetLayout; }

  /**
   * @brief Get the layout of set 1, the per-material texture.
   * @return The descriptor set layout.
   */
  vk::raii::DescriptorSetLayout const &getMaterialSetLayout() const { return materialSetLayout; }

private:
  vk::raii::DescriptorSetLayout globalSetLayout = nullptr;
  vk::raii::DescriptorSetLayout materialSetLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline graphicsPipeline = nullptr;

  void createDescriptorSetLayouts(Device const &device);
  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                              std::filesystem::path const &shaderPath);
};

Pipeline::Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderPath) {
  createDescriptorSetLayouts(device);
  createGraphicsPipeline(device, swapchain, shaderPath);
}

void Pipeline::createDescriptorSetLayouts(Device const &device) {
  vk::DescriptorSetLayoutBinding globalBinding{.binding = 0,
                                               .descriptorType = vk::DescriptorType::eUniformBuffer,
                                               .descriptorCount = 1,
                                               .stageFlags = vk::ShaderStageFlagBits::eVertex};
  vk::DescriptorSetLayoutCreateInfo globalLayoutInfo{.bindingCount = 1, .pBindings = &globalBinding};
  globalSetLayout = vk::raii::DescriptorSetLayout(device.getDevice(), globalLayoutInfo);

  vk::DescriptorSetLayoutBinding materialBinding{.binding = 0,
                                                 .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                                                 .descriptorCount = 1,
                                                 .stageFlags = vk::ShaderStageFlagBits::eFragment};
  vk::DescriptorSetLayoutCreateInfo materialLayoutInfo{.bindingCount = 1, .pBindings = &materialBinding};
  materialSetLayout = vk::raii::DescriptorSetLayout(device.getDevice(), materialLayoutInfo);
}

void Pipeline::createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                                      std::filesystem::path const &shaderPath) {
  vk::raii::ShaderModule shaderModule = createShaderModule(device, readFile(shaderPath));

  vk::PipelineShaderStageCreateInfo vertShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eVertex, .module = shaderModule, .pName = "vertMain"};
  vk::PipelineShaderStageCreateInfo fragShaderStageInfo{
      .stage = vk::ShaderStageFlagBits::eFragment, .module = shaderModule, .pName = "fragMain"};
  vk::PipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

  auto bindingDescription = Vertex::getBindingDescription();
  auto attributeDescriptions = Vertex::getAttributeDescriptions();
  vk::PipelineVertexInputStateCreateInfo vertexInputInfo{
      .vertexBindingDescriptionCount = 1,
      .pVertexBindingDescriptions = &bindingDescription,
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
  vk::PushConstantRange modelPushConstant{
      .stageFlags = vk::ShaderStageFlagBits::eVertex, .offset = 0, .size = sizeof(glm::mat4)};
  vk::PipelineLayoutCreateInfo pipelineLayoutInfo{.setLayoutCount = static_cast<uint32_t>(setLayouts.size()),
                                                  .pSetLayouts = setLayouts.data(),
                                                  .pushConstantRangeCount = 1,
                                                  .pPushConstantRanges = &modelPushConstant};
  pipelineLayout = vk::raii::PipelineLayout(device.getDevice(), pipelineLayoutInfo);

  vk::Format colorFormat = swapchain.getSurfaceFormat().format;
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
}
