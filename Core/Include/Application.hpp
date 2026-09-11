#pragma once

#include <vulkan/vulkan_raii.hpp>

#include "Window.hpp"

class Application {
public:
  void run();

private:
  Window window;

  void initVulkan();
  void mainLoop();
};
