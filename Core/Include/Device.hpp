#pragma once

#include <vulkan/vulkan_raii.hpp>

class Device {
public:
  Device() = default;
  explicit Device(vk::raii::Instance const &instance,
                  vk::raii::SurfaceKHR const &surface);

  vk::raii::PhysicalDevice const &getPhysicalDevice() const {
    return physicalDevice;
  }
  vk::raii::Device const &getDevice() const { return device; }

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
