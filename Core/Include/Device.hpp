#pragma once

#include <vulkan/vulkan_raii.hpp>

constexpr uint32_t MAX_FRAMES_IN_FLIGHT = 2;

class Device {
public:
  Device() = default;
  explicit Device(vk::raii::Instance const &instance,
                  vk::raii::SurfaceKHR const &surface);

  vk::raii::PhysicalDevice const &getPhysicalDevice() const {
    return physicalDevice;
  }
  vk::raii::Device const &getDevice() const { return device; }
  vk::raii::Queue const &getQueue() const { return queue; }
  std::vector<vk::raii::CommandBuffer> const &getCommandBuffers() const {
    return commandBuffers;
  }

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  vk::raii::Device device = nullptr;
  uint32_t queueIndex = ~0;
  vk::raii::Queue queue = nullptr;
  vk::raii::CommandPool commandPool = nullptr;
  std::vector<vk::raii::CommandBuffer> commandBuffers;

  void pickPhysicalDevice(vk::raii::Instance const &instance,
                          vk::raii::SurfaceKHR const &surface);
  void createLogicalDevice(vk::raii::SurfaceKHR const &surface);
  void createCommandPool();
  void createCommandBuffers();

  bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice,
                        vk::raii::SurfaceKHR const &surface);
};
