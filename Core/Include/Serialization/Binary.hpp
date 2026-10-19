#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Reference.hpp"
#include "Serialization/Type.hpp"
#include "Serialization/Value.hpp"

/**
 * @brief The binary format of described data: Docs/adr/003-reflection-and-serialization.md.
 *
 * The same walker and descriptors as the text format, written compactly and exactly, for what is too big or too hot for
 * text (saves, caches, anything a program writes and reads back). The layout, all of it little-endian:
 *
 * @code
 * header   "EBIN", u16 format version (1), u16 flags (0), u64 length of the body: 16 bytes
 * body     schema, root type, value
 * schema   varint enum count, the enums by name; varint struct count, the structs by name
 *   enum     name, varint value count, then for each value: name, zigzag number
 *   struct   name, varint version, varint field count, then for each field: name, type
 * type     one tag byte, and by tag: 0 bool; 1 int, 2 uint (a byte: 1, 2, 4 or 8); 3 float (a byte: 4 or 8); 4 string;
 *          5 enum, 6 struct (a varint index into the list above); 7 sequence, 9 optional, 10 map (a type);
 *          8 fixed array (a varint count, a type); 11 entity; 12 asset; 13 blob
 * value    follows the type, with no names and no tags:
 *          bool one byte, 0 or 1; int zigzag varint; uint varint; float its bits (4 or 8 bytes); enum the zigzag
 *          varint of its number; string and asset a varint length and UTF-8; struct its fields in the schema's order;
 *          sequence a varint count and the elements; fixed array the elements; optional a byte 0 or 1 and the value;
 *          map a varint count and the entries (a string key, a value) in strictly increasing key order; entity a
 *          varint, 0 for null and the number in the document plus one; blob a varint length and the bytes
 * @endcode
 *
 * A varint is LEB128 (7 bits at a time, low first, at most 10 bytes) in its shortest form; a zigzag varint is a signed
 * number `n` as `(n << 1) ^ (n >> 63)`. A name in the schema is a varint length and UTF-8. Types are listed by name
 * (the enums, then the structs, each in byte order), so a file does not depend on the order a program visited its
 * types in. The schema is what makes a file readable without the code that wrote it, and what lets a program read a
 * file written by another version: fields are found by name, as in text.
 *
 * **One value, one spelling.** The writer produces exactly one byte string for a value, and the reader accepts only
 * that form: a varint that is not the shortest, a bool that is 2, a map out of order or with a key twice, a name list
 * out of order, a string that is not UTF-8 or has a NUL in it (a text document cannot hold one either), a float that is
 * NaN or infinite, an enum number the schema does not list, an integer too wide for its type, and any byte before or
 * after what the header says are all errors. So reading a file and writing what was read gives the same bytes, which is
 * what the tests hold it to, and a damaged file is more likely to be refused than to be read as something else (there
 * is no checksum: the container that holds a document is where one belongs).
 *
 * **Reading** decodes the bytes into a `Value` with the file's own schema (`readBinary`), and `readObject` then does
 * the rest, exactly as for text: fields are matched by name and former name, a missing one keeps its default, an unknown
 * one is a warning, `$version` selects the migrations. Text and binary therefore cannot disagree about what an old file
 * means, and a binary document can be shown as text without the code's types (`readBinary(...)->value` through
 * `writeJson`). A blob (`std::vector<std::uint8_t>`) is `Value::Bytes` on the way, never base64.
 */
namespace serialization {

inline constexpr std::string_view binaryMagic = "EBIN";
inline constexpr std::uint16_t binaryFormatVersion = 1;
inline constexpr std::size_t binaryHeaderBytes = 16;

/**
 * @brief What a document may be, so that a hostile file costs a bounded amount of time and memory.
 *
 * The numbers are proposals (like the text parser's and the virtual file system's), not measurements. A count in the
 * data never allocates by itself: elements are read one at a time, so what is allocated follows what the input holds
 * (and a run of elements that take no bytes, like empty structs, is stopped by `maxValues`).
 */
struct BinaryLimits {
  /** @brief The most bytes in the whole document. */
  std::size_t maxInputBytes = std::size_t{16} << 20;
  /** @brief The most values inside one another (a value is one of any kind; a struct, a sequence and its elements nest). */
  std::size_t maxDepth = 64;
  /** @brief The most values in all, containers and elements included (a struct is two: itself and its `$version`). */
  std::size_t maxValues = 1'000'000;
  /** @brief The most bytes of one string, name or key. Blobs are bounded by the input. */
  std::size_t maxStringBytes = std::size_t{1} << 20;
  /** @brief The most structs and enums in the schema. */
  std::size_t maxTypes = 4096;
  /** @brief The most fields of one struct, and values of one enum. */
  std::size_t maxMembers = 4096;

