#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "Gen/Program.hpp"
#include "Memory/Arena.hpp"

/**
 * @file
 * Running a compiled graph (Docs/adr/014-generation-graph.md, section B): over a **batch** of sample points, one tight loop for each op, the
 * registers taken from a scratch arena so that evaluating allocates nothing from the heap.
 *
 * **Each lane is a pure function of its own point and the seed.** The size of the batch, the order of its lanes and the lanes beside one lane cannot
 * change a result: the tests evaluate the same points in batches of 1, 7, 64 and 1,000 and in a shuffled order and compare bits. Only exact
 * operations and the `math::` functions are used (Docs/adr/002-determinism.md), and no register is ever reduced across lanes.
 */
namespace gen {

/** @brief How many points `evaluate` works on at a time: a batch of any size is run through in tiles of this many, so that the registers stay in the first cache. */
inline constexpr std::size_t tilePoints = 256;

/** @brief Where to evaluate: `count` points, the same number in each of the three arrays (`z` is read only by the ops that use it), and the world's seed. */
struct Batch {
  std::size_t count = 0;
  double const *x = nullptr;
  double const *y = nullptr;
  double const *z = nullptr;
  /** The world's seed; a noise op adds its own `seed` parameter to it (wrapping, as `seed + 17u` does in the hand-written generator). */
  std::uint32_t seed = 0;
};

/**
 * @brief What an op sees while it runs: the batch and the registers of the entry being evaluated. For the ops of the table only.
 *
 * A register is an array of `count` values, `double` or `float` as its op's result says; register `r` is the result of step `r`.
 */
struct EvalContext {
  Batch const &batch;
  void *const *registers;

  std::size_t count() const noexcept { return batch.count; }
  double *f64(std::uint32_t reg) const noexcept { return static_cast<double *>(registers[reg]); }
  float *f32(std::uint32_t reg) const noexcept { return static_cast<float *>(registers[reg]); }
};

/**
 * @brief Evaluate one entry of `program` over `batch` and write its `count` results to `out`.
 *
 * `out` has `batch.count` floats (`ENGINE_ASSERT`), `entry` is an index into `program.entries` and the three arrays of the batch are not null. A
 * batch of zero points does nothing. The registers are taken from `arena` inside a `memory::ScratchScope` and given back before this returns: at
 * most `steps * min(count, tilePoints) * 8` bytes, plus padding, whatever the size of the batch. Not thread-safe for one arena; any number of threads may evaluate the same program, each with its own.
 */
void evaluate(Program const &program, std::size_t entry, Batch const &batch, std::span<float> out, memory::Arena &arena = memory::threadScratch()) noexcept;

} // namespace gen
