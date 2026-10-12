# Dear ImGui (docking branch) ships without a CMakeLists.txt of its own, so this file is
# hand-written by us to build it as a library, including the GLFW + Vulkan backends we need.
cmake_minimum_required(VERSION 4.0.0)
project(imgui)

# Vulkan::Vulkan already resolved by the root CMakeLists.txt's find_package(Vulkan REQUIRED),
# which runs before this subdirectory is added, so no need to find_package() it again here.

add_library(imgui)
target_sources(imgui PRIVATE
    # Core ImGui.
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui_demo.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui_draw.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui_tables.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/imgui_widgets.cpp"
    # Platform (GLFW) and renderer (Vulkan) backends. If more backends are ever needed, add
    # their .cpp here.
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends/imgui_impl_glfw.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends/imgui_impl_vulkan.cpp"
    # Ours: the GLFW backend's per frame calls that change nothing are not passed on (glfw_attrib_cache.h says which).
    "${CMAKE_CURRENT_SOURCE_DIR}/glfw_attrib_cache.cpp"
)
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/imgui/backends/imgui_impl_glfw.cpp" PROPERTIES
    COMPILE_OPTIONS "-include;${CMAKE_CURRENT_SOURCE_DIR}/glfw_attrib_cache.h")

# PUBLIC: consumers linking imgui get "imgui.h" etc. on their include path automatically.
target_include_directories(imgui PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/imgui")

# Debug builds compile everything at -O0, which makes ImGui (all the text, tables and plots of the debug windows) a
# large part of every frame; it is not code we step through, so it is optimized even there.
target_compile_options(imgui PRIVATE $<$<CONFIG:Debug>:-O2>)

# glfw/Vulkan are needed by the backend .cpp files above (imgui_impl_glfw / imgui_impl_vulkan).
target_link_libraries(imgui PUBLIC glfw Vulkan::Vulkan)
