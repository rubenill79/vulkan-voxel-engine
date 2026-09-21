# zstd (Zstandard, a fast lossless compressor) is used to compress saved chunks. Upstream's own CMake
# project lives in build/cmake and builds command-line programs, tests, shared libraries and install
# rules we don't need, so this file is hand-written by us to build just the compression and
# decompression library (lib/common, lib/compress, lib/decompress) as a static library.
cmake_minimum_required(VERSION 4.0.0)
project(zstd C)

file(GLOB ZSTD_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/zstd/lib/common/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/zstd/lib/compress/*.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/zstd/lib/decompress/*.c"
)

add_library(zstd STATIC ${ZSTD_SOURCES})
target_include_directories(zstd PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/zstd/lib")

# No assembly: zstd's optional x86-64 Huffman decoder is written for GNU as, and the C version is
# fast enough for chunk-sized data.
target_compile_definitions(zstd PRIVATE ZSTD_DISABLE_ASM=1)

# Compression at -O0 is painfully slow, and this library is not something we step through.
target_compile_options(zstd PRIVATE $<$<CONFIG:Debug>:-O2>)
