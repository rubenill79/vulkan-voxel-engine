#include "Engine/Pipeline.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Mesh.hpp"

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
