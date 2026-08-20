# tinyobjloader ships a CMakeLists.txt of its own, but it builds a full project (tests,
# examples, install rules) we don't need - it's a single-header library like stb, so this file
# is hand-written by us instead to expose the one header we need (tiny_obj_loader.h) as an
# include path. INTERFACE since there's nothing to compile here - the actual implementation
# gets compiled wherever TINYOBJLOADER_IMPLEMENTATION is defined (Device.cpp).
cmake_minimum_required(VERSION 4.0.0)
project(tinyobjloader)

add_library(tinyobjloader INTERFACE)
target_include_directories(tinyobjloader INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tinyobjloader")
