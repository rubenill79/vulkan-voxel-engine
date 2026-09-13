#pragma once

#include <vulkan/vulkan_raii.hpp>

class Device {
public:
  Device() = default;
  explicit Device(vk::raii::Instance const &instance,
                  vk::raii::SurfaceKHR const &surface);

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue queue = nullptr;

  void pickPhysicalDevice(vk::raii::Instance const &instance,
                          vk::raii::SurfaceKHR const &surface);
  void createLogicalDevice(vk::raii::SurfaceKHR const &surface);

  bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice,
                        vk::raii::SurfaceKHR const &surface);
};
