# Intel's XeSS SDK (super resolution, Core/Src/Xess.cpp). Not a submodule: the repository holds samples and several versions of binaries, and the game needs two
# headers (MIT) and the library, `libxess.dll`, which it loads at run time (nothing is linked: the DLL's functions are found by name, so a machine without it
# just has no XeSS). The files are downloaded at the first configure, pinned to a commit and checked by hash, into sdk/ (not in git); without them, on a platform that
# is not Windows, or with -DENGINE_XESS=OFF, the game builds without XeSS.
#
# The headers are MIT licensed (sdk/MIT.txt); the library is under Intel's own license (sdk/LICENSE.txt), which is copied beside it.

option(ENGINE_XESS "Build with Intel XeSS (downloads the XeSS SDK's headers and library, 78 MB, at the first configure)" ON)

if(NOT WIN32 OR NOT ENGINE_XESS)
    return()
endif()

set(XESS_COMMIT de0fb9c1c510661c571164e1418ceca8101dab69) # intel/xess, XeSS SDK 3.0.2
set(XESS_URL "https://raw.githubusercontent.com/intel/xess/${XESS_COMMIT}")
set(XESS_SDK "${CMAKE_CURRENT_SOURCE_DIR}/sdk")

# path in the repository | path under sdk/ | sha256
set(XESS_FILES
    "LICENSE.txt|LICENSE.txt|784be42c39a4a4d03cf85d88e15e59d75828fca773ce45b8dbfffbd7eaf208df"
    "inc/MIT.txt|MIT.txt|f09a35f93520e4efa65c413a5c9797e96e0c2138fe53ea416e8e90ab2bc9fed7"
    "inc/xess/xess.h|include/xess/xess.h|d6f09f2dfa7050c09c679fbada2281cef421cdb14a51afd94efd9ac366d71677"
    "inc/xess/xess_vk.h|include/xess/xess_vk.h|60d677e15444d92af78c6751c0d1e94deac27d92640894495ed82030bd7c2e72"
    "bin/libxess.dll|libxess.dll|251659dd84a3e84de67c886a4186e01f3eca49b00641906fe38bb6b807e5d5b7"
)

set(XESS_AVAILABLE TRUE)
foreach(entry IN LISTS XESS_FILES)
    string(REPLACE "|" ";" parts "${entry}")
    list(GET parts 0 remote)
    list(GET parts 1 local)
    list(GET parts 2 hash)
    set(path "${XESS_SDK}/${local}")
    if(NOT EXISTS "${path}")
        message(STATUS "XeSS: downloading ${remote}")
        file(DOWNLOAD "${XESS_URL}/${remote}" "${path}" EXPECTED_HASH SHA256=${hash} STATUS status TLS_VERIFY ON TIMEOUT 900)
        list(GET status 0 code)
        if(NOT code EQUAL 0)
            file(REMOVE "${path}")
            message(WARNING "XeSS: could not download ${remote} (${status}); building without XeSS")
            set(XESS_AVAILABLE FALSE)
            break()
        endif()
    endif()
endforeach()
if(NOT XESS_AVAILABLE)
    return()
endif()

add_library(xess_sdk INTERFACE)
target_include_directories(xess_sdk SYSTEM INTERFACE "${XESS_SDK}/include")

# Where the library is, for the game's build to copy next to the executable, and the license that goes with it.
set(XESS_DLL "${XESS_SDK}/libxess.dll" CACHE INTERNAL "")
set(XESS_LICENSE "${XESS_SDK}/LICENSE.txt" CACHE INTERNAL "")
