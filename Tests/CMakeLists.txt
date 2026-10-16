# One executable that runs every test in the repository, registered with CTest (see enable_testing() in
# the root CMakeLists.txt). Tests/ mirrors the layers they test: Tests/<Layer>/ for the headers of that
# layer under Core/Include/. CONFIGURE_DEPENDS re-runs the glob on reconfigure, so a new test file is
# picked up automatically.

# The tests' own third-party libraries (doctest), added as subdirectories from Tests/Dependencies/. Lives
# in a file of its own, as Core's does; include() runs in this file's scope, so the doctest::doctest_with_main
# target and the doctest_discover_tests() function it provides are ready by the time they are used below.
include(Dependencies.cmake)

file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
# The glob walks the whole folder, which includes doctest's own sources and examples.
list(FILTER TEST_SOURCES EXCLUDE REGEX "/Dependencies/")

add_executable(CoreTests ${TEST_SOURCES})

target_link_libraries(CoreTests PRIVATE Core EngineWarnings doctest::doctest_with_main)

# Helpers the tests share (Tests/Support/) are included as "Support/X.hpp".
target_include_directories(CoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

# One CTest entry per TEST_CASE, found by asking the built executable for its list (a post-build step, so a
# new test needs no CMake re-run). That is what gives each test its own pass/fail and its own timeout,
# which keeps a test that hangs from hanging the whole run, and what CMake Tools' Test Explorer lists.
# The timeout is generous: it is there to stop a deadlock, not to police speed.
doctest_discover_tests(CoreTests PROPERTIES TIMEOUT 120)