  /** @brief The limits of a mod's file: what the read functions use unless told otherwise. */
  static constexpr BinaryLimits untrusted() { return {}; }

  /**
   * @brief For files the game wrote itself: no limit on size or strings, and the depth stays bounded (256, which no limit
   * can raise: the reader is recursive). The values are capped at 2^28 all the same, so that a damaged count of empty
   * elements ends in an error and not in a loop of hours.
   */
  static constexpr BinaryLimits trusted() {
    return {std::numeric_limits<std::size_t>::max(), 256, std::size_t{1} << 28, std::numeric_limits<std::size_t>::max(),
            std::size_t{1} << 20, std::size_t{1} << 20};
  }
};

struct BinaryWriteOptions {
  /** @brief How many levels to go down (a tree that contains itself too deeply is an error, not a crash). */
  std::size_t maxDepth = 64;
  /** @brief Who numbers the entities and hears of the assets (`Reference.hpp`); without one only a null entity is written. */
  ReferenceContext *references = nullptr;
};

/**
 * @brief The bytes of an object of a described type, or why it cannot be written.
 *
 * Fails on a `float` or `double` that is NaN or infinite, an enum value with no name, a string that is not UTF-8 or has a
 * NUL, a map that is not in strictly increasing key order (a `std::map` with another comparison), an entity that
 * `references` cannot number, a struct nested more than `maxDepth` levels, and a schema that its own reader would refuse
 * (two different types with one name, a name that is not a valid one, a field name that is empty or starts with `$`).
 */
std::expected<std::vector<std::uint8_t>, Issue> writeBinary(TypeDesc const &type, void const *object,
                                                            BinaryWriteOptions const &options = {});

template <class T>
std::expected<std::vector<std::uint8_t>, Issue> toBinary(T const &object, BinaryWriteOptions const &options = {}) {
  return writeBinary(typeOf<T>(), &object, options);
}

/** @brief A document read without the code's types: the data as a `Value`, and what its root is. */
struct BinaryDocument {
  /** @brief The data, shaped exactly as `writeObject` shapes the same data (structs carry `"$version"`). */
  Value value;
  /** @brief The stable name of the root's struct, or empty when the root is not a struct. */
  std::string rootType;
};

/**
 * @brief Decode a document with its own schema. The first problem found is the error, with the byte offset it was found
 * at and, inside the value, the path (`$.stacks[2].count`). Every value carries the offset of its first byte, so that
 * `readObject` reports problems of the typed read at their place too: show them with `formatBinary`.
 */
std::expected<BinaryDocument, Issue> readBinary(std::span<std::uint8_t const> bytes,
                                                BinaryLimits const &limits = BinaryLimits::untrusted());

/**
 * @brief Decode a document and read it into an object (`readObject` over `readBinary`'s value). A document whose root is
 * a struct of another name than the object's is an error (the unexpected value), since that is a different file; the
 * rest of what can be wrong with the data is in the `ReadReport`, as for text.
 */
std::expected<ReadReport, Issue> loadBinaryObject(TypeDesc const &type, void *object,
                                                  std::span<std::uint8_t const> bytes,
                                                  BinaryLimits const &limits = BinaryLimits::untrusted(),
                                                  ReadOptions const &options = {});

template <class T>
std::expected<ReadReport, Issue> loadBinary(std::span<std::uint8_t const> bytes, T &object,
                                            BinaryLimits const &limits = BinaryLimits::untrusted(),
                                            ReadOptions const &options = {}) {
  return loadBinaryObject(typeOf<T>(), &object, bytes, limits, options);
}

/** @brief An issue as one line: `file: byte 420: error: $.stacks[2].count: expected an integer, found a string`. */
std::string formatBinary(Issue const &issue, std::string_view file = {});

} // namespace serialization
