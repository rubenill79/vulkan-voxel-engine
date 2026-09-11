#include "Application.hpp"

void Application::run() {
  initVulkan();
  mainLoop();
}

void Application::initVulkan() {}

void Application::mainLoop() {
  while (!glfwWindowShouldClose(window.handle())) {
    glfwPollEvents();
  }
}
