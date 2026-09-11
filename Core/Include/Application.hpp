#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Window.hpp"

class Application {
public:
  void run();

private:
  Window window;

  vk::raii::Context context;
  vk::raii::Instance instance = nullptr;

  void initVulkan();
  void createInstance();
  void mainLoop();
};
