# tinygltf is a header-only library (tiny_gltf.h and the json.hpp beside it): its own CMakeLists.txt builds examples and the loader as a library, which we don't need, so
# this file is hand-written by us (like the ones of stb and tinyobjloader) to expose the directory of the header as an include path. INTERFACE since there's nothing to
# compile here - the actual implementation gets compiled wherever TINYGLTF_IMPLEMENTATION is defined (GltfLoader.cpp, which also says which of its stb_image parts it
# leaves out). The submodule is on the tag v2.9.7, the last of version 2 (the API this engine's tutorial chapter uses; the default branch is now a C rewrite, version 3).
cmake_minimum_required(VERSION 4.0.0)
project(tinygltf)

add_library(tinygltf INTERFACE)
target_include_directories(tinygltf SYSTEM INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/tinygltf")
