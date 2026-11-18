#include "Gen/Evaluate.hpp"

#include <algorithm>
#include <cstring>

#include "Assert/Assert.hpp"

namespace gen {

namespace {

/** The array of the point's coordinate that an op with an `axis` reads. */
double const *axisArray(Batch const &batch, PointAxis axis) noexcept {
  switch (axis) {
  case PointAxis::X:
    return batch.x;
  case PointAxis::Y:
    return batch.y;
  case PointAxis::Z:
    return batch.z;
  case PointAxis::None:
    break;
  }
  return nullptr;
}

} // namespace

void evaluate(Program const &program, std::size_t entryIndex, Batch const &batch, std::span<float> out, memory::Arena &arena) noexcept {
  ENGINE_ASSERT(entryIndex < program.entries.size(), "the entry is not one of the program's");
  ENGINE_ASSERT(out.size() == batch.count, "the output has a place for each point of the batch, and no more");
  if (batch.count == 0 || entryIndex >= program.entries.size() || out.size() != batch.count) {
    return;
  }
  ENGINE_ASSERT(batch.x != nullptr && batch.y != nullptr && batch.z != nullptr, "the batch has all three coordinates");
  Entry const &entry = program.entries[entryIndex];
  std::size_t const steps = entry.steps.size();
  if (steps == 0) {
    return;
  }

  // One register for each step, each an array of one value for each point of a tile, from the scratch arena and given back when the scope ends. The
  // batch is worked through a tile at a time, so that the registers of a step stay in the first cache however many points there are. A coordinate of
  // the point is not copied: its register is the batch's own array.
  memory::ScratchScope const scope(arena);
  std::size_t const tile = std::min(batch.count, tilePoints);
  auto *const registers = static_cast<void **>(arena.allocate(steps * sizeof(void *), alignof(void *)));
  std::span<OpInfo const> const table = ops();
  for (std::size_t s = 0; s < steps; ++s) {
    OpInfo const &op = table[entry.steps[s].op];
    if (op.axis == PointAxis::None) {
      registers[s] = arena.allocate(tile * (op.result == ValueType::F64 ? sizeof(double) : sizeof(float)), 32);
    }
  }

  for (std::size_t offset = 0; offset < batch.count; offset += tilePoints) {
    Batch const part{std::min(tilePoints, batch.count - offset), batch.x + offset, batch.y + offset, batch.z + offset, batch.seed};
    for (std::size_t s = 0; s < steps; ++s) {
      OpInfo const &op = table[entry.steps[s].op];
      if (op.axis != PointAxis::None) {
        // Only ever read: an op's inputs are `const` to it.
        registers[s] = const_cast<double *>(axisArray(part, op.axis));
      }
    }
    EvalContext const context{part, registers};
    for (std::size_t s = 0; s < steps; ++s) {
      OpInfo const &op = table[entry.steps[s].op];
      if (op.axis == PointAxis::None) {
        op.evaluate(context, entry.steps[s], static_cast<std::uint32_t>(s));
      }
    }
    // `compile` makes only entries that end in a field.
    std::memcpy(out.data() + offset, registers[steps - 1], part.count * sizeof(float));
  }
}

} // namespace gen
