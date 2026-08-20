# tinygltf version 3 is a C11 library: tiny_gltf_v3.c is the implementation (it includes
# tiny_gltf_v3.h and the JSON parser tinygltf_json_c.h beside it), so unlike stb this is a static
# library and not just an include path. Its own CMakeLists.txt builds tests, a fuzzer and examples
# we don't need, so this file is hand-written by us. The submodule is on the tag v3.0.1 (version 2,
# a header-only C++ library with another API, is on the tag v2.9.7).
#
# Its options, as the library has them except for the file system:
# - TINYGLTF3_ENABLE_FS (on, PRIVATE): tg3_parse_file() and the external buffers and images of a
#   .gltf are read from disk with stdio. Take it out, and give the parser file callbacks, when the
#   files come from a virtual file system.
# - TINYGLTF3_ENABLE_STB_IMAGE (off, the library's default): an image comes out as the encoded
#   bytes of its PNG or JPEG file and the engine decodes it with the one stb_image it already has,
#   so that two copies of stb_image's implementation never meet in one program.
cmake_minimum_required(VERSION 4.0.0)
project(tinygltf C)

add_library(tinygltf STATIC "${CMAKE_CURRENT_SOURCE_DIR}/tinygltf/tiny_gltf_v3.c")
target_include_directories(tinygltf SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/tinygltf")
target_compile_features(tinygltf PRIVATE c_std_11)
target_compile_definitions(tinygltf PRIVATE TINYGLTF3_ENABLE_FS)
