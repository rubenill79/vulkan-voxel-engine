#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Device.hpp"
#include "Swapchain.hpp"

class Pipeline {
public:
  Pipeline() = default;
  explicit Pipeline(Device const &device, Swapchain const &swapchain);

  vk::raii::Pipeline const &getPipeline() const { return graphicsPipeline; }
  vk::raii::PipelineLayout const &getPipelineLayout() const {
    return pipelineLayout;
  }
  std::vector<vk::raii::DescriptorSet> const &getDescriptorSets() const {
    return descriptorSets;
  }

private:
  vk::raii::DescriptorSetLayout descriptorSetLayout = nullptr;
  vk::raii::PipelineLayout pipelineLayout = nullptr;
  vk::raii::Pipeline graphicsPipeline = nullptr;

  vk::raii::DescriptorPool descriptorPool = nullptr;
  std::vector<vk::raii::DescriptorSet> descriptorSets;

  void createDescriptorSetLayout(Device const &device);
  void createGraphicsPipeline(Device const &device, Swapchain const &swapchain);
  void createDescriptorPool(Device const &device);
  void createDescriptorSets(Device const &device);

  [[nodiscard]] vk::raii::ShaderModule
  createShaderModule(Device const &device, const std::vector<char> &code) const;

  static std::vector<char> readFile(const std::string &filename);
};
