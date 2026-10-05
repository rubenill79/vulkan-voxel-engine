cmake_minimum_required(VERSION 4.0.0)

project(vulkan-voxel-engine)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# The engine uses plain headers + .cpp files, not C++20 modules, so skip CMake's per-source module
# dependency scan (an extra build step for every C++ source at C++20 and up).
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
# Generates compile_commands.json, used by clangd/IDEs for autocompletion and diagnostics.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Needs the Vulkan SDK installed and discoverable (VULKAN_SDK env var / find_package config).
# Called once here, before add_subdirectory(Core), so Vulkan::Vulkan is already visible in every
# subdirectory added afterwards (Core, Core/Dependencies/imgui-docking, ...) without repeating it.
find_package(Vulkan REQUIRED)

# Core: engine/runtime code as a static library, also owns the third-party dependencies
# (GLFW, GLM, ImGui) since it's the one that links them — see Core/CMakeLists.txt.
# Game: the executable that links against Core.
add_subdirectory(Core)
add_subdirectory(Game)
# Tools for working on the engine without the game (not built unless asked for by name).
add_subdirectory(Tools EXCLUDE_FROM_ALL)
