# One executable that runs every test in the repository, registered with CTest (see enable_testing() in
# the root CMakeLists.txt). Tests/ mirrors the layers they test: Tests/<Layer>/ for the headers of that
# layer under Core/Include/. CONFIGURE_DEPENDS re-runs the glob on reconfigure, so a new test file is
# picked up automatically.
file(GLOB_RECURSE TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")

add_executable(CoreTests ${TEST_SOURCES})

target_link_libraries(CoreTests PRIVATE Core EngineWarnings)

# For "Check.hpp". Core's own headers come through the Core target.
target_include_directories(CoreTests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")

add_test(NAME CoreTests COMMAND CoreTests)
