# Tools for working on the engine without running the game. Not part of the default build: build one with
# `cmake --build <build-dir> --target <name>`.

# cpu_check: generates the terrain, meshes it and runs the caves' culling search, with no window and no GPU, and prints how long each took and
# a hash of what it made, to prove that a change that is meant to be only faster makes the same blocks, meshes and search results (see
# cpu_check.cpp for the arguments).
add_executable(cpu_check EXCLUDE_FROM_ALL
    cpu_check.cpp
    "${CMAKE_SOURCE_DIR}/Game/Src/Biomes.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/Blocks.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/Trees.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/WorldGenerator.cpp")
target_include_directories(cpu_check PRIVATE "${CMAKE_SOURCE_DIR}/Game/Src")
target_link_libraries(cpu_check PRIVATE Core)

# visibility_check: how much of what the main pass is given is really seen (see visibility_check.cpp for the arguments).
add_executable(visibility_check EXCLUDE_FROM_ALL
    visibility_check.cpp
    "${CMAKE_SOURCE_DIR}/Game/Src/Biomes.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/Blocks.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/Trees.cpp"
    "${CMAKE_SOURCE_DIR}/Game/Src/WorldGenerator.cpp")
target_include_directories(visibility_check PRIVATE "${CMAKE_SOURCE_DIR}/Game/Src")
target_link_libraries(visibility_check PRIVATE Core)
