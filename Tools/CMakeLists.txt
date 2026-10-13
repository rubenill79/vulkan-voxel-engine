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

# gamepad_check: runs the game controller's mapping (Gamepad) on made-up states and checks what it makes: the dead zone, the cursor, the keys and mouse buttons, and
# the Back button's second layer. No window, no GPU, no controller (see gamepad_check.cpp).
add_executable(gamepad_check EXCLUDE_FROM_ALL gamepad_check.cpp)
target_link_libraries(gamepad_check PRIVATE Core)

# localization_check: the translating of the game's text (Localization and the Spanish table) on a few texts: the lookup, "Label##id", the combo boxes' lists. No window, no GPU
# (see localization_check.cpp). `Tools/check_translations.py` is the other half: it compares the table with the text the code asks for.
add_executable(localization_check EXCLUDE_FROM_ALL localization_check.cpp "${CMAKE_SOURCE_DIR}/Game/Src/Translations.cpp")
target_include_directories(localization_check PRIVATE "${CMAKE_SOURCE_DIR}/Game/Src")
target_link_libraries(localization_check PRIVATE Core)

# bindings_check: the keys' bindings (KeyBindings) and Input's reading of actions: the defaults, what giving a key takes from another action, saving and reading back, a file
# edited by hand, a controller's buttons and the choosing of a key. No window, no GPU (see bindings_check.cpp).
add_executable(bindings_check EXCLUDE_FROM_ALL bindings_check.cpp)
target_link_libraries(bindings_check PRIVATE Core)

# sampler: a sampling profiler for a running process on Windows (`sampler <pid> <seconds> <interval ms> <out>`): every few milliseconds it suspends each thread for a moment and
# writes where it was (its instruction pointer, and the return addresses on top of its stack). `profile_report.py` says what that adds up to by thread and function. It is what found
# where the main thread and the workers spent their time with the rays traced (see CLAUDE.md, "Ray tracing's CPU and memory cost").
add_executable(sampler EXCLUDE_FROM_ALL sampler.cpp)
if(WIN32)
    target_link_libraries(sampler PRIVATE psapi)
endif()

# objectives_check: the objectives (Objectives): deliveries, the order, rewards, saving and reading back, a goals.ini that has changed. No window, no GPU, no factory
# (see objectives_check.cpp).
add_executable(objectives_check EXCLUDE_FROM_ALL objectives_check.cpp "${CMAKE_SOURCE_DIR}/Game/Src/Objectives.cpp")
target_include_directories(objectives_check PRIVATE "${CMAKE_SOURCE_DIR}/Game/Src")
target_link_libraries(objectives_check PRIVATE Core)

# threadcycles: what each thread of a running process used, by the clock-tick accounting the game's Threads window reads (GetThreadTimes) and by exact cycle counts
# (`threadcycles <pid> <seconds>`, Windows only): to tell a thread that is busy from one that is counted so.
add_executable(threadcycles EXCLUDE_FROM_ALL threadcycles.cpp)
