# CONFIGURE_DEPENDS re-runs this glob on reconfigure, so new .cpp files under Src/ are picked
# up automatically (just re-run cmake / rebuild) without editing this list by hand. The glob is
# recursive because the sources are grouped by subsystem, as the headers are: Src/ECS/Registry.cpp
# implements Include/ECS/Registry.hpp, and Tests/ECS/ tests it.
file(GLOB_RECURSE CORE_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Src/*.cpp")

# Vulkan::Vulkan already resolved by the root CMakeLists.txt's find_package(Vulkan REQUIRED),
# which runs before add_subdirectory(Core), so no need to find_package() it again here.

# Third-party libraries (GLFW, GLM, ImGui, stb, tinygltf), added as subdirectories from Core/Dependencies/.
# Lives here (not in the root CMakeLists.txt) because Core is what actually links them below;
# include() runs in this file's scope, so the add_subdirectory() paths inside it are still
# resolved relative to Core/, and the glfw/glm/imgui/stb/tinygltf targets it creates are ready by the time
# target_link_libraries(Core ...) needs them.
include(Dependencies.cmake)

add_library(Core STATIC)

target_sources(Core PRIVATE ${CORE_SOURCES})

# PUBLIC: Game (and anything else linking Core) also gets this include path.
target_include_directories(Core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/Include"
)

# vulkan.hpp (Vulkan-Hpp) configuration:
# - DISPATCH_LOADER_DYNAMIC: load Vulkan entry points at runtime instead of static-linking libvulkan.
# - NO_STRUCT_CONSTRUCTORS: use aggregate/designated initialization for Vk*CreateInfo structs
#   instead of the Vulkan-Hpp constructor helpers.
# - HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS: treat VK_ERROR_OUT_OF_DATE_KHR as a success code so it
#   doesn't throw, since it's a normal/expected result when e.g. the window gets resized.
# GLM_FORCE_RADIANS: glm's trig functions take/return radians (not degrees). Set globally rather
# than as a #define before each header's own <glm/glm.hpp> include, since it must be defined
# before the first time any translation unit sees that header - a per-header #define is fragile
# across multiple headers each pulling glm independently.
# GLM_FORCE_DEPTH_ZERO_TO_ONE: glm's projection matrices target Vulkan's [0,1] depth range instead
# of OpenGL's [-1,1] (glm::perspective() otherwise assumes OpenGL conventions).
# GLM_ENABLE_EXPERIMENTAL: glm's "experimental" extensions (<glm/gtx/...>) aren't API-stable and
# only compile with this defined; the one wanted is <glm/gtx/hash.hpp>, std::hash specializations
# for glm's vector types (to key an unordered_map by a vertex or a position).
target_compile_definitions(Core PUBLIC
    VULKAN_HPP_DISPATCH_LOADER_DYNAMIC=1
    VULKAN_HPP_NO_STRUCT_CONSTRUCTORS=1
    VULKAN_HPP_HANDLE_ERROR_OUT_OF_DATE_AS_SUCCESS
    GLM_FORCE_RADIANS
    GLM_FORCE_DEPTH_ZERO_TO_ONE
    GLM_ENABLE_EXPERIMENTAL
)

# Threads::Threads: the job system uses std::thread, which on Linux needs the threads library on the link line
# (-pthread) and on Windows needs nothing. PUBLIC so whatever links Core and starts threads of its own gets it too.
find_package(Threads REQUIRED)

# PUBLIC so Game inherits these libraries transitively just by linking Core.
target_link_libraries(Core PUBLIC glfw glm imgui stb Vulkan::Vulkan Threads::Threads)

# Stack traces (Assert/ prints one when an assertion fails): std::stacktrace is standard C++23, but libstdc++ keeps its
# implementation in a library of its own that the link line has to name, libstdc++exp from GCC 14 and libstdc++_libbacktrace
# in GCC 13. Tried in that order, after trying with no library at all (another standard library may not need one). If none
# links, ENGINE_HAS_STACKTRACE stays off and a failed assertion reports no stack: the code still builds and runs.
include(CheckCXXSourceCompiles)
set(ENGINE_STACKTRACE_TEST "#include <stacktrace>\nint main() { return static_cast<int>(std::stacktrace::current().size()); }")
set(ENGINE_STACKTRACE_LIBRARY "")
set(ENGINE_STACKTRACE_FOUND OFF)
set(ENGINE_STACKTRACE_INDEX 0)
foreach(candidate "" "stdc++exp" "stdc++_libbacktrace")
    set(CMAKE_REQUIRED_LIBRARIES ${candidate})
    check_cxx_source_compiles("${ENGINE_STACKTRACE_TEST}" ENGINE_STACKTRACE_LINKS_${ENGINE_STACKTRACE_INDEX})
    if(ENGINE_STACKTRACE_LINKS_${ENGINE_STACKTRACE_INDEX})
        set(ENGINE_STACKTRACE_FOUND ON)
        set(ENGINE_STACKTRACE_LIBRARY "${candidate}")
        break()
    endif()
    math(EXPR ENGINE_STACKTRACE_INDEX "${ENGINE_STACKTRACE_INDEX} + 1")
endforeach()
unset(CMAKE_REQUIRED_LIBRARIES)
if(ENGINE_STACKTRACE_FOUND)
    target_compile_definitions(Core PRIVATE ENGINE_HAS_STACKTRACE=1)
    if(ENGINE_STACKTRACE_LIBRARY)
        # PUBLIC: Core is a static library, so whatever links it needs the library its object files call into.
        target_link_libraries(Core PUBLIC ${ENGINE_STACKTRACE_LIBRARY})
    endif()
    message(STATUS "std::stacktrace: available (library: '${ENGINE_STACKTRACE_LIBRARY}')")
else()
    message(WARNING "std::stacktrace is not available with this toolchain: failed assertions will not print a stack")
endif()

# No fused multiply-add: a*b+c rounds twice, as IEEE 754 defines it, and not once as a fused instruction does, so the
# numbers of deterministic code (Math/, the generator, the mesher) are the same on a CPU that has the instruction and on
# one that does not. PUBLIC because the headers of Math/ are compiled by whoever includes them. Measured: with FMA on,
# 26% of ordinary a*b+c results change. Never -ffast-math or -ffp-contract=fast for a target that links Core
# (Docs/adr/002-determinism.md, rule 3).
target_compile_options(Core PUBLIC "$<$<COMPILE_LANGUAGE:CXX>:-ffp-contract=off>")

# Debug info in a Release build. Without it a stack trace from an optimized build has no names in it, only addresses and
# noise (measured with std::stacktrace); with it the trace is as readable as Debug's. Line tables alone (-g1) are not
# enough: they give the right file and line, but no function entries, so the standard library falls back to the symbol table
# and names a function with internal linkage after some other symbol (measured: "register_frame_ctor" for every static
# function of the crash test program), and a wrong name is worse than none. It changes no generated code, only the size of
# the executable (the crash test program is 7.1 MB with -g); a shipped game would keep the debug info
# in a separate file. PUBLIC so that Game and the tests, whose frames are the ones a report shows, carry it too.
target_compile_options(Core PUBLIC "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:CXX>>:-g>")

# tinygltf privately: only the glTF loader's .cpp includes its header, and what it reads reaches the
# rest of the engine as the engine's own types.
# EngineWarnings (root CMakeLists.txt) privately too: our warning flags apply to compiling Core, and are
# not passed on to what links it.
target_link_libraries(Core PRIVATE tinygltf EngineWarnings)
