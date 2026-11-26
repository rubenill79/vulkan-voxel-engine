#include "Gen/Ops.hpp"

#include <bit>
#include <cmath>
#include <format>

#include "Gen/Evaluate.hpp"
#include "Math/Exact.hpp"
#include "Math/Noise.hpp"
#include "Math/Scalar.hpp"

namespace gen {

namespace {

// How far a parameter may go: a domain value (a scale or an offset of a position) and a field value. Far inside what a double and a float hold, so
// that no arithmetic on a parameter that passes can overflow by itself.
constexpr double domainLimit = 1.0e15;
constexpr double fieldLimit = 1.0e30;
constexpr double seedLimit = 4294967295.0;

constexpr PortInfo inF64[] = {{"in", ValueType::F64}};
constexpr PortInfo abF64[] = {{"a", ValueType::F64}, {"b", ValueType::F64}};
constexpr PortInfo xyF64[] = {{"x", ValueType::F64}, {"y", ValueType::F64}};
constexpr PortInfo xyzF64[] = {{"x", ValueType::F64}, {"y", ValueType::F64}, {"z", ValueType::F64}};
constexpr PortInfo inF32[] = {{"in", ValueType::F32}};
constexpr PortInfo abF32[] = {{"a", ValueType::F32}, {"b", ValueType::F32}};
constexpr PortInfo abtF32[] = {{"a", ValueType::F32}, {"b", ValueType::F32}, {"t", ValueType::F32}};

constexpr ParamInfo byParam[] = {{"by", 0.0, true, -domainLimit, domainLimit, false}};
constexpr ParamInfo seedParam[] = {{"seed", 0.0, false, 0.0, seedLimit, true}};
constexpr ParamInfo octavesSeedParams[] = {{"octaves", 4.0, false, 1.0, 16.0, true}, {"seed", 0.0, false, 0.0, seedLimit, true}};
constexpr ParamInfo valueParam[] = {{"value", 0.0, true, -fieldLimit, fieldLimit, false}};
constexpr ParamInfo clampParams[] = {{"lo", 0.0, true, -fieldLimit, fieldLimit, false}, {"hi", 1.0, true, -fieldLimit, fieldLimit, false}};
constexpr ParamInfo edgeParams[] = {{"edge0", 0.0, true, -fieldLimit, fieldLimit, false}, {"edge1", 1.0, true, -fieldLimit, fieldLimit, false}};

constexpr std::span<PortInfo const> none() { return {}; }
constexpr std::span<ParamInfo const> noParams() { return {}; }

std::uint32_t seedOf(EvalContext const &context, double offset) noexcept {
  // The parameter is a whole number from 0 to 2^32 - 1 (checked by `compile`), so the conversions are exact; the sum wraps like `seed + 17u`.
  return context.batch.seed + static_cast<std::uint32_t>(static_cast<std::uint64_t>(offset));
}

// --- arithmetic on the domain ---

void f64Scale(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const in = c.f64(s.inputs[0]);
  double *const out = c.f64(r);
  double const by = s.params[0];
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = in[i] * by;
  }
}
void f64Offset(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const in = c.f64(s.inputs[0]);
  double *const out = c.f64(r);
  double const by = s.params[0];
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = in[i] + by;
  }
}
void f64Add(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const a = c.f64(s.inputs[0]);
  double const *const b = c.f64(s.inputs[1]);
  double *const out = c.f64(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = a[i] + b[i];
  }
}
void f64Mul(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const a = c.f64(s.inputs[0]);
  double const *const b = c.f64(s.inputs[1]);
  double *const out = c.f64(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = a[i] * b[i];
  }
}
void f64ToF32(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const in = c.f64(s.inputs[0]);
  float *const out = c.f32(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = static_cast<float>(in[i]);
  }
}

// --- noise: a position in `double`, a field in `float` ---
//
// `flatten` puts everything these call into their loop. Without it clang left `math::noise::gradient` (and the lambda inside it) as calls in this file,
// which cost 8 ns of the 26 a 3D point took, against 17 in a plain loop that inlined them (measured, Release); the arithmetic is the same either way.

