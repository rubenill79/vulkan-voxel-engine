#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

#include "Serialization/Access.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @file
 * What an inspector shows, decided once (Docs/adr/013-inspector-and-undo.md, section D). `walk` goes through a value by its
 * descriptor and tells a `Visitor` what to show, in order: a row for each leaf, and a group for each struct, sequence, fixed array,
 * map and optional, with the notes the field's descriptor carries (range, unit, tooltip key, read-only, colour). It knows nothing of
 * ImGui: the drawing is one visitor (`editor::Inspector`) and the text of a golden test is another (`dumpRows`). A visitor never
 * writes to the object: a widget that changes a value hands `Document::set` a path and a `Value`.
 */
namespace edit {

/** @brief The widget a row asks for. */
enum class Widget : std::uint8_t {
  Bool,
  Integer,
  Unsigned,
  Real,
  Text,
  Choice,   ///< An enum: one of its names.
  Vector,   ///< A fixed array of 2 to 4 numbers.
  Color,    ///< A vector of 3 or 4 floats whose field says `color()`.
  Entity,
  Asset,    ///< A virtual path.
  Blob,
  Struct,   ///< A group.
  Sequence, ///< A group, with a length that can change.
  Array,    ///< A group of a fixed length.
  Map,      ///< A group of entries by name.
  Optional, ///< A group that has its content or not.
};

std::string_view widgetName(Widget widget) noexcept;

/** @brief One thing to show. The pointers are valid only during the call that is given the row. */
struct Row {
  /** @brief The place, from `$`: what an edit of this row names. */
  serialization::Path const *path = nullptr;
  /** @brief The field's name, `[3]` for an element, the key of a map's entry, empty for the root. */
  std::string_view label;
  Widget widget = Widget::Bool;
  serialization::TypeDesc const *type = nullptr;
  /** @brief The place in memory (the optional itself for an `Optional`, not what it holds). */
  void const *data = nullptr;
  /** @brief The field (or a field above it) is `readOnly`. */
  bool readOnly = false;
  bool hasRange = false;
  double rangeMin = 0;
  double rangeMax = 0;
  std::string_view unit;
  /** @brief A key for the localized help, not the text. */
  std::string_view tooltipKey;
  /** @brief Sequence, Array, Map: how many entries; Vector and Color: how many components. */
  std::size_t count = 0;
  /** @brief Optional: whether it holds a value. */
  bool present = true;
  /** @brief 0 for the root. */
  std::size_t depth = 0;
};

inline constexpr std::size_t defaultWindowRows = 100;

class Visitor {
public:
  virtual ~Visitor() = default;
  /** @brief A row with no rows inside it. */
  virtual void leaf(Row const &row) = 0;
  /** @brief A group begins. Return whether to show what is inside (a tree node that is closed shows nothing, and its contents are not walked). `endGroup` is called only if this returned true. */
  virtual bool beginGroup(Row const &row) = 0;
  virtual void endGroup(Row const &row) = 0;
  /**
   * @brief For a sequence, array or map of `count` entries: the range `[first, last)` to show. The default is the first `defaultWindowRows`:
   * a sequence of a million elements is not walked whole.
   */
  virtual std::pair<std::size_t, std::size_t> window(Row const &, std::size_t count) { return {0, std::min(count, defaultWindowRows)}; }
  /** @brief After the entries of a group that showed `[first, last)` of `row.count` (fewer than all of them). */
  virtual void truncated(Row const &, std::size_t /*first*/, std::size_t /*last*/) {}
};

struct WalkOptions {
  /** @brief How many levels to go down (a type may contain itself; the data is finite, but a hostile one need not be shallow). */
  std::size_t maxDepth = 32;
};

/** @brief Visit `object` (of type `type`) and what is in it. The root is a row with an empty label, `depth` 0 and the path `$`. */
void walk(serialization::TypeDesc const &type, void const *object, Visitor &visitor, WalkOptions const &options = {});

/** @name Reading a leaf's value (what a visitor shows) @{ */
std::int64_t readInteger(serialization::TypeDesc const &type, void const *data) noexcept;
std::uint64_t readUnsigned(serialization::TypeDesc const &type, void const *data) noexcept;
double readReal(serialization::TypeDesc const &type, void const *data) noexcept;
/** @brief The name of an enum's value, or empty when it has none. */
std::string_view enumName(serialization::TypeDesc const &type, void const *data) noexcept;
/** @brief The component `index` of a Vector or Color row (an element of a fixed array of numbers) as a double. */
double readComponent(serialization::TypeDesc const &arrayType, void const *data, std::size_t index) noexcept;
/** @brief The 64 bits of an `Entity` row (`serialization::isNullEntity` tests them). */
std::uint64_t readEntityBits(void const *data) noexcept;
/** @} */

/**
 * @brief The `Value` that a new entry of this type starts as, for an inspector that adds an element to a sequence or an entry to a map by setting the
 * whole container: what reading it into a fresh object gives its defaults. `{}` for a struct (a field the document lacks keeps the struct's own
 * default), `0`, `0.0`, `false`, `""`, the first enumerator's name, an empty sequence, map or blob, `null` for an optional, an entity and an asset,
 * and an array of such for a fixed array.
 */
serialization::Value defaultValue(serialization::TypeDesc const &type);

/**
 * @brief The rows a walk gives, as text, one line each: the indent, the label (or `$`), the widget, the value or the length, and the notes.
 * What the tests compare and what a person can read in a log.
 */
std::string dumpRows(serialization::TypeDesc const &type, void const *object, WalkOptions const &options = {});

template <class T> std::string dumpRows(T const &object, WalkOptions const &options = {}) {
  return dumpRows(serialization::typeOf<T>(), &object, options);
}

} // namespace edit
