#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <glm/glm.hpp>
#include <vulkan/vulkan_raii.hpp>

#include "Engine/Device.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/Swapchain.hpp"

/**
 * @brief Per-draw data, read by the vertex shader as per-instance vertex attributes (binding 1).
 *
 * Every draw is one instance, and an indirect draw command selects its element of the instance buffer
 * with its firstInstance.
 */
struct InstanceData {
  glm::mat4 model;

  /**
   * @brief Describe how the instance buffer is laid out for the pipeline's vertex input state.
   * @return The binding description (advances once per instance, not per vertex).
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 1, .stride = sizeof(InstanceData), .inputRate = vk::VertexInputRate::eInstance};
  }

  /**
   * @brief Describe the instance attributes: the four columns of the model matrix, at locations 5 to 8
   * (after the five vertex attributes).
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 4> getAttributeDescriptions() {
    std::array<vk::VertexInputAttributeDescription, 4> attributes;
    for (uint32_t column = 0; column < attributes.size(); ++column) {
      attributes[column] = {.location = 5 + column,
                            .binding = 1,
                            .format = vk::Format::eR32G32B32A32Sfloat,
                            .offset = static_cast<uint32_t>(offsetof(InstanceData, model) + column * sizeof(glm::vec4))};
    }
    return attributes;
  }
};

/**
 * @brief The forward-rendering graphics pipeline and the descriptor set layouts it expects.
 *
 * Shader interface: set 0 binding 0 is a per-frame uniform buffer (camera, lights; vertex and fragment
 * stages) and binding 1 the sun's shadow map (a comparison sampler, fragment stage); set 1 binding 0 is a
 * per-material texture array (fragment stage); vertex binding 0 is the mesh's Vertex data and vertex
 * binding 1 is the per-draw InstanceData. There are no push constants.
 *
 * Besides the forward pipeline there is a depth-only pipeline (vertex shader only) for rendering the
 * shadow map; it uses the same layout and vertex input.
 */
class Pipeline {
public:
  /**
   * @brief Create the descriptor set layouts, pipeline layout and graphics pipeline.
   * @param device The device to create them on.
   * @param swapchain Supplies the color/depth attachment formats the pipeline renders to.
   * @param shaderPath Path to the compiled SPIR-V shader (entry points vertMain / fragMain / shadowVertMain).
   */
  Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderPath);

  /**
   * @brief Get the graphics pipeline.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getPipeline() const { return graphicsPipeline; }

  /**
   * @brief Get the depth-only pipeline that renders the scene into a shadow map (see ShadowMap).
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getShadowPipeline() const { return shadowPipeline; }

  /**
   * @brief Get the pipeline layout (both descriptor set layouts).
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
  vk::raii::Pipeline shadowPipeline = nullptr;

  void createDescriptorSetLayouts(Device const &device);
  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                              std::filesystem::path const &shaderPath);
};
