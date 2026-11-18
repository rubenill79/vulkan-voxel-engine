#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

/**
 * @file
 * The op table of the generation graph (Docs/adr/014-generation-graph.md, sections A and D): the one place that says, for each operation, what it
 * takes, what it gives, which parameters it has with a default and a range, what it costs and how it runs. The validator, the compiler and the
 * evaluator all read it, so they cannot disagree about an op.
 *
 * Every op is deterministic code (Docs/adr/002-determinism.md): exact IEEE operations and the `math::` functions only, none of the C library's
 * `pow`, `exp`, `sin` and the rest, and no fused multiply-add (there is deliberately no multiply-add op: the order of association is the graph's own).
 */
namespace gen {

/** @brief What a node gives: a position or a value of the domain (`F64`: coordinates are never a `float`), or a field (`F32`). */
enum class ValueType : std::uint8_t { F64, F32 };

/** @brief `"F64"` or `"F32"`. */
std::string_view typeName(ValueType type) noexcept;

/** @brief An input of an op. */
struct PortInfo {
  std::string_view name;
  ValueType type;
};

/** @brief A parameter of an op. A `float` parameter is the document's `double` rounded to `float`, once, when the op runs. */
struct ParamInfo {
  std::string_view name;
  /** What it is when the node leaves it out (ignored when `required`). */
  double defaultValue;
  /** A node that leaves out a required parameter is refused. */
  bool required;
  /** The range of values a file may give, both ends included. Bounded on purpose: a parameter of 1e300 is a mistake or an attack. */
  double min;
  double max;
  /** The value must be a whole number (an octave count, a seed offset). */
  bool integer;
};

/** @brief At most this many inputs and parameters to an op. */
inline constexpr std::size_t maxPorts = 3;
inline constexpr std::size_t maxParams = 4;

/** @brief One operation of a compiled program: which op, which registers it reads, and its parameters in the op's order with defaults applied. */
struct Step {
  /** Index into `ops()`. */
  std::uint32_t op = 0;
  /** The register (the index of the step that made it, in the same entry) of each port, in the op's order. */
  std::array<std::uint32_t, maxPorts> inputs{};
  std::array<double, maxParams> params{};
};

struct EvalContext;

/** @brief Runs one step over every lane of the batch: reads its inputs' registers and fills register `result`. */
using EvalFn = void (*)(EvalContext const &context, Step const &step, std::uint32_t result) noexcept;

/** @brief Which coordinate of the sample point an op gives, if it only reads one: such an op has no loop, its register is the batch's own array. */
enum class PointAxis : std::uint8_t { None, X, Y, Z };

/** @brief An operation. */
struct OpInfo {
  std::string_view name;
  ValueType result;
  std::span<PortInfo const> ports;
  std::span<ParamInfo const> params;
  /** The cost of one sample, in units of about a nanosecond of one core: `cost`, plus `octaveCost` for each octave of an op that has them. */
  std::uint32_t cost;
  std::uint32_t octaveCost;
  /** How the op runs; null exactly for the ops that give a coordinate of the point (`axis`), which the evaluator reads in place and copies nowhere. */
  EvalFn evaluate;
  PointAxis axis = PointAxis::None;
};

/** @brief Every op, in a fixed order (the order of the golden text). */
std::span<OpInfo const> ops() noexcept;

/** @brief The op of this name, or null. */
OpInfo const *findOp(std::string_view name) noexcept;

/** @brief The index of `op` in `ops()`. */
std::uint32_t indexOf(OpInfo const &op) noexcept;

/** @brief The cost of one sample of `op` with these parameters (in the op's own order), in the table's units. */
std::uint64_t costOf(OpInfo const &op, std::array<double, maxParams> const &params) noexcept;

/** @brief The table as text, one line for each op: what a test pins and what a person reads to know what to write. */
std::string describeOps();

} // namespace gen
