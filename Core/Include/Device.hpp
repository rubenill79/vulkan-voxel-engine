#pragma once

#include <vulkan/vulkan_raii.hpp>

class Device {
public:
  Device() = default;
  explicit Device(vk::raii::Instance const &instance);

private:
  vk::raii::PhysicalDevice physicalDevice = nullptr;
  vk::raii::Device device = nullptr;
  vk::raii::Queue graphicsQueue = nullptr;

  void pickPhysicalDevice(vk::raii::Instance const &instance);
  void createLogicalDevice();

  bool isDeviceSuitable(vk::raii::PhysicalDevice const &physicalDevice);
};
