// Force-included into imgui_impl_glfw.cpp (and nothing else; see CMakeLists.txt): its calls of glfwSetWindowAttrib() and glfwDestroyWindow() go through the functions
// of glfw_attrib_cache.cpp.
//
// The backend sets GLFW_MOUSE_PASSTHROUGH of every window it has, every frame (whether the window takes part in the mouse hit test), and GLFW's Windows code does what that
// takes whatever the value was (GetWindowLong, GetLayeredWindowAttributes, SetWindowLong, SetLayeredWindowAttributes: a system call each, and the window manager is told):
// about a tenth of the main thread's busy time in a frame of the game. The value changes once in a while, so only a change is passed on.
#pragma once

#include <GLFW/glfw3.h>

void imguiGlfwSetWindowAttrib(GLFWwindow *window, int attrib, int value);
void imguiGlfwDestroyWindow(GLFWwindow *window);

#define glfwSetWindowAttrib imguiGlfwSetWindowAttrib
#define glfwDestroyWindow imguiGlfwDestroyWindow
