cmake_minimum_required(VERSION 4.0.0)

project(vulkan-voxel-engine)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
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
