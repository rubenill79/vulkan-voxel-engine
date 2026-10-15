file(GLOB_RECURSE GAME_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

add_executable(Game)

target_sources(Game PRIVATE ${GAME_SOURCES})

# In Release, resources are loaded relative to the executable; otherwise use the source tree directly.
target_compile_definitions(Game PUBLIC
    RESOURCES_PATH="$<IF:$<CONFIG:Release>,./Resources/,${CMAKE_CURRENT_SOURCE_DIR}/Resources/>"
)

target_include_directories(Game PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/Include/")

target_link_libraries(Game PRIVATE Core)

# The icon. On Windows it is built into the executable (what Explorer and shortcuts show); the window's own icon, for the title bar
# and the taskbar, is set when the game starts from the PNGs, which are copied next to the executable (see Window::setIcon()).
if(WIN32)
    enable_language(RC)
    target_sources(Game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/game.rc")
    target_include_directories(Game PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/Resources/")
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Resources/game.rc" PROPERTIES
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Icons/game.ico")
endif()
add_custom_command(TARGET Game POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Icons" "$<TARGET_FILE_DIR:Game>/icons"
    COMMENT "Copying the icon"
    VERBATIM
)

# DLSS: the feature library next to the executable (where NGX looks for it) and the license that comes with it, when Core was built with DLSS
# (Core/Dependencies/ngx).
if(TARGET ngx)
    add_custom_command(TARGET Game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NGX_DLSS_DLL}" "$<TARGET_FILE_DIR:Game>/nvngx_dlss.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Game>/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NGX_LICENSE}" "$<TARGET_FILE_DIR:Game>/licenses/NVIDIA-RTX-SDKs-LICENSE.txt"
        COMMENT "Copying the DLSS library"
        VERBATIM
    )
endif()

# XeSS: the library next to the executable (it is loaded from there) and its license, when Core was built with XeSS (Core/Dependencies/xess).
if(TARGET xess_sdk)
    add_custom_command(TARGET Game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${XESS_DLL}" "$<TARGET_FILE_DIR:Game>/libxess.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Game>/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${XESS_LICENSE}" "$<TARGET_FILE_DIR:Game>/licenses/Intel-XeSS-LICENSE.txt"
        COMMENT "Copying the XeSS library"
        VERBATIM
    )
endif()

# FSR 3: the library next to the executable and its license, when Core was built with it (Core/Dependencies/ffx).
if(TARGET ffx_sdk)
    add_custom_command(TARGET Game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFX_DLL}" "$<TARGET_FILE_DIR:Game>/amd_fidelityfx_vk.dll"
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:Game>/licenses"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${FFX_LICENSE}" "$<TARGET_FILE_DIR:Game>/licenses/AMD-FidelityFX-LICENSE.txt"
        COMMENT "Copying the FSR 3 library"
        VERBATIM
    )
endif()

# What anyone can add to the game without touching the code: blocks and the tiles they use (see Game/Src/Content.hpp and Resources/Content/README.md).
# Copied on every build, so that a change shows at the next start.
add_custom_command(TARGET Game POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Content" "$<TARGET_FILE_DIR:Game>/content"
    COMMENT "Copying the content"
    VERBATIM
)

# Slang shaders
find_program(SLANGC_EXECUTABLE slangc HINTS "$ENV{VULKAN_SDK}/Bin" REQUIRED)

# Single-config generator only (Ninja): the executable lands directly in CMAKE_CURRENT_BINARY_DIR.
set(GAME_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}")

set(SHADER_DIR "${CMAKE_CURRENT_SOURCE_DIR}/Resources/Shaders")
# Included by every shader, so a change to it rebuilds all of them.
set(SHADER_COMMON "${SHADER_DIR}/common.slang")

# Compile Resources/Shaders/<name>.slang to <build-dir>/Game/Shaders/<name>.spv, with the given entry points.
# Each shader file is its own SPIR-V module, which the renderer loads for the pipeline that needs it.
function(add_slang_shader NAME)
    set(SHADER_SOURCE "${SHADER_DIR}/${NAME}.slang")
    set(SHADER_OUTPUT "${GAME_OUTPUT_DIR}/Shaders/${NAME}.spv")
    set(ENTRY_ARGUMENTS "")
    foreach(ENTRY IN LISTS ARGN)
        list(APPEND ENTRY_ARGUMENTS -entry ${ENTRY})
    endforeach()
    add_custom_command(
        OUTPUT ${SHADER_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/Shaders"
        COMMAND ${SLANGC_EXECUTABLE} ${SHADER_SOURCE}
                -target spirv -profile spirv_1_4+spvRayQueryKHR+spvImageQuery -emit-spirv-directly
                -fvk-use-entrypoint-name ${ENTRY_ARGUMENTS}
                -o ${SHADER_OUTPUT}
        DEPENDS ${SHADER_SOURCE} ${SHADER_COMMON} ${SHADER_DIR}/fsr/ffx_a.h ${SHADER_DIR}/fsr/ffx_fsr1.h
        COMMENT "Compiling Slang shader ${NAME}"
        VERBATIM
    )
    set(GAME_SHADER_OUTPUTS ${GAME_SHADER_OUTPUTS} ${SHADER_OUTPUT} PARENT_SCOPE)
endfunction()

# The same, with -DRAY_TRACING: <name>_rt.spv has the ray queries compiled in (used while the GPU's rays are: they cost registers even where unused).
function(add_slang_shader_rt NAME)
    set(SHADER_SOURCE "${SHADER_DIR}/${NAME}.slang")
    set(SHADER_OUTPUT "${GAME_OUTPUT_DIR}/Shaders/${NAME}_rt.spv")
    set(ENTRY_ARGUMENTS "")
    foreach(ENTRY IN LISTS ARGN)
        list(APPEND ENTRY_ARGUMENTS -entry ${ENTRY})
    endforeach()
    add_custom_command(
        OUTPUT ${SHADER_OUTPUT}
        COMMAND ${CMAKE_COMMAND} -E make_directory "${GAME_OUTPUT_DIR}/Shaders"
        COMMAND ${SLANGC_EXECUTABLE} ${SHADER_SOURCE}
                -target spirv -profile spirv_1_4+spvRayQueryKHR+spvImageQuery -emit-spirv-directly
                -fvk-use-entrypoint-name -DRAY_TRACING ${ENTRY_ARGUMENTS}
                -o ${SHADER_OUTPUT}
        DEPENDS ${SHADER_SOURCE} ${SHADER_COMMON}
        COMMENT "Compiling Slang shader ${NAME} with ray queries"
        VERBATIM
    )
    set(GAME_SHADER_OUTPUTS ${GAME_SHADER_OUTPUTS} ${SHADER_OUTPUT} PARENT_SCOPE)
endfunction()

add_slang_shader(scene vertMain fragMain fragMainTranslucent fragMainFade) # the lit, textured, shadowed scene (opaque, translucent and dissolving)
add_slang_shader_rt(scene vertMain fragMain fragMainTranslucent fragMainFade)
add_slang_shader(shadow shadowVertMain)            # the sun's shadow map
add_slang_shader(lines lineVertMain lineFragMain)  # debug lines
add_slang_shader(cloud cloudVertMain cloudFragMain) # the clouds
add_slang_shader(sky skyVertMain skyFragMain)      # the sky: gradient, sun, moon and stars
add_slang_shader(precip precipVertMain precipFragMain) # the rain and the snow
add_slang_shader(glow glowVertMain glowFragMain)       # the halos around lamps
add_slang_shader(particles particlesVertMain particlesFragMain) # the smoke, the steam and the sparks of the machines
add_slang_shader(wireframe wireVertMain wireFragMain) # the wireframe debug view
add_slang_shader(model modelVertMain modelFragMain modelShadowVertMain modelMotionVertMain modelMotionFragMain) # glTF models: metallic-roughness materials, lit like the world
add_slang_shader_rt(model modelVertMain modelFragMain modelShadowVertMain modelMotionVertMain modelMotionFragMain)
add_slang_shader(occlusion depthReduceMain)            # shrinks the depth buffer for occlusion culling (compute)
add_slang_shader(cloudmap cloudMapBakeMain)            # bakes the blocky clouds' pattern into a picture (compute)
add_slang_shader(airmap airMapBakeMain)                # works out how much of the air the sun lights, for the shafts of light (compute)
add_slang_shader_rt(airmap airMapBakeMain)
add_slang_shader(cull cellUpdateMain drawableUpdateMain cullMain) # culls the chunks' meshes and makes their draw commands (compute)
add_slang_shader(temporal temporalVertMain motionFragMain taauFragMain) # the temporal upscaler: motion vectors from the depth, and the blend of this frame's samples into the history (fragment)
add_slang_shader(upscale upscaleVertMain easuFragMain rcasFragMain) # FSR 1: edge adaptive upsampling and sharpening of the scene's picture (fragment; fsr/ has AMD's headers)
add_slang_shader(hdr hdrVertMain hdrFragMain)                     # the HDR mode's last pass: the scene's and the menus' pictures into the scRGB swap chain image (fragment)
add_slang_shader(skymap skyBakeMain skyFilterMain)                # bakes the sky into two small cube maps, for the surfaces that mirror it and are lit by it (compute)

add_custom_target(GameShaders DEPENDS ${GAME_SHADER_OUTPUTS})
add_dependencies(Game GameShaders)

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
