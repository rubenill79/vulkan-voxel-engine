# One executable that runs every test in the repository, registered with CTest (see enable_testing() in
# the root CMakeLists.txt). Tests/ mirrors the layers they test: Tests/<Layer>/ for the headers of that
# layer under Core/Include/. CONFIGURE_DEPENDS re-runs the glob on reconfigure, so a new test file is
# picked up automatically.

# The tests' own third-party libraries (doctest), added as subdirectories from Tests/Dependencies/. Lives
# in a file of its own, as Core's does; include() runs in this file's scope, so the doctest::doctest_with_main
# target and the doctest_discover_tests() function it provides are ready by the time they are used below.
include(Dependencies.cmake)

file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
# The glob walks the whole folder, which includes doctest's own sources and examples, Tests/Fma/, which has a main() of
# its own (see below), Tests/CrashHelper/ and Tests/GenFusedControl/, programs of their own too, and Tests/Render/, Tests/RenderGpu/ and
# Tests/Editor/, which are Render's and the editor's (below): the tests of Core do not link the graphics layer.
list(FILTER TEST_SOURCES EXCLUDE REGEX "/(Dependencies|Fma|CrashHelper|GenFusedControl|Render|RenderGpu|Editor)/")

add_executable(CoreTests ${TEST_SOURCES})

target_link_libraries(CoreTests PRIVATE Core EngineWarnings doctest::doctest_with_main)

