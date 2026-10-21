# Trim GLFW down to just the library: no docs/tests/examples targets, no install rules.
# CACHE ... FORCE so these override whatever default GLFW's own CMakeLists.txt sets.
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

# Each of these is a git submodule under Core/Dependencies/, added as a subproject.
# glfw: windowing/input. glm: math (vectors/matrices). imgui-docking builds core ImGui plus the
# GLFW/Vulkan backends via a CMakeLists.txt hand-written by us (upstream ships none). stb is a
# single-header library with no CMakeLists.txt of its own, so ours just exposes its directory as an
# include path, nothing to compile. tinygltf (version 3) is a C11 library of one source file whose
# own CMakeLists.txt builds tests, a fuzzer and examples we don't need, so ours builds just that
# file as a static library. See each file for the details.
#
# SYSTEM: the include directories of these targets are consumed as system includes (-isystem), so
# warnings that come from their headers are not reported in our code: they are not ours to fix. Today
# none of the five warns under our flags (checked with a source that includes all of them and
# Vulkan-Hpp), so this guards against a newer version or another header that does.
add_subdirectory(Dependencies/glfw SYSTEM)
# Only Vulkan draws here, so nothing needs the OpenGL headers that glfw3.h includes unless told not to. Without this a
# Linux machine with no libgl-dev cannot compile anything that includes glfw3.h (ImGui's backend, first): found by the
# first CI run on GitHub, since MinGW ships those headers and Windows never noticed.
target_compile_definitions(glfw INTERFACE GLFW_INCLUDE_NONE)
add_subdirectory(Dependencies/glm SYSTEM)
add_subdirectory(Dependencies/imgui-docking SYSTEM)
add_subdirectory(Dependencies/stb SYSTEM)
add_subdirectory(Dependencies/tinygltf SYSTEM)
# The Vulkan Memory Allocator (v3.4.0, MIT): a header-only library, an INTERFACE target with its include folder. Render/ links it
# and compiles its implementation in one file (Render/Src/RHI/VmaImplementation.cpp).
add_subdirectory(Dependencies/vma SYSTEM)
