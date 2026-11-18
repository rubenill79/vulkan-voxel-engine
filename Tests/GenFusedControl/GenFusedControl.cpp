// The control for the generation graph's pinned hash (Docs/adr/014-generation-graph.md, section G; Docs/adr/002-determinism.md, rule 3). The pinned hash
// of the terrain graph is held by `FmaTests` in a build that is allowed to fuse, which only means something if a build that *does* fuse gives another
// one. This program is the evaluator's own sources (Core/Src/Gen/) compiled with `-mfma -O2 -ffp-contract=fast`, which turns every `a * b + c` of the
// noise, the smoothsteps and the mixes into one instruction, and it passes only if the hash then differs from the pinned one.
//
// It also computes the hash from the hand-written formulas, which this file compiles under the engine's rule (-ffp-contract=off from Core): that one
// must be the pinned hash, so the control cannot pass because its points or its hashing are not those of the test. The same shape as spike S3's
// `spike_s3_a_generator_that_may_fuse_gives_other_hashes`.
//
// Exit codes: 0 the control holds, 1 the fused evaluator gave the pinned hash (the control is blind), 2 the formulas did not (the control is not
// measuring what the test measures), 3 the graph did not compile, 77 no FMA on this CPU.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "Gen/Evaluate.hpp"
#include "Gen/Program.hpp"
#include "Support/GenFixtures.hpp"

int main() {
#if defined(__x86_64__) || defined(__i386__)
  if (!__builtin_cpu_supports("fma")) {
    std::puts("skipped: this CPU has no FMA instruction, so the fused build cannot run here");
    return 77;
  }
#endif
  using gen_test::Points;

  std::uint64_t const reference = gen_test::terrainHash([](std::size_t entry, std::uint32_t seed, Points const &points) {
    std::vector<float> fields(points.size());
    for (std::size_t i = 0; i < points.size(); ++i) {
      fields[i] = entry == 0 ? gen_test::terrainHeight(points.x[i], points.y[i], seed) : gen_test::terrainCave(points.x[i], points.y[i], points.z[i], seed);
    }
    return fields;
  });
  if (reference != gen_test::terrainGoldenHash) {
    std::printf("the hand-written formulas give %016llx and the pinned hash is %016llx\n", static_cast<unsigned long long>(reference),
                static_cast<unsigned long long>(gen_test::terrainGoldenHash));
    return 2;
  }

  std::vector<std::string> const outputs = {"height", "cave"};
  auto const program = gen::compile(gen_test::terrainGraph(), outputs);
  if (!program) {
    std::printf("the terrain graph did not compile:\n%s", program.error().text().c_str());
    return 3;
  }
  std::uint64_t const fused = gen_test::terrainHash([&program](std::size_t entry, std::uint32_t seed, Points const &points) {
    std::vector<float> fields(points.size());
    gen::Batch batch;
    batch.count = points.size();
    batch.x = points.x.data();
    batch.y = points.y.data();
    batch.z = points.z.data();
    batch.seed = seed;
    gen::evaluate(*program, entry, batch, fields);
    return fields;
  });
  std::printf("the fused evaluator gives %016llx; the pinned hash, which the formulas give, is %016llx\n", static_cast<unsigned long long>(fused),
              static_cast<unsigned long long>(gen_test::terrainGoldenHash));
  if (fused == gen_test::terrainGoldenHash) {
    std::puts("FAIL: a build that fuses gave the same hash, so the pinned hash does not notice fusing");
    return 1;
  }
  return 0;
}
