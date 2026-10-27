# Render (L2): the window and the graphics layer, over Core (Docs/adr/009-graphics-foundation.md). Sources are globbed
# recursively from Render/Src/ and grouped by subsystem like Core's: Render/Src/RHI/Device.cpp implements
# Render/Include/RHI/Device.hpp, and Tests/Render/ tests the parts that need no GPU.
file(GLOB_RECURSE RENDER_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

add_library(Render STATIC)

target_sources(Render PRIVATE ${RENDER_SOURCES})

target_include_directories(Render PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
)

# vulkan.hpp (Vulkan-Hpp) configuration, moved here from Core:
# - DISPATCH_LOADER_DYNAMIC: load Vulkan entry points at runtime instead of static-linking libvulkan.
# - NO_STRUCT_CONSTRUCTORS: use aggregate/designated initialization for Vk*CreateInfo structs
#   instead of the Vulkan-Hpp constructor helpers.
# - HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS: treat VK_ERROR_OUT_OF_DATE_KHR as a success code so it
#   doesn't throw, since it's a normal/expected result when e.g. the window gets resized. The result is a success that has to be
#   read all the same: rhi::Swapchain does.
target_compile_definitions(Render PUBLIC
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    VULKAN_HPP_NO_STRUCT_CONSTRUCTORS=1
    VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
)

# Vulkan::Vulkan is resolved by the root CMakeLists.txt (find_package(Vulkan REQUIRED)), before the subdirectories.
# The window, ImGui and stb are public: the headers of Render hand out a GLFW window and a Vulkan handle.
target_link_libraries(Render PUBLIC Core glfw imgui stb Vulkan::Vulkan)
# tinygltf privately: only Models/GltfImporter.cpp includes its header (version 3, a C parser that reads no accessor and no image).
target_link_libraries(Render PRIVATE VulkanMemoryAllocator tinygltf EngineWarnings)

# The Slang compiler, in the process (the probe of ADR 009 section F: 320 ms for the reference scene shader after a 116 ms
# one-off start, against 490 ms as a process, and the includes come from the virtual file system). Only its header is needed at
# build time: the library is loaded by name when the first shader is compiled (slang.dll or libslang.so, from the Vulkan SDK),
# so a machine without the SDK builds and runs everything but the shader importer.
find_path(ENGINE_SLANG_INCLUDE_DIR slang.h HINTS "$ENV{VULKAN_SDK}/Include/slang" "$ENV{VULKAN_SDK}/include/slang")
if(ENGINE_SLANG_INCLUDE_DIR)
    target_compile_definitions(Render PRIVATE ENGINE_HAS_SLANG=1)
    target_include_directories(Render SYSTEM PRIVATE "${ENGINE_SLANG_INCLUDE_DIR}")
    message(STATUS "Slang: header found in ${ENGINE_SLANG_INCLUDE_DIR}, the shader importer is built")
else()
    message(STATUS "Slang: slang.h not found (Vulkan SDK), the shader importer will report that no compiler is available")
endif()

# The oldest Vulkan headers the engine builds with are 1.3's (Ubuntu 24.04's): ask the allocator for no more, in every file that
# includes it (the setting changes what its structures hold).
target_compile_definitions(Render PRIVATE VMA_VULKAN_VERSION=1003000)

# The one translation unit that holds the allocator's implementation: not held to our warning flags (they are not ours).
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Src/RHI/VmaImplementation.cpp" PROPERTIES COMPILE_OPTIONS "-w")
