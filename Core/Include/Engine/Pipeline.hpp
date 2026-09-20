#pragma once

#include <array>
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
 * @brief The forward-rendering graphics pipeline and the descriptor set layouts / push constants it
 * expects.
 *
 * Shader interface: set 0 binding 0 is a per-frame uniform buffer (view/proj, vertex stage); set 1
 * binding 0 is a per-material combined image sampler (fragment stage); the per-draw model matrix is
 * a push constant (vertex stage).
 */
class Pipeline {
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
