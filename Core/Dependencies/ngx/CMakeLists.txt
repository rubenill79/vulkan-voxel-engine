# NVIDIA's NGX SDK, for DLSS (Core/Src/Dlss.cpp). Not a submodule: NVIDIA's repository is 860 MB (every version of every library), and the game needs
# four files of it. They are downloaded at the first configure, pinned to a commit and checked by hash, into sdk/ (not in git), and the game builds without
# DLSS (`UpscaleMode::Dlss` is then not offered) when they cannot be: no network, a platform that is not Windows, or -DENGINE_DLSS=OFF.
#
# The NGX library is an MSVC build and this project's toolchain is MinGW (clang and GNU ld), which links the library's objects wrongly: see ngx_prepare.cpp for
# what is done to them, and ngx_shim.cpp for the little the objects take from the MSVC runtime. The `ngx` target holds both.
#
# NVIDIA's license is sdk/LICENSE.txt (the RTX SDKs license). It does not allow modifying the SDK; what ngx_prepare does is a change to the linker's flags in the
# objects, made at build time on the machine that builds, and nothing of the SDK is stored in this repository.

option(ENGINE_DLSS "Build with NVIDIA DLSS (downloads the DLSS SDK's files, 63 MB, at the first configure)" ON)

if(NOT WIN32 OR NOT ENGINE_DLSS)
    return()
endif()

