file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

add_executable(Game)

target_sources(Game PRIVATE ${GAME_SOURCES})

# In Release, resources are loaded relative to the executable; otherwise use the source tree directly.
target_compile_definitions(Game PUBLIC
    RESOURCES_PATH="$<IF:$<CONFIG:Release>,./Resources/,${CMAKE_CURRENT_SOURCE_DIR}/Resources/>"
)

target_include_directories(Game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Include/")

target_link_libraries(Game PRIVATE Core Render EngineWarnings)

# Slang shaders

# Single-config generator only (Ninja): the executable lands directly in CMAKE_CURRENT_BINARY_DIR.
set(GAME_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")

set(SLANG_SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Shaders/shader.slang")
set(SLANG_SHADER_OUTPUT "${GAME_OUTPUT_DIR}/Shaders/slang.spv")

# Only wire up the shader-compile step once shader.slang actually exists: until then there is
# nothing to compile, and without this guard ninja hard-fails the whole Game build over a missing
# input file.
if(EXISTS ${SLANG_SHADER_SOURCE})
    # slangc comes with the Vulkan SDK. It is only looked for when there is a shader to compile, so that a machine
    # that has no shader to build (CI, today) does not need the whole SDK.
    find_program(SLANGC_EXECUTABLE slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)
    add_custom_command(
        OUTPUT ${SLANG_SHADER_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/Shaders"
        COMMAND ${SLANGC_EXECUTABLE} ${SLANG_SHADER_SOURCE}
                -target spirv -profile spirv_1_4+spvRayQueryKHR -emit-spirv-directly
                -fvk-use-entrypoint-name -entry vertMain -entry fragMain
                -o ${SLANG_SHADER_OUTPUT}
        DEPENDS ${SLANG_SHADER_SOURCE}
        COMMENT "Compiling Slang shaders"
        VERBATIM
    )
    add_custom_target(GameShaders DEPENDS ${SLANG_SHADER_OUTPUT})
    add_dependencies(Game GameShaders)
else()
    message(STATUS "Game: ${SLANG_SHADER_SOURCE} not found yet, skipping shader compile step")
endif()
