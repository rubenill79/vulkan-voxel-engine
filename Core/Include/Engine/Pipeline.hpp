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
 * @brief One end of a debug line: where it is and what color it is drawn in (linear RGB, unlit).
 */
struct DebugLineVertex {
  glm::vec3 position;
  glm::vec3 color;

  /**
   * @brief Describe how the debug line vertex buffer is laid out for the pipeline's vertex input state.
   * @return The binding description.
   */
  static vk::VertexInputBindingDescription getBindingDescription() {
    return {.binding = 0, .stride = sizeof(DebugLineVertex), .inputRate = vk::VertexInputRate::eVertex};
  }

  /**
   * @brief Describe the vertex attributes: the position at location 0 and the color at location 1.
   * @return The attribute descriptions.
   */
  static std::array<vk::VertexInputAttributeDescription, 2> getAttributeDescriptions() {
    return {{{.location = 0,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(DebugLineVertex, position)},
             {.location = 1,
              .binding = 0,
              .format = vk::Format::eR32G32B32Sfloat,
              .offset = offsetof(DebugLineVertex, color)}}};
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
 * shadow map, a translucent variant of the forward pipeline, and a line pipeline for debug lines; they use
 * the same layout, and all but the line pipeline the same vertex input.
 */
class Pipeline {
public:
  /**
   * @brief Create the descriptor set layouts, pipeline layout and graphics pipeline.
   * @param device The device to create them on.
   * @param swapchain Supplies the color/depth attachment formats the pipeline renders to.
   * @param shaderDirectory Where the compiled SPIR-V shaders are: scene.spv (vertMain / fragMain), shadow.spv
   * (shadowVertMain), lines.spv (lineVertMain / lineFragMain) and cloud.spv (cloudVertMain / cloudFragMain).
   */
  Pipeline(Device const &device, Swapchain const &swapchain, std::filesystem::path const &shaderDirectory);

  /**
   * @brief Get the graphics pipeline.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getPipeline() const { return graphicsPipeline; }

  /**
   * @brief Get the pipeline for see-through surfaces (water, glass): like the forward pipeline, but the
   * fragment's alpha blends it with what is behind it, and it doesn't write depth (so it never hides anything
   * drawn after it). Draw it after everything opaque.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getTranslucentPipeline() const { return translucentPipeline; }

  /**
   * @brief Get the pipeline that draws debug lines (a list of DebugLineVertex pairs, one pixel wide, unlit).
   * Whether they are hidden by what is in front of them is a dynamic state: set it with setDepthTestEnable().
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getLinePipeline() const { return linePipeline; }

  /**
   * @brief Get the pipeline that draws the clouds: big translucent sheets whose vertices are (x, y, sheet) with x and y
   * from -1 to 1 (see cloud.slang). Depth is tested but not written, and both faces are drawn. Draw it after
   * everything else in the scene.
   * @return The pipeline.
   */
  vk::raii::Pipeline const &getCloudPipeline() const { return cloudPipeline; }

  /**
   * @brief Get the depth-only pipeline that renders the scene into a shadow map (see ShadowMap). Which faces it
   * skips (none, the front ones or the back ones) is a dynamic state, set with the command buffer's setCullMode() while
   * recording.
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
  vk::raii::Pipeline translucentPipeline = nullptr;
  vk::raii::Pipeline linePipeline = nullptr;
  vk::raii::Pipeline cloudPipeline = nullptr;
  vk::raii::Pipeline shadowPipeline = nullptr;

  void createDescriptorSetLayouts(Device const &device);
  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain,
                              std::filesystem::path const &shaderDirectory);
};
