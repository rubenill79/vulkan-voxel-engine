# stb ships without a CMakeLists.txt of its own (it's a collection of single-header libraries,
# not a buildable project), so this file is hand-written by us to expose the one header we
# need (stb_image.h) as an include path. INTERFACE since there's nothing to compile here - the
# actual implementation gets compiled in the one .cpp that defines STB_IMAGE_IMPLEMENTATION (the
# texture loader, which doesn't exist yet).
cmake_minimum_required(VERSION 4.0.0)
project(stb)

add_library(stb INTERFACE)
target_include_directories(stb INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/stb")