[[gnu::flatten]] void noiseGradient2(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  float *const out = c.f32(r);
  std::uint32_t const seed = seedOf(c, s.params[0]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::noise::gradient(x[i], y[i], seed);
  }
}
[[gnu::flatten]] void noiseGradient3(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  double const *const z = c.f64(s.inputs[2]);
  float *const out = c.f32(r);
  std::uint32_t const seed = seedOf(c, s.params[0]);
  // A column of a voxel world is a run of lanes with the same (x, y) and a different z: the part of the noise that comes from (x, y) is made once for the run
  // (`gradient3Plane`) and not once for each lane, which is what a loop over one column in hand-written code does by hoisting it. The same bits `gradient`
  // gives (it is defined as the two parts), and the test is on the bits of x and y, so a -0.0 or a NaN is a place of its own.
  math::noise::Gradient3Plane plane;
  std::uint64_t planeX = 0;
  std::uint64_t planeY = 0;
  bool havePlane = false;
  for (std::size_t i = 0; i < c.count(); ++i) {
    std::uint64_t const xBits = std::bit_cast<std::uint64_t>(x[i]);
    std::uint64_t const yBits = std::bit_cast<std::uint64_t>(y[i]);
    if (!havePlane || xBits != planeX || yBits != planeY) {
      plane = math::noise::gradient3Plane(x[i], y[i], seed);
      planeX = xBits;
      planeY = yBits;
      havePlane = true;
    }
    out[i] = math::noise::gradient3At(plane, z[i]);
  }
}
[[gnu::flatten]] void noiseFractal2(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  float *const out = c.f32(r);
  int const octaves = static_cast<int>(s.params[0]);
  std::uint32_t const seed = seedOf(c, s.params[1]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::noise::fractal(x[i], y[i], octaves, seed);
  }
}
[[gnu::flatten]] void noiseRidged2(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  float *const out = c.f32(r);
  int const octaves = static_cast<int>(s.params[0]);
  std::uint32_t const seed = seedOf(c, s.params[1]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::noise::ridged(x[i], y[i], octaves, seed);
  }
}
// The 3D forms (ADR 015: a planet is sampled at the 3D point of its surface, which has no seam and no pole). One loop of whole octave sums, since the octaves of a
// point share nothing with the next lane's.
[[gnu::flatten]] void noiseFractal3(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  double const *const z = c.f64(s.inputs[2]);
  float *const out = c.f32(r);
  int const octaves = static_cast<int>(s.params[0]);
  std::uint32_t const seed = seedOf(c, s.params[1]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::noise::fractal(x[i], y[i], z[i], octaves, seed);
  }
}
[[gnu::flatten]] void noiseRidged3(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  double const *const x = c.f64(s.inputs[0]);
  double const *const y = c.f64(s.inputs[1]);
  double const *const z = c.f64(s.inputs[2]);
  float *const out = c.f32(r);
  int const octaves = static_cast<int>(s.params[0]);
  std::uint32_t const seed = seedOf(c, s.params[1]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::noise::ridged(x[i], y[i], z[i], octaves, seed);
  }
}

// --- arithmetic on fields ---

template <typename Function> void unary32(EvalContext const &c, Step const &s, std::uint32_t r, Function function) noexcept {
  float const *const in = c.f32(s.inputs[0]);
  float *const out = c.f32(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = function(in[i]);
  }
}
template <typename Function> void binary32(EvalContext const &c, Step const &s, std::uint32_t r, Function function) noexcept {
  float const *const a = c.f32(s.inputs[0]);
  float const *const b = c.f32(s.inputs[1]);
  float *const out = c.f32(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = function(a[i], b[i]);
  }
}

void f32Const(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  float *const out = c.f32(r);
  float const value = static_cast<float>(s.params[0]);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = value;
  }
}
void f32Add(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return a + b; });
}
void f32Sub(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return a - b; });
}
void f32Mul(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return a * b; });
}
void f32Div(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return a / b; });
}
void f32Min(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return (math::min)(a, b); });
}
void f32Max(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return (math::max)(a, b); });
}
void f32Pow(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  binary32(c, s, r, [](float a, float b) noexcept { return math::pow(a, b); });
}
void f32Abs(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  unary32(c, s, r, [](float v) noexcept { return std::fabs(v); });
}
void f32Neg(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  unary32(c, s, r, [](float v) noexcept { return -v; });
}
void f32Exp(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  unary32(c, s, r, [](float v) noexcept { return math::exp(v); });
}
void f32Log(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  unary32(c, s, r, [](float v) noexcept { return math::log(v); });
}
void f32Clamp(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  float const lo = static_cast<float>(s.params[0]);
  float const hi = static_cast<float>(s.params[1]);
  unary32(c, s, r, [lo, hi](float v) noexcept { return math::clamp(v, lo, hi); });
}
void f32Smoothstep(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  float const edge0 = static_cast<float>(s.params[0]);
  float const edge1 = static_cast<float>(s.params[1]);
  unary32(c, s, r, [edge0, edge1](float v) noexcept { return math::smoothstep(edge0, edge1, v); });
}
void f32Smootherstep(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  unary32(c, s, r, [](float v) noexcept { return math::smootherStep(v); });
}
void f32Mix(EvalContext const &c, Step const &s, std::uint32_t r) noexcept {
  float const *const a = c.f32(s.inputs[0]);
  float const *const b = c.f32(s.inputs[1]);
  float const *const t = c.f32(s.inputs[2]);
  float *const out = c.f32(r);
  for (std::size_t i = 0; i < c.count(); ++i) {
    out[i] = math::mix(a[i], b[i], t[i]);
  }
}

