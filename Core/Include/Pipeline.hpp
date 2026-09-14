#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Swapchain.hpp"

class Pipeline {
public:
  Pipeline() = default;
  explicit Pipeline(Device const &device, Swapchain const &swapchain);

  vk::raii::Pipeline const &getPipeline() const { return graphicsPipeline; }

private:
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline graphicsPipeline = nullptr;

  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain);

  [[nodiscard]] vk::raii::ShaderModule
  createShaderModule(Device const &device, const std::vector<char> &code) const;

  static std::vector<char> readFile(const std::string &filename);
};
