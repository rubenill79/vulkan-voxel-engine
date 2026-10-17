#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "Serialization/GlmTypes.hpp"
#include "Serialization/Type.hpp"

/** Types described for the serialization tests: one of each kind, so that a test can reach every branch. */
namespace fixtures {

enum class Mode : std::uint8_t { Fast, Slow, Off = 10 };
ENGINE_ENUM(Mode, "test.Mode", ENGINE_ENUMERATOR(Fast), ENGINE_ENUMERATOR(Slow), ENGINE_ENUMERATOR(Off))

enum class Signed : std::int32_t { Low = -5, High = 7 };
ENGINE_ENUM(Signed, "test.Signed", ENGINE_ENUMERATOR(Low), ENGINE_ENUMERATOR(High))

enum class Huge : std::uint64_t { Small = 1, Big = 0xFFFFFFFFFFFFFFF0ull };
ENGINE_ENUM(Huge, "test.Huge", ENGINE_ENUMERATOR(Small), ENGINE_ENUMERATOR(Big))

struct Stack {
  std::string item = "air";
  std::uint8_t count = 1;
};
ENGINE_TYPE(Stack, "test.Stack", 1, ENGINE_FIELD(item), ENGINE_FIELD(count))

/** A struct with a field of every kind. */
struct Everything {
  bool flag = false;
  std::int8_t i8 = 0;
  std::int16_t i16 = 0;
  std::int32_t i32 = 0;
  std::int64_t i64 = 0;
  std::uint8_t u8 = 0;
  std::uint16_t u16 = 0;
  std::uint32_t u32 = 0;
  std::uint64_t u64 = 0;
  float f32 = 0;
  double f64 = 0;
  std::string text;
  Mode mode = Mode::Slow;
  Signed signedMode = Signed::High;
  Huge huge = Huge::Small;
  Stack stack;
  std::vector<Stack> stacks;
  std::array<std::int32_t, 3> triple{};
  std::optional<Stack> maybe;
  std::map<std::string, std::int32_t> counts;
  glm::vec3 position{};
  glm::dvec3 exact{};
  glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
};
ENGINE_TYPE(Everything, "test.Everything", 1, ENGINE_FIELD(flag), ENGINE_FIELD(i8), ENGINE_FIELD(i16),
            ENGINE_FIELD(i32), ENGINE_FIELD(i64), ENGINE_FIELD(u8), ENGINE_FIELD(u16), ENGINE_FIELD(u32),
            ENGINE_FIELD(u64), ENGINE_FIELD(f32), ENGINE_FIELD(f64), ENGINE_FIELD(text), ENGINE_FIELD(mode),
            ENGINE_FIELD(signedMode), ENGINE_FIELD(huge), ENGINE_FIELD(stack), ENGINE_FIELD(stacks),
            ENGINE_FIELD(triple), ENGINE_FIELD(maybe), ENGINE_FIELD(counts), ENGINE_FIELD(position),
            ENGINE_FIELD(exact), ENGINE_FIELD(rotation))

/** A struct that contains itself (through a vector), the shape of a scene tree. */
struct Node {
  std::string name;
  std::vector<Node> children;
};
ENGINE_TYPE(Node, "test.Node", 1, ENGINE_FIELD(name), ENGINE_FIELD(children))

/** A struct with the extras of a field: a range, a unit, a tooltip, flags, former names. */
struct Light {
  float intensity = 1;
  glm::vec3 color{1, 1, 1};
  std::string label;
  std::int32_t channel = 0;
};
ENGINE_TYPE(Light, "test.Light", 3,
            ENGINE_FIELD(intensity).range(0, 100).unit("lm").tooltip("light.intensity"),
            ENGINE_FIELD(color).color(),
            ENGINE_FIELD(label).renamedFrom("name", "title"),
            ENGINE_FIELD(channel).hidden().readOnly())

/** A struct whose children carry their own versions, so a read migrates each one separately. */
struct Room {
  std::string name;
  std::vector<Light> lights;
};
ENGINE_TYPE(Room, "test.Room", 1, ENGINE_FIELD(name), ENGINE_FIELD(lights))

} // namespace fixtures
