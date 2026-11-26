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

# Warnings policy. The flags live on an INTERFACE target that only our own targets (Core, Render, Game, CoreTests, RenderTests)
# link, PRIVATE, so third-party code (glm, imgui, glfw, ...) is not held to them, and they don't spread to
# whatever links Core. The dependencies are added with SYSTEM (Core/Dependencies.cmake), so their headers
# stay quiet when our code includes them. Not -Werror by default: a new compiler version that adds a warning
# should not break the build on someone's machine. CI turns it on (the workflow passes this option), so a
# warning that reaches the main branch fails the run.
option(ENGINE_WARNINGS_AS_ERRORS "Treat warnings in our own code as errors (CI does)" OFF)
add_library(EngineWarnings INTERFACE)
target_compile_options(EngineWarnings INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic;-Wshadow>"
)
if(ENGINE_WARNINGS_AS_ERRORS)
    target_compile_options(EngineWarnings INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-Werror>")
endif()

# Core: engine/runtime code as a static library (L0 and L1: no window, no Vulkan), which also adds the third-party
# dependencies (GLFW, GLM, ImGui, stb, tinygltf, VMA) — see Core/CMakeLists.txt.
# Render: the window and the graphics layer (L2) over Core — see Render/CMakeLists.txt.
# Editor: the in-engine editor's windows (L4) over Render and the documents of Core — see Editor/CMakeLists.txt.
# Game: the executable that links against all of them.
add_subdirectory(Core)
add_subdirectory(Render)
add_subdirectory(Editor)
add_subdirectory(Game)

# Tests: one executable (Tests/) that runs every test, registered with CTest. enable_testing() has to be
# called here, at the top level, for `ctest` to find the tests from the build directory's root.
enable_testing()
add_subdirectory(Tests)

# The first scene's checks (`Game --scene-check`, ADR 012 section H): the committed scene file, the cube and its picture through the importers, the
# camera's law and handovers and a scripted flight from 1 AU to the moon, and the planet scene's (ADR 015: the entry's defaults, the generator held to its declared
# range and slope, a descent from orbit to 2 m with the tiles made on the jobs, an edit, a flight to the ground); no window, no GPU. It is registered here and not in Game/, because a test
# added before enable_testing() is never seen by ctest. The state folder is the build's own, so a run touches nothing of the user's.
add_test(NAME game_scene_check COMMAND Game --scene-check --state "${CMAKE_CURRENT_BINARY_DIR}/Game/scene-check-state"
         WORKING_DIRECTORY "$<TARGET_FILE_DIR:Game>")
set_tests_properties(game_scene_check PROPERTIES LABELS "unit" TIMEOUT 300)

# Spikes: throwaway programs that each answer one question of the plan (Docs/ENGINE_PLAN.md section 8.1). Off by default, so
# they cost nothing to anyone who is not running one, and a spike is deleted once its answer is in the plan.
option(ENGINE_BUILD_SPIKES "Build the throwaway spikes of the plan (Spikes/)" OFF)
if(ENGINE_BUILD_SPIKES)
    add_subdirectory(Spikes)
endif()
