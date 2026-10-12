// See glfw_attrib_cache.h. This file is compiled without the force-included header, so that these functions call GLFW's own.
#include <GLFW/glfw3.h>

#include <unordered_map>

namespace {

// The value of GLFW_MOUSE_PASSTHROUGH each window was last given through here. (The backend runs on the thread that polls the events: one thread.)
std::unordered_map<GLFWwindow *, int> &lastPassthrough() {
  static std::unordered_map<GLFWwindow *, int> values;
  return values;
}

} // namespace

void imguiGlfwSetWindowAttrib(GLFWwindow *window, int attrib, int value) {
  if (attrib == GLFW_MOUSE_PASSTHROUGH) {
    int const wanted = value ? GLFW_TRUE : GLFW_FALSE;
    auto [found, inserted] = lastPassthrough().try_emplace(window, wanted);
    if (!inserted) {
      if (found->second == wanted) {
        return;
      }
      found->second = wanted;
    }
  }
  glfwSetWindowAttrib(window, attrib, value);
}

void imguiGlfwDestroyWindow(GLFWwindow *window) {
  // (A window made later can have this one's address, and starts with the default.)
  lastPassthrough().erase(window);
  glfwDestroyWindow(window);
}