// The table. The order is the order of the golden text (`describeOps`); a new op goes at the end of its family.
constexpr OpInfo table[] = {
    // The point's coordinates have no loop: the evaluator makes their register the batch's own array (`PointAxis`).
    {"position.x", ValueType::F64, none(), noParams(), 1, 0, nullptr, PointAxis::X},
    {"position.y", ValueType::F64, none(), noParams(), 1, 0, nullptr, PointAxis::Y},
    {"position.z", ValueType::F64, none(), noParams(), 1, 0, nullptr, PointAxis::Z},
    {"f64.scale", ValueType::F64, inF64, byParam, 1, 0, &f64Scale},
    {"f64.offset", ValueType::F64, inF64, byParam, 1, 0, &f64Offset},
    {"f64.add", ValueType::F64, abF64, noParams(), 1, 0, &f64Add},
    {"f64.mul", ValueType::F64, abF64, noParams(), 1, 0, &f64Mul},
    {"f64.to_f32", ValueType::F32, inF64, noParams(), 1, 0, &f64ToF32},
    {"noise.gradient2", ValueType::F32, xyF64, seedParam, 20, 0, &noiseGradient2},
    {"noise.gradient3", ValueType::F32, xyzF64, seedParam, 40, 0, &noiseGradient3},
    {"noise.fractal2", ValueType::F32, xyF64, octavesSeedParams, 2, 22, &noiseFractal2},
    {"noise.ridged2", ValueType::F32, xyF64, octavesSeedParams, 2, 24, &noiseRidged2},
    {"noise.fractal3", ValueType::F32, xyzF64, octavesSeedParams, 2, 44, &noiseFractal3},
    {"noise.ridged3", ValueType::F32, xyzF64, octavesSeedParams, 2, 48, &noiseRidged3},
    {"f32.const", ValueType::F32, none(), valueParam, 1, 0, &f32Const},
    {"f32.add", ValueType::F32, abF32, noParams(), 1, 0, &f32Add},
    {"f32.sub", ValueType::F32, abF32, noParams(), 1, 0, &f32Sub},
    {"f32.mul", ValueType::F32, abF32, noParams(), 1, 0, &f32Mul},
    {"f32.div", ValueType::F32, abF32, noParams(), 4, 0, &f32Div},
    {"f32.min", ValueType::F32, abF32, noParams(), 1, 0, &f32Min},
    {"f32.max", ValueType::F32, abF32, noParams(), 1, 0, &f32Max},
    {"f32.abs", ValueType::F32, inF32, noParams(), 1, 0, &f32Abs},
    {"f32.neg", ValueType::F32, inF32, noParams(), 1, 0, &f32Neg},
    {"f32.clamp", ValueType::F32, inF32, clampParams, 2, 0, &f32Clamp},
    {"f32.mix", ValueType::F32, abtF32, noParams(), 3, 0, &f32Mix},
    {"f32.smoothstep", ValueType::F32, inF32, edgeParams, 6, 0, &f32Smoothstep},
    {"f32.smootherstep", ValueType::F32, inF32, noParams(), 5, 0, &f32Smootherstep},
    {"f32.pow", ValueType::F32, abF32, noParams(), 60, 0, &f32Pow},
    {"f32.exp", ValueType::F32, inF32, noParams(), 40, 0, &f32Exp},
    {"f32.log", ValueType::F32, inF32, noParams(), 40, 0, &f32Log},
};

} // namespace

std::string_view typeName(ValueType type) noexcept { return type == ValueType::F64 ? "F64" : "F32"; }

std::span<OpInfo const> ops() noexcept { return table; }

OpInfo const *findOp(std::string_view name) noexcept {
  for (OpInfo const &op : table) {
    if (op.name == name) {
      return &op;
    }
  }
  return nullptr;
}

std::uint32_t indexOf(OpInfo const &op) noexcept { return static_cast<std::uint32_t>(&op - table); }

std::uint64_t costOf(OpInfo const &op, std::array<double, maxParams> const &params) noexcept {
  std::uint64_t cost = op.cost;
  if (op.octaveCost != 0) {
    for (std::size_t i = 0; i < op.params.size(); ++i) {
      if (op.params[i].name == "octaves") {
        cost += static_cast<std::uint64_t>(op.octaveCost) * static_cast<std::uint64_t>(params[i]);
      }
    }
  }
  return cost;
}

std::string describeOps() {
  std::string text;
  for (OpInfo const &op : table) {
    text += std::format("{} -> {} (", op.name, typeName(op.result));
    for (std::size_t i = 0; i < op.ports.size(); ++i) {
      text += std::format("{}{}: {}", i == 0 ? "" : ", ", op.ports[i].name, typeName(op.ports[i].type));
    }
    text += ") {";
    for (std::size_t i = 0; i < op.params.size(); ++i) {
      ParamInfo const &param = op.params[i];
      text += std::format("{}{}", i == 0 ? "" : ", ", param.name);
      if (param.required) {
        text += " required";
      } else {
        text += std::format(" = {}", param.defaultValue);
      }
      text += std::format(" in [{}, {}]{}", param.min, param.max, param.integer ? " whole" : "");
    }
    text += std::format("}} cost {}", op.cost);
    if (op.octaveCost != 0) {
      text += std::format(" + {} for each octave", op.octaveCost);
    }
    text += '\n';
  }
  return text;
}

} // namespace gen
