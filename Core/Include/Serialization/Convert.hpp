#pragma once

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Reference.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

namespace serialization {

class TypeRegistry;

/** @brief The key that carries the version of a struct's data in an object: `{"$version": 2, ...}`. */
inline constexpr std::string_view versionKey = "$version";

struct ReadOptions {
  /** @brief Where to find migrations, needed to read data of an older version. Without one, old data is an error. */
  TypeRegistry const *registry = nullptr;
  /** @brief How many issues to keep (the rest are only counted), so that a hopeless file does not fill the screen. */
  std::size_t maxIssues = 20;
  /** @brief How many levels of the document to go down. */
  std::size_t maxDepth = 64;
  /**
   * @brief How much memory the sequences, maps and optionals of one read may make in all: a short text can ask for a
   * long array of big structs. Going over it is an error and the container stays empty.
   */
  std::size_t maxBytes = std::size_t{256} << 20;
  /**
   * @brief Who knows what an entity number or an asset path in the document stands for (`Reference.hpp`). Without one an
   * entity field accepts only `null`, and an asset path is read as the text it is.
   */
  ReferenceContext *references = nullptr;
};

/** @brief What reading a `Value` into an object found wrong with it. */
struct ReadReport {
  /** @brief The first `maxIssues` problems, in the order they were found (the document's order). */
  std::vector<Issue> issues;
  /** @brief How many errors and warnings there were in all, the ones not kept in `issues` included. */
  std::size_t errors = 0;
  std::size_t warnings = 0;

  /** @brief No errors (warnings, like a field that is not known, do not count). */
  bool ok() const noexcept { return errors == 0; }
  /** @brief How many problems are only counted. */
  std::size_t suppressed() const noexcept { return errors + warnings - issues.size(); }
};

struct WriteOptions {
  /** @brief Put `"$version"` in the object of every struct: needed for data that is kept and read by later versions. */
  bool versions = true;
  /** @brief How many levels to go down (a tree that contains itself too deeply is an error, not a crash). */
  std::size_t maxDepth = 64;
  /** @brief Who numbers the entities and hears of the assets (`Reference.hpp`); without one only a null entity is written. */
  ReferenceContext *references = nullptr;
};

/**
 * @brief The real that stands for a finite `float` in a `Value`: the one whose shortest text reads back as that same
 * `float` (`0.1f` is `0.1`), else the float's own value as a double. `writeObject` makes floats this way, and so does the
 * binary reader (`Binary.hpp`), so that the same data is the same `Value` whichever format it came from.
 */
double realOfFloat(float number);

/**
 * @brief Read a `Value` into an object of a described type.
 *
 * It reads *into* the object: a field that is not in the `Value` keeps what it had (so, for a freshly made object, its
 * default), which also makes reading a partial `Value` over a live object apply just the fields it names. A sequence or
 * map that is in the `Value` replaces the whole one. Anything that cannot be read is reported with its path and
 * offset, and the field keeps its value; the rest is read all the same.
 *
 * What is accepted: a bool for a bool; an integer for an integer type if it fits, or for a `float` or `double` if it is
 * held exactly; a real for a `float` (rounded to nearest, an error if it is too large) or a `double`; a string for a
 * `std::string`; a string with the name of one of the values for an enum; an array for a sequence, and for a fixed
 * array of exactly that many; `null` or a value for an optional; an object for a map and for a struct; for an entity
 * `null` or a whole non-negative number that `ReadOptions::references` turns into a handle (without it only `null` is
 * read); for an asset reference a string, or `null` for an empty path; for a blob (a `std::vector<std::uint8_t>`) bytes,
 * or a string of base64. A struct's
 * fields are looked up by name, then by their former names. Warnings: an unknown key (keys starting with `$` are the
 * format's own), and a former name that is ignored because the current name is present.
 *
 * Versions: an object with `"$version"` lower than the struct's is brought up to date by the registry's migrations,
 * step by step; a higher one is an error (it is from a newer build); without the key the data is taken as current.
 */
ReadReport readObject(TypeDesc const &type, void *object, Value const &value, ReadOptions const &options = {});

/**
 * @brief Make a `Value` of an object of a described type, or say why not.
 *
 * Fails on a `float` or `double` that is NaN or infinite, and on a value of an enum that has no name (a combination of
 * flags, say). Numbers are exact: a `float` becomes the real whose shortest text reads back as that same `float`.
 */
std::expected<Value, Issue> writeObject(TypeDesc const &type, void const *object, WriteOptions const &options = {});

template <class T> ReadReport fromValue(Value const &value, T &object, ReadOptions const &options = {}) {
  return readObject(typeOf<T>(), &object, value, options);
}

template <class T> std::expected<Value, Issue> toValue(T const &object, WriteOptions const &options = {}) {
  return writeObject(typeOf<T>(), &object, options);
}

/** @brief Parse text and read it into an object. An error of the text itself is the `unexpected` value. */
template <class T>
std::expected<ReadReport, Issue> loadJson(std::string_view text, T &object,
                                          ParseLimits const &limits = ParseLimits::untrusted(),
                                          ReadOptions const &options = {}) {
  std::expected<Value, Issue> parsed = parseJson(text, limits);
  if (!parsed) {
    return std::unexpected(std::move(parsed.error()));
  }
  return fromValue(*parsed, object, options);
}

/** @brief Make text of an object. */
template <class T>
std::expected<std::string, Issue> dumpJson(T const &object, JsonStyle const &style = {},
                                           WriteOptions const &options = {}) {
  std::expected<Value, Issue> value = toValue(object, options);
  if (!value) {
    return std::unexpected(std::move(value.error()));
  }
  return writeJson(*value, style);
}

} // namespace serialization
