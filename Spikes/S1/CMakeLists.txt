# Spike S1, the headless half: do double frames, camera-relative offsets and an integer clock hold up from 1 AU down to 1 m, and
# what do they cost? See Main.cpp for what it does and how to run it, and Docs/adr/008-numeric-model-frames-and-time.md for the
# decisions it measures. Its answer is in the plan (section 8.1); it stays for the one test below, which holds the numbers that the
# decisions rest on (the error of the offsets in pixels, the drift of the two clocks) against any change to the frame code.
# The render half of S1 (reverse-Z over 1 m to 1 AU, the atmosphere from space) needs a window and is phase 2.

add_executable(spike_s1 Main.cpp)
target_link_libraries(spike_s1 PRIVATE Core EngineWarnings)

# The tests' reference arithmetic (double-double poses) is the spike's reference too: it is only headers.
target_include_directories(spike_s1 PRIVATE "${PROJECT_SOURCE_DIR}/Tests")

# `--check`: smaller sizes, and the conditions asserted: the engine's offsets under 0.1 pixel at every distance from 1 AU to 1 m,
# floats in the root frame failing by orders of magnitude (so the check can fail), a round trip within a few ULPs at the radius of
# a planet and at 1 AU, the integer clock exact and the double one drifting. About 10 s in Debug.
add_test(NAME spike_s1_numeric_model_holds_from_one_au_to_one_meter COMMAND spike_s1 --check)
set_tests_properties(spike_s1_numeric_model_holds_from_one_au_to_one_meter PROPERTIES TIMEOUT 600)
