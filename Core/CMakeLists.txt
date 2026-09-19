# CONFIGURE_DEPENDS re-runs these globs on reconfigure, so new .cpp/.cppm files are picked up
# automatically (just re-run cmake / rebuild) without editing the lists by hand.
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")
file(GLOB_RECURSE CORE_MODULES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Modules/*.cppm")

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

# C++20 module interface units. PUBLIC so Game (anything linking Core) can `import` them; BASE_DIRS
# is Modules/ so each unit's path is relative to it.
target_sources(Core
    PUBLIC
        FILE_SET CXX_MODULES
        BASE_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/Modules"
        FILES ${CORE_MODULES}
)

# PUBLIC: Game (and anything else linking Core) also gets this include path.
target_include_directories(Core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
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
target_compile_definitions(Core PUBLIC
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    VULKAN_HPP_NO_STRUCT_CONSTRUCTORS=1
    VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL
)

# PUBLIC so Game inherits these libraries transitively just by linking Core.
target_link_libraries(Core PUBLIC glfw glm imgui stb tinyobjloader Vulkan::Vulkan)