# Helpers the tests share (Tests/Support/) are included as "Support/X.hpp".
target_include_directories(CoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# A program that crashes on purpose, which the tests of Crash/ start as a child process to look at the reports it leaves
# (a test cannot crash itself). It is built before the tests and its path goes into them as ENGINE_CRASH_HELPER.
add_executable(CrashHelper CrashHelper/CrashHelper.cpp)
target_link_libraries(CrashHelper PRIVATE Core EngineWarnings)
add_dependencies(CoreTests CrashHelper)
target_compile_definitions(CoreTests PRIVATE "ENGINE_CRASH_HELPER=\"$<TARGET_FILE:CrashHelper>\"")
# The repository's root, for the test that reads the deterministic sources and looks for calls ADR 002 bans (Tests/Gen/BannedCallsTests.cpp).
target_compile_definitions(CoreTests PRIVATE "ENGINE_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\"")

# One CTest entry per TEST_CASE, found by asking the built executable for its list (a post-build step, so a
# new test needs no CMake re-run). That is what gives each test its own pass/fail and its own timeout,
# which keeps a test that hangs from hanging the whole run, and what CMake Tools' Test Explorer lists.
# The timeout is generous: it is there to stop a deadlock, not to police speed.
doctest_discover_tests(CoreTests PROPERTIES TIMEOUT 120)

# The safety net for "no fused multiply-add" (Docs/adr/002-determinism.md, rule 3): the tests of Math/ and Universe/ built a
# second time with -mfma, together with the frame tree's own source (Core/Src/Universe/Frames.cpp, the one non-inline
# deterministic code outside the headers), so that the compiler may fuse a*b+c wherever its rules allow. Core carries -ffp-contract=off to everything
# that links it, so nothing may be fused and every pinned value has to be the same as in CoreTests; remove the option from
# Core/CMakeLists.txt and this fails. x86 only: on ARM a fused instruction is part of the base architecture, so CoreTests
# already runs with it available and needs no second build. It is one CTest entry (the executable has its own main(), which
# also reports "skipped", exit code 77, on a CPU without FMA).
string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" ENGINE_PROCESSOR)
if(ENGINE_PROCESSOR MATCHES "^(amd64|x86_64|x86|i[3-6]86)$")
    # The evaluator's tests too (Tests/Gen/EvaluateTests.cpp, with the generation graph's own sources: its ops are deterministic code that calls
    # the noise headers, which are compiled by whoever includes them), under the same condition: the very same pinned values.
    file(GLOB FMA_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Math/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Universe/*.cpp"
         "${CMAKE_CURRENT_SOURCE_DIR}/Gen/Evaluate*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Planet/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Fma/*.cpp"
         "${CMAKE_CURRENT_SOURCE_DIR}/Stars/ProceduralTests.cpp")
    # The planet's mapping, sampler, mesh and selection (Docs/adr/015-far-terrain-on-a-sphere.md) are deterministic code too, and the same sources and tests are built here.
    # So is the made sky of the stars (Docs/adr/021-stars-and-the-night-sky.md, Procedural.cpp): the same pinned hash with the compiler allowed to fuse.
    file(GLOB FMA_PLANET_SOURCES CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/Core/Src/Planet/*.cpp")
    # (The copy of Frames.cpp in this program comes before Core's in the link, so Core's is not used here; the same for the generation graph's.)
    add_executable(FmaTests ${FMA_SOURCES} ${FMA_PLANET_SOURCES} "${PROJECT_SOURCE_DIR}/Core/Src/Universe/Frames.cpp" "${PROJECT_SOURCE_DIR}/Core/Src/Universe/FrameData.cpp" "${PROJECT_SOURCE_DIR}/Core/Src/Universe/Bodies.cpp"
                   "${PROJECT_SOURCE_DIR}/Core/Src/Gen/Ops.cpp" "${PROJECT_SOURCE_DIR}/Core/Src/Gen/Program.cpp" "${PROJECT_SOURCE_DIR}/Core/Src/Gen/Evaluate.cpp"
                   "${PROJECT_SOURCE_DIR}/Core/Src/Stars/Procedural.cpp" "${PROJECT_SOURCE_DIR}/Core/Src/Stars/Catalogue.cpp")
    target_link_libraries(FmaTests PRIVATE Core EngineWarnings doctest::doctest)
    target_include_directories(FmaTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    # The planet's agreement test (Tests/Planet/VoxelAgreementTests.cpp) reads the scene's generator document from the repository.
    target_compile_definitions(FmaTests PRIVATE "ENGINE_SOURCE_DIR=\"${PROJECT_SOURCE_DIR}\"")
    # -O2 in every build type: the compiler fuses only when it optimizes, so at -O0 (Debug) this program would pass
    # whatever Core's options say.
    target_compile_options(FmaTests PRIVATE -mfma -O2)
    # The one file that may fuse, to prove that this build can (Tests/Fma/FmaMain.cpp compares it with the engine's rule).
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/Fma/Fused.cpp" PROPERTIES COMPILE_OPTIONS "-ffp-contract=fast")
    add_test(NAME fma_build_of_the_math_tests COMMAND FmaTests)
    set_tests_properties(fma_build_of_the_math_tests PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)

    # The control for the evaluator's pinned hash (Tests/GenFusedControl/GenFusedControl.cpp): the generation graph's own sources compiled to fuse
    # (-ffp-contract=fast, which wins over Core's option because a source's options come last), which must give another hash than the pinned one. The
    # sources are included from three wrapper files, so that the option is on these copies and not on the ones FmaTests builds under the engine's rule.
    add_executable(GenFusedControl GenFusedControl/GenFusedControl.cpp GenFusedControl/FusedOps.cpp GenFusedControl/FusedProgram.cpp
                   GenFusedControl/FusedEvaluate.cpp)
    target_link_libraries(GenFusedControl PRIVATE Core EngineWarnings)
    target_include_directories(GenFusedControl PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_compile_options(GenFusedControl PRIVATE -mfma -O2)
    set_source_files_properties(GenFusedControl/FusedOps.cpp GenFusedControl/FusedProgram.cpp GenFusedControl/FusedEvaluate.cpp
                                PROPERTIES COMPILE_OPTIONS "-ffp-contract=fast")
    add_test(NAME gen_evaluator_that_may_fuse_gives_other_hashes COMMAND GenFusedControl)
    set_tests_properties(gen_evaluator_that_may_fuse_gives_other_hashes PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
endif()

# Render's tests (Docs/adr/009-graphics-foundation.md, section G). RenderTests is the parts that need no GPU (the policy functions,
# the choice of a device, the retirement list, the shape of a validation line, the importer's pure parts): they run everywhere,
# in the default run, and CI builds them. The tests that make a device are another program, RenderGpuTests, and are opt-in:
# configure with -DENGINE_GPU_TESTS=ON and run `ctest -L gpu`. They never open a window (a window is a scripted run of Game).
file(GLOB_RECURSE RENDER_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Render/*.cpp")
add_executable(RenderTests ${RENDER_TEST_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/Support/TempDir.cpp")
target_link_libraries(RenderTests PRIVATE Render EngineWarnings doctest::doctest_with_main)
target_include_directories(RenderTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
doctest_discover_tests(RenderTests PROPERTIES TIMEOUT 120)

# The editor's tests (Docs/adr/013-inspector-and-undo.md): the inspector and the workspace drawn on a headless ImGui context that is fed
# mouse and keyboard events, with no GPU and no window; they run everywhere and CI builds them.
file(GLOB_RECURSE EDITOR_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Editor/*.cpp")
add_executable(EditorTests ${EDITOR_TEST_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/Support/TempDir.cpp")
target_link_libraries(EditorTests PRIVATE Editor EngineWarnings doctest::doctest_with_main)
target_include_directories(EditorTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
doctest_discover_tests(EditorTests PROPERTIES TIMEOUT 120)

option(ENGINE_GPU_TESTS "Build and register the tests that need a GPU (ctest -L gpu); off by default, CI does not set it" OFF)
if(ENGINE_GPU_TESTS)
    file(GLOB_RECURSE RENDER_GPU_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/RenderGpu/*.cpp")
    add_executable(RenderGpuTests ${RENDER_GPU_TEST_SOURCES} "${CMAKE_CURRENT_SOURCE_DIR}/Support/TempDir.cpp")
    target_link_libraries(RenderGpuTests PRIVATE Render EngineWarnings doctest::doctest_with_main)
    target_include_directories(RenderGpuTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    # The scene tests read the engine's own shaders from the source tree, as the base layer of a virtual file system.
    target_compile_definitions(RenderGpuTests PRIVATE "ENGINE_RENDER_RESOURCES_DIR=\"${CMAKE_SOURCE_DIR}/Render/Resources\"")
    # A GPU test is allowed longer than a unit test: a device takes a moment to make and a shader to compile.
    doctest_discover_tests(RenderGpuTests PROPERTIES TIMEOUT 300 LABELS gpu)
endif()
