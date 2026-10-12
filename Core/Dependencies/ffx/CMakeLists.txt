# AMD's FidelityFX API, for the FSR 3 upscaler (Core/Src/Fsr3.cpp). Not a submodule: the SDK is a few hundred megabytes of sources, samples and media, and the game needs
# four headers and the prebuilt signed library, `amd_fidelityfx_vk.dll`, which it loads at run time (nothing is linked: the DLL's five functions are found by name, so a
# machine without it just has no FSR 3). The files are downloaded at the first configure, pinned to a commit and checked by hash, into sdk/ (not in git); without them, on a
# platform that is not Windows, or with -DENGINE_FSR3=OFF, the game builds without FSR 3.
#
# Everything in the SDK, the prebuilt library too, is under the MIT license (sdk/LICENSE.txt).

option(ENGINE_FSR3 "Build with AMD FSR 3 (downloads the FidelityFX API's headers and library, 9 MB, at the first configure)" ON)

if(NOT WIN32 OR NOT ENGINE_FSR3)
    return()
endif()

set(FFX_COMMIT c6efa6bf7f2027b3ec94f28578bb5965eabb9e55) # GPUOpen-LibrariesAndSDKs/FidelityFX-SDK, tag v1.1.4
set(FFX_URL "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/${FFX_COMMIT}")
set(FFX_SDK "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# path in the repository | path under sdk/ | sha256
set(FFX_FILES
    "LICENSE.txt|LICENSE.txt|82cf74fc23885107c7f69249ac3f1dac55898ff68320eb2c753984cae6b2d78a"
    "ffx-api/include/ffx_api/ffx_api.h|include/ffx_api/ffx_api.h|408b4203545e8299ed188fbb1d9ddfe0932b73ea6e8b14fe10edcf1f45771561"
    "ffx-api/include/ffx_api/ffx_api_types.h|include/ffx_api/ffx_api_types.h|dee2782813d22047c068e0fb27d1347324f8ce79d280a4672848b3b294cb12fe"
    "ffx-api/include/ffx_api/ffx_upscale.h|include/ffx_api/ffx_upscale.h|1155bcdcea9c10e6a95507bc9422ca062a853ac84250f0b09a637a66836b3ac1"
    "ffx-api/include/ffx_api/vk/ffx_api_vk.h|include/ffx_api/vk/ffx_api_vk.h|a50a8d5ff5689a10a6ce378f2df5569fd880c89ec46e8356aaf35eb40512edd9"
    "PrebuiltSignedDLL/amd_fidelityfx_vk.dll|amd_fidelityfx_vk.dll|a1624cc4238fef046f30c4d80ce3f47be63fc5f5373f49e3ee9edb9960f54c78"
)

set(FFX_AVAILABLE TRUE)
foreach(entry IN LISTS FFX_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 remote)
    list(GET parts 1 local)
    list(GET parts 2 hash)
    set(path "${FFX_SDK}/${local}")
    if(NOT EXISTS "${path}")
        message(STATUS "FSR 3: downloading ${remote}")
        file(DOWNLOAD "${FFX_URL}/${remote}" "${path}" EXPECTED_HASH SHA256=${hash} STATUS status TLS_VERIFY ON TIMEOUT 600)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${path}")
            message(WARNING "FSR 3: could not download ${remote} (${status}); building without FSR 3")
            set(FFX_AVAILABLE FALSE)
            break()
        endif()
    endif()
endforeach()
if(NOT FFX_AVAILABLE)
    return()
endif()

add_library(ffx_sdk INTERFACE)
target_include_directories(ffx_sdk SYSTEM INTERFACE "${FFX_SDK}/include")

# Where the library is, for the game's build to copy next to the executable, and the license that goes with it.
set(FFX_DLL "${FFX_SDK}/amd_fidelityfx_vk.dll" CACHE INTERNAL "")
set(FFX_LICENSE "${FFX_SDK}/LICENSE.txt" CACHE INTERNAL "")
