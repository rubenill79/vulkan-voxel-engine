#include "Application.hpp"

void Application::run() {
  initVulkan();
  mainLoop();
}

void Application::initVulkan() { createInstance(); }

void Application::createInstance() {
  constexpr vk::ApplicationInfo appInfo{
      .pApplicationName = "Hello Triangle",
      .applicationVersion = VK_MAKE_VERSION(1, 0, 0),
      .pEngineName = "No Engine",
      .engineVersion = VK_MAKE_VERSION(1, 0, 0),
      .apiVersion = vk::ApiVersion14};

  // Get the required instance extensions from GLFW.
  uint32_t glfwExtensionCount = 0;
  auto glfwExtensions = glfwGetRequiredInstanceExtensions(&glfwExtensionCount);

  // Check if the required GLFW extensions are supported by the Vulkan
  // implementation.
  auto extensionProperties = context.enumerateInstanceExtensionProperties();
  for (uint32_t i = 0; i < glfwExtensionCount; ++i) {
    if (std::ranges::none_of(
            extensionProperties,
            [glfwExtension = glfwExtensions[i]](auto const &extensionProperty) {
              return strcmp(extensionProperty.extensionName, glfwExtension) ==
                     0;
            })) {
      throw std::runtime_error("Required GLFW extension not supported: " +
                               std::string(glfwExtensions[i]));
    }
  }
  vk::InstanceCreateInfo createInfo{.pApplicationInfo = &appInfo,
                                    .enabledExtensionCount = glfwExtensionCount,
                                    .ppEnabledExtensionNames = glfwExtensions};
  instance = vk::raii::Instance(context, createInfo);
}

void Application::mainLoop() {
  while (!glfwWindowShouldClose(window.handle())) {
    glfwPollEvents();
  }
}