set(NGX_COMMIT 374959484e79a640feaba44c93ac8cfb0a03f5b5) # NVIDIA/DLSS "DLSS 310.9.1 SDK"
set(NGX_URL "https://raw.githubusercontent.com/NVIDIA/DLSS/${NGX_COMMIT}")
set(NGX_SDK "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# path in the repository | path under sdk/ | sha256
set(NGX_FILES
    "LICENSE.txt|LICENSE.txt|d4216e39ebef5f9b50a6712ebb37beeb5379862a67733a9999c651f21592aaf0"
    "lib/Windows_x86_64/x64/nvsdk_ngx_d.lib|nvsdk_ngx_d.lib|4b6cecad7f1906571c94010241f650e4a5457e64fad49ddaccb82de79f6c2999"
    "lib/Windows_x86_64/rel/nvngx_dlss.dll|nvngx_dlss.dll|3975567b8943c53acce397f2b72380092f84f162d00b0d2c7d08a1025c563983"
    "include/nvsdk_ngx.h|include/nvsdk_ngx.h|dc38e7467cf415379c9d12ae1b6e4a494c453ed92720fb53e92aecb523e7b848"
    "include/nvsdk_ngx_defs.h|include/nvsdk_ngx_defs.h|ea23f33497cd274860d1c25a97644fce807dcb0037c594547203343103fad03e"
    "include/nvsdk_ngx_defs_dlssd.h|include/nvsdk_ngx_defs_dlssd.h|2e97fe1595b1334f71b51724f2cb67496e8c296a7a2eec5606da53055882e716"
    "include/nvsdk_ngx_defs_dlssg.h|include/nvsdk_ngx_defs_dlssg.h|98ec3a6faa5aa250828c174bf8f3491aafac693dfe57cc798049c8918597fc60"
    "include/nvsdk_ngx_defs_vk.h|include/nvsdk_ngx_defs_vk.h|0a24d0861ace7d6b9362a67b7f08bea1b33ea123c5ce730b19133de8a891d031"
    "include/nvsdk_ngx_helpers.h|include/nvsdk_ngx_helpers.h|5bcbadfe7478b802cf6d3aca4dc5ddd7d0889b99726e69c63f9e9bd555f44471"
    "include/nvsdk_ngx_helpers_dlssd.h|include/nvsdk_ngx_helpers_dlssd.h|a25fdda925b479dfe869593aeba311ef08793da54e0391f2fe2fe756cbef5532"
    "include/nvsdk_ngx_helpers_dlssd_vk.h|include/nvsdk_ngx_helpers_dlssd_vk.h|11df8fbda532a97fe867c8ef2b40058b49b7898183710f3468e55b1eedb8f40b"
    "include/nvsdk_ngx_helpers_dlssg.h|include/nvsdk_ngx_helpers_dlssg.h|6881d21419c40c78ec948b326902ece09fc112b0223144d51c4905f3fced7a1f"
    "include/nvsdk_ngx_helpers_dlssg_vk.h|include/nvsdk_ngx_helpers_dlssg_vk.h|b371d90b9f4372b9a415e68a0afbdc2f31b7b552e219a9637d848749bc965316"
    "include/nvsdk_ngx_helpers_vk.h|include/nvsdk_ngx_helpers_vk.h|c192bff72138f12f770db48e12c1d8f712dfc81ea0e8e055ebb27d8dd1b31623"
    "include/nvsdk_ngx_params.h|include/nvsdk_ngx_params.h|943bc8cc5cdae03b6303016fbad3183636f2335ae27a2d18776798c3b4efabbc"
    "include/nvsdk_ngx_params_dlssd.h|include/nvsdk_ngx_params_dlssd.h|d41e3ba8f1d72583b55273092c99bf426dc4a0d46de827229e25d5b1325a370e"
    "include/nvsdk_ngx_params_dlssg.h|include/nvsdk_ngx_params_dlssg.h|c24fa5aa68ffa2808c828b75cfa32843f1606f80a145f84055ac450d7e6c74ad"
    "include/nvsdk_ngx_vk.h|include/nvsdk_ngx_vk.h|2d364ce7132881eb669e9498fd570d74cba563b1fbebc82c235f8e1ad2dd8b6d"
)

set(NGX_AVAILABLE TRUE)
foreach(entry IN LISTS NGX_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 remote)
    list(GET parts 1 local)
    list(GET parts 2 hash)
    set(path "${NGX_SDK}/${local}")
    if(NOT EXISTS "${path}")
        message(STATUS "DLSS: downloading ${remote}")
        file(DOWNLOAD "${NGX_URL}/${remote}" "${path}" EXPECTED_HASH SHA256=${hash} STATUS status TLS_VERIFY ON TIMEOUT 600)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${path}")
            message(WARNING "DLSS: could not download ${remote} (${status}); building without DLSS")
            set(NGX_AVAILABLE FALSE)
            break()
        endif()
    endif()
endforeach()
if(NOT NGX_AVAILABLE)
    return()
endif()

# Host tool that makes the library's objects linkable (see ngx_prepare.cpp) and the objects it makes. The library holds the objects of the other graphics APIs
# too; only the ones the Vulkan side needs are taken.
add_executable(ngx_prepare ngx_prepare.cpp)
set(NGX_MEMBERS nvsdk_ngx_vulkan_lib.obj nvsdk_ngx_lib_windows.obj util-log.obj nvassert.obj common_lib.obj nvsdk_ngx_parameters_lib.obj)
set(NGX_OBJECT_DIR "${CMAKE_CURRENT_BINARY_DIR}/objects")
set(NGX_OBJECTS "")
foreach(member IN LISTS NGX_MEMBERS)
    list(APPEND NGX_OBJECTS "${NGX_OBJECT_DIR}/${member}")
endforeach()
add_custom_command(
    OUTPUT ${NGX_OBJECTS}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${NGX_OBJECT_DIR}"
    COMMAND ngx_prepare "${NGX_SDK}/nvsdk_ngx_d.lib" "${NGX_OBJECT_DIR}" ${NGX_MEMBERS}
    DEPENDS ngx_prepare "${NGX_SDK}/nvsdk_ngx_d.lib"
    COMMENT "Preparing NVIDIA's NGX objects for GNU ld"
    VERBATIM
)
set_source_files_properties(${NGX_OBJECTS} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)

add_library(ngx STATIC ngx_shim.cpp ${NGX_OBJECTS})
target_include_directories(ngx SYSTEM PUBLIC "${NGX_SDK}/include")

# Where the feature library is, for the game's build to copy next to the executable (NGX looks for it there), and the license that goes with it.
set(NGX_DLSS_DLL "${NGX_SDK}/nvngx_dlss.dll" CACHE INTERNAL "")
set(NGX_LICENSE "${NGX_SDK}/LICENSE.txt" CACHE INTERNAL "")
