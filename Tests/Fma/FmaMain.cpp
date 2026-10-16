// The safety net for rule 3 of Docs/adr/002-determinism.md (no fused multiply-add). FmaTests is the tests of Tests/Math/
// built a second time with -mfma, which lets the compiler use the fused instruction wherever its rules allow. Core
// carries -ffp-contract=off to every target that links it, so the instruction must never appear in our arithmetic, and
// every pinned value must come out the same here as in CoreTests. Take the option out of Core/CMakeLists.txt and this
// program fails; that is its whole job.
//
// This file only supplies main() and the checks that the net itself is sound. It runs as one CTest entry, not one per test
// case, so a failure here says "the FMA build disagrees" and the output says which test.
#include <cstdint>
#include <cstdio>

// This file is where doctest's own code is compiled in, because the program supplies its own main().
#define DOCTEST_CONFIG_IMPLEMENT
#include <doctest/doctest.h>
#include "Math/Random.hpp"

float fusedMultiplyAdd(float a, float b, float c); // Fused.cpp

namespace {

// a*b+c as this build compiles it under the engine's rule (-ffp-contract=off from Core): two roundings. Not inline, so that
// the compiler cannot see the arguments. fusedMultiplyAdd is the same expression in Fused.cpp, which is compiled with
// -ffp-contract=fast and so, with -mfma, becomes a single instruction.
[[gnu::noinline]] float separateMultiplyAdd(float a, float b, float c) { return a * b + c; }

} // namespace

TEST_CASE("the_fma_build_is_really_able_to_fuse_so_agreeing_results_mean_something") {
  // If this build could not fuse, FmaTests would pass for no reason. It can: about a quarter of random a*b+c differ
  // between the fused and the separately rounded version. (And if the engine's rule were lost, they would not differ.)
#if defined(__FMA__)
  math::Stream stream(2026, 4);
  int differing = 0;
  for (int i = 0; i < 10'000; ++i) {
    float const a = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    float const b = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    float const c = static_cast<float>(stream.nextDouble() * 20.0 - 10.0);
    differing += fusedMultiplyAdd(a, b, c) != separateMultiplyAdd(a, b, c);
  }
  CHECK(differing > 1000);
  CHECK(differing < 4000);
#else
  FAIL("FmaTests was not compiled with -mfma: the net does not catch anything");
#endif
}

int main(int argc, char **argv) {
#if defined(__x86_64__) || defined(__i386__)
  // Running an FMA instruction on a CPU without it would be an illegal-instruction crash, not a test result. Say so and
  // let CTest show it as skipped (SKIP_RETURN_CODE in Tests/CMakeLists.txt) rather than as a pass.
  if (!__builtin_cpu_supports("fma")) {
    std::puts("skipped: this CPU has no FMA instruction, so the FMA build cannot run here");
    return 77;
  }
#endif
  doctest::Context context;
  context.applyCommandLine(argc, argv);
  return context.run();
}
