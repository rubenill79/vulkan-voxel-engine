# Trim GLFW down to just the library: no docs/tests/examples targets, no install rules.
# CACHE ... FORCE so these override whatever default GLFW's own CMakeLists.txt sets.
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)

# Each of these is a git submodule under Core/Dependencies/, added as a subproject.
# glfw: windowing/input. glm: math (vectors/matrices). imgui-docking builds core ImGui plus the
# GLFW/Vulkan backends via a CMakeLists.txt hand-written by us (upstream ships none). stb, tinyobjloader
# and tinygltf are all header-only libraries; stb ships no CMakeLists.txt of its own so we
# hand-write one, while tinyobjloader ships one but it builds a full project (tests, examples,
# install rules) we don't need, so we hand-write a minimal one instead - either way, both just
# expose their one header's directory as an include path, nothing to compile. See each file for
# the details. zstd (compression for saved chunks) is a small C library; upstream's CMake project builds
# far more than we need, so it also gets a hand-written file that builds just the static library.
add_subdirectory(Dependencies/glfw)
add_subdirectory(Dependencies/glm)
add_subdirectory(Dependencies/imgui-docking)
add_subdirectory(Dependencies/stb)
add_subdirectory(Dependencies/tinyobjloader)
add_subdirectory(Dependencies/tinygltf)
add_subdirectory(Dependencies/zstd)

# NVIDIA NGX (DLSS): files downloaded at the first configure, if the platform and the network allow it; no target when they do not (see its CMakeLists.txt).
add_subdirectory(Dependencies/ngx)
# Intel XeSS: the same, headers and library files downloaded at the first configure (the library is loaded by name at run time).
add_subdirectory(Dependencies/xess)
# AMD's FidelityFX API, for the FSR 3 upscaler: the same.
add_subdirectory(Dependencies/ffx)
