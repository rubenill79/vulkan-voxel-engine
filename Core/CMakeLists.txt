# CONFIGURE_DEPENDS re-runs this glob on reconfigure, so new .cpp files under Src/ are picked up
# automatically (just re-run cmake / rebuild) without editing the list by hand.
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

# Vulkan::Vulkan already resolved by the root CMakeLists.txt's find_package(Vulkan REQUIRED),
# which runs before add_subdirectory(Core), so no need to find_package() it again here.

# Third-party libraries (GLFW, GLM, ImGui, stb), added as subdirectories from Core/Dependencies/.
# Lives here (not in the root CMakeLists.txt) because Core is what actually links them below;
# include() runs in this file's scope, so the add_subdirectory() paths inside it are still
# resolved relative to Core/, and the glfw/glm/imgui/stb targets it creates are ready by the time
# target_link_libraries(Core ...) needs them.
include(Dependencies.cmake)

add_library(Core STATIC)

target_sources(Core PRIVATE ${CORE_SOURCES})

# PUBLIC: Game (and anything else linking Core) also gets this include path. Public headers live in
# Include/Engine/, so they are included as "Engine/Window.hpp" etc.
target_include_directories(Core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
)

# Precompiled header: Vulkan-Hpp's vulkan_raii.hpp alone takes ~3 s to parse per translation unit
# (measured; std headers alone are ~1.3 s) and nearly every Core source includes it, so parse it once
# and reuse it. Only for Core; Game has a single source file.
target_precompile_headers(Core PRIVATE
    <vulkan/vulkan_raii.hpp>
    <glm/glm.hpp>
    <algorithm>
    <array>
    <filesystem>
    <functional>
    <memory>
    <string>
    <unordered_map>
    <vector>
)

# vulkan.hpp (Vulkan-Hpp) configuration:
# - DISPATCH_LOADER_DYNAMIC: load Vulkan entry points at runtime instead of static-linking libvulkan.
# - NO_STRUCT_CONSTRUCTORS: use aggregate/designated initialization for Vk*CreateInfo structs
#   instead of the Vulkan-Hpp constructor helpers.
# - HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS: treat VK_ERROR_OUT_OF_DATE_KHR as a success code so it
#   doesn't throw, since it's a normal/expected result when e.g. the window gets resized.
# GLM_FORCE_RADIANS: glm's trig functions take/return radians (not degrees). Set globally rather
# than as a #define before each header's own <glm/glm.hpp> include, since it must be defined
# before the first time any translation unit sees that header - a per-header #define is fragile
# across multiple headers (Vertex.hpp, UniformBufferObject.hpp) each pulling glm independently.
# GLM_FORCE_DEPTH_ZERO_TO_ONE: glm's projection matrices target Vulkan's [0,1] depth range instead
# of OpenGL's [-1,1] (glm::perspective() otherwise assumes OpenGL conventions).
# GLM_ENABLE_EXPERIMENTAL: needed for <glm/gtx/hash.hpp> (glm's "experimental" extensions aren't
# API-stable, but gtx/hash.hpp - std::hash specializations for glm's vector types, used to key an
# unordered_map<Vertex, ...> while deduplicating loaded model vertices - is what we need).
# GLFW_INCLUDE_VULKAN: makes <GLFW/glfw3.h> include the Vulkan C header (needed for
# glfwCreateWindowSurface) instead of the OpenGL one, however many headers include GLFW first.
target_compile_definitions(Core PUBLIC
    GLFW_INCLUDE_VULKAN
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    VULKAN_HPP_NO_STRUCT_CONSTRUCTORS=1
    VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL
)

# PUBLIC so Game inherits these libraries transitively just by linking Core.
target_link_libraries(Core PUBLIC glfw glm imgui stb tinyobjloader zstd Vulkan::Vulkan)
# tinygltf is only included by GltfLoader.cpp.
target_link_libraries(Core PRIVATE tinygltf)
# DisplayHdr.cpp asks DXGI whether the monitor is in HDR mode, how bright it gets and how bright the system shows white.
if(WIN32)
    target_link_libraries(Core PRIVATE dxgi)
endif()

# DLSS: the NGX library (Dependencies/ngx), when it could be set up. Dlss.cpp compiles to "not supported" without it.
if(TARGET ngx)
    target_link_libraries(Core PRIVATE ngx)
    target_compile_definitions(Core PRIVATE ENGINE_DLSS=1)
endif()
# XeSS: its headers (Dependencies/xess); the library is loaded at run time. Xess.cpp compiles to "not supported" without them.
if(TARGET xess_sdk)
    target_link_libraries(Core PRIVATE xess_sdk)
    target_compile_definitions(Core PRIVATE ENGINE_XESS=1)
endif()
# FSR 3: the FidelityFX API's headers (Dependencies/ffx); the library is loaded at run time. Fsr3.cpp compiles to "not supported" without them.
if(TARGET ffx_sdk)
    target_link_libraries(Core PRIVATE ffx_sdk)
    target_compile_definitions(Core PRIVATE ENGINE_FSR3=1)
endif()
