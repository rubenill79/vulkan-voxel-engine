# Each of these is a git submodule under Tests/Dependencies/, added as a subproject, the way Core's are in
# Core/Dependencies.cmake. They are kept apart from Core's because only the tests link them.
#
# doctest (v2.5.3): the test framework. DOCTEST_NO_INSTALL: it has no business in an install step. The
# target used is doctest_with_main, a static library that supplies main(), so a test file is just
# `#include <doctest/doctest.h>` and TEST_CASE blocks. SYSTEM, as with Core's dependencies, keeps warnings
# from its headers out of our build.
set(DOCTEST_NO_INSTALL ON CACHE BOOL "" FORCE)
add_subdirectory(Dependencies/doctest SYSTEM)

# doctest_discover_tests(), used in Tests/CMakeLists.txt, comes with doctest as a CMake module rather than as a
# target, so its folder has to be on the module path.
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/Dependencies/doctest/scripts/cmake")
include(doctest)
