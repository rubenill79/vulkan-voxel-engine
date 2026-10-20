#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @brief Reaching one place inside an object by a path, through its descriptor: Docs/adr/003-reflection-and-serialization.md.
 *
 * The editor's inspector changes one field at a time, and its undo stack keeps *an edit*: a path, the `Value` the place held
 * and the `Value` it holds now. `getValue` reads the place as a `Value` and `setValue` writes one into it, handing back what
 * was there, so that undoing an edit is another `setValue` with the old one. The same two calls are the script bridge's way
 * to a field.
 *
 * A path is the one the problems of a read are reported with (`Issue::path`): `$` for the whole object, then `.name` for a
 * field of a struct or an entry of a map, `["any name"]` for a name that is not a plain identifier (inside the quotes `\"`
 * and `\\` are the only escapes), and `[3]` for an element of a sequence or of a fixed array. An optional that holds a value
 * is not a step of its own: `$.maybe.item` goes through it, and `$.maybe` is the optional itself (an empty one is `null`).
 * Only what exists can be addressed: an entry of a map that is not there, an element past the end of a sequence and a field
 * under a former name are errors, and so is a step into a number, a string or a blob. To add or remove an entry or an
 * element, set the whole map or sequence (the old one is what undo keeps). Names with a control character in them have no
 * spelling as text; `Path` addresses them.
 */
namespace serialization {

/** @brief One step of a path: a name (a struct's field, a map's key) or an index (a sequence's element). */
struct PathStep {
  bool isIndex = false;
  std::size_t index = 0;
  std::string key;

  static PathStep name(std::string key) {
    PathStep step;
    step.key = std::move(key);
    return step;
  }
  static PathStep at(std::size_t index) {
    PathStep step;
    step.isIndex = true;
    step.index = index;
    return step;
  }

  friend bool operator==(PathStep const &, PathStep const &) = default;
};

/** @brief The steps after the `$`; empty is the whole object. */
using Path = std::vector<PathStep>;

/** @brief The most steps a path may have (the default depth limit of a read). */
inline constexpr std::size_t maxPathSteps = 64;

/**
 * @brief Read the text of a path. The error is an `Issue` whose `offset` is the byte of the text where it went wrong.
 * (`appendPathKey` shortens names of more than 40 bytes for messages: such a text does not name that key.)
 */
std::expected<Path, Issue> parsePath(std::string_view text);

/**
 * @brief The text of a path, the way an `Issue` writes it (`appendPathKey`, `appendPathIndex`). Reading it back with
 * `parsePath` gives the same path, except for a name over 40 bytes (shortened with `...`) or with a control character or a
 * byte that is not UTF-8 in it (shown as `?`): such a path is addressed as a `Path` and not as text.
 */
std::string formatPath(Path const &path);

/**
 * @brief The value at `path` inside the object, as a `Value`; the error says which step led nowhere, or what could not be
 * written (a NaN). Paths in the error are whole, from `$`.
 */
std::expected<Value, Issue> getValue(TypeDesc const &type, void const *object, Path const &path,
                                     WriteOptions const &options = {});
std::expected<Value, Issue> getValue(TypeDesc const &type, void const *object, std::string_view path,
                                     WriteOptions const &options = {});

/** @brief What `setValue` did. */
struct SetResult {
  /**
   * @brief What the place held before, written the way `getValue` does: setting it back undoes the edit. Empty (`null`)
   * when the place could not be reached or its old value could not be written.
   */
  Value previous;
  /** @brief Whether the object was changed. When false it is as it was, whatever the report says. */
  bool applied = false;
  /** @brief What was wrong, with whole paths from `$`: the path's own problem, or the problems of reading the value. */
  ReadReport report;
};

/**
 * @brief Read `value` into the place at `path`, as `readObject` does (a struct takes just the fields the `Value` names, a
 * sequence or map is replaced whole), and say what was there.
 *
 * All or nothing: if the place cannot be reached, or the `Value` has any error, nothing is changed (what the read had
 * already written is put back from the old value, so `options.references` must read what it wrote). Warnings, such as a
 * field the struct does not have, leave it applied. `options` is the read's: its `references` also write the old value.
 */
SetResult setValue(TypeDesc const &type, void *object, Path const &path, Value const &value,
                   ReadOptions const &options = {});
SetResult setValue(TypeDesc const &type, void *object, std::string_view path, Value const &value,
                   ReadOptions const &options = {});

template <class T>
std::expected<Value, Issue> getValue(T const &object, std::string_view path, WriteOptions const &options = {}) {
  return getValue(typeOf<T>(), &object, path, options);
}

template <class T>
SetResult setValue(T &object, std::string_view path, Value const &value, ReadOptions const &options = {}) {
  return setValue(typeOf<T>(), &object, path, value, options);
}

} // namespace serialization
