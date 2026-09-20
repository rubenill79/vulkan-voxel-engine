file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

add_executable(Game)

target_sources(Game PRIVATE ${GAME_SOURCES})

# In Release, resources are loaded relative to the executable; otherwise use the source tree directly.
target_compile_definitions(Game PUBLIC
    RESOURCES_PATH="$<IF:$<CONFIG:Release>,./Resources/,${CMAKE_CURRENT_SOURCE_DIR}/Resources/>"
)

target_include_directories(Game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Include/")

target_link_libraries(Game PRIVATE Core)

# Slang shaders
find_program(SLANGC_EXECUTABLE slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# Single-config generator only (Ninja): the executable lands directly in CMAKE_CURRENT_BINARY_DIR.
set(GAME_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")

set(SLANG_SHADER_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Shaders/shader.slang")
set(SLANG_SHADER_OUTPUT "${GAME_OUTPUT_DIR}/Shaders/slang.spv")

# Only wire up the shader-compile step once shader.slang actually exists. Early tutorial chapters
# (before shader modules) have no shader yet, and without this guard ninja hard-fails the whole
# Game build over a missing input file for a step the current chapter doesn't need.
if(EXISTS ${SLANG_SHADER_SOURCE})
    add_custom_command(
        OUTPUT ${SLANG_SHADER_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/Shaders"
        COMMAND ${SLANGC_EXECUTABLE} ${SLANG_SHADER_SOURCE}
                -target spirv -profile spirv_1_4+spvRayQueryKHR -emit-spirv-directly
                -fvk-use-entrypoint-name -entry vertMain -entry fragMain -entry shadowVertMain -entry lineVertMain -entry lineFragMain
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

# Textures: plain copy, no compile step needed.
set(TEXTURE_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Textures/viking_room.png")
set(TEXTURE_OUTPUT "${GAME_OUTPUT_DIR}/textures/viking_room.png")

# Same guard as the shader step above: viking_room.png doesn't exist until the loading models
# chapter, and without this guard ninja hard-fails the whole Game build over a missing input
# file for a step the current chapter doesn't need.
if(EXISTS ${TEXTURE_SOURCE})
    add_custom_command(
        OUTPUT ${TEXTURE_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/textures"
        COMMAND ${CMAKE_COMMAND} -E copy ${TEXTURE_SOURCE} ${TEXTURE_OUTPUT}
        DEPENDS ${TEXTURE_SOURCE}
        COMMENT "Copying textures"
        VERBATIM
    )
    add_custom_target(GameTextures DEPENDS ${TEXTURE_OUTPUT})
    add_dependencies(Game GameTextures)
else()
    message(STATUS "Game: ${TEXTURE_SOURCE} not found yet, skipping texture copy step")
endif()

# Models: plain copy, no compile step needed.
set(MODEL_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Models/viking_room.obj")
set(MODEL_OUTPUT "${GAME_OUTPUT_DIR}/models/viking_room.obj")

# Same guard as the steps above: viking_room.obj doesn't exist until the loading models chapter,
# and without this guard ninja hard-fails the whole Game build over a missing input file for a
# step the current chapter doesn't need.
if(EXISTS ${MODEL_SOURCE})
    add_custom_command(
        OUTPUT ${MODEL_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/models"
        COMMAND ${CMAKE_COMMAND} -E copy ${MODEL_SOURCE} ${MODEL_OUTPUT}
        DEPENDS ${MODEL_SOURCE}
        COMMENT "Copying models"
        VERBATIM
    )
    add_custom_target(GameModels DEPENDS ${MODEL_OUTPUT})
    add_dependencies(Game GameModels)
else()
    message(STATUS "Game: ${MODEL_SOURCE} not found yet, skipping model copy step")
endif()
