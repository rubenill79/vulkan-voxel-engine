#pragma once

// What the tests of the binary format share: a way to build documents by hand (an oracle that shares no code with the
// writer), helpers over the library, and a few types of their own.

#include <bit>
#include <cstdint>
#include <expected>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "ECS/Entity.hpp"
#include "Serialization/Binary.hpp"
#include "Support/SerializationFixtures.hpp"

namespace binaryfixtures {

using namespace serialization;
using fixtures::Mode;

using Bytes = std::vector<std::uint8_t>;

// ---- Building documents by hand ------------------------------------------------------------------------------------

inline constexpr unsigned tBool = 0, tInt = 1, tUInt = 2, tFloat = 3, tString = 4, tEnum = 5, tStruct = 6,
                          tSequence = 7, tFixedArray = 8, tOptional = 9, tMap = 10, tEntity = 11, tAsset = 12,
                          tBlob = 13;

struct Raw {
  Bytes bytes;

  Raw &u8(unsigned value) {
    bytes.push_back(static_cast<std::uint8_t>(value));
    return *this;
  }
  Raw &varint(std::uint64_t value) {
    while (value >= 0x80) {
      bytes.push_back(static_cast<std::uint8_t>(value | 0x80));
      value >>= 7;
    }
    bytes.push_back(static_cast<std::uint8_t>(value));
    return *this;
  }
  Raw &zigzag(std::int64_t value) {
    return varint((static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63));
  }
  Raw &text(std::string_view value) {
    varint(value.size());
    bytes.insert(bytes.end(), value.begin(), value.end());
    return *this;
  }
  Raw &list(std::initializer_list<unsigned> values) {
    for (unsigned value : values) {
      u8(value);
    }
    return *this;
  }
  Raw &repeat(unsigned value, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
      u8(value);
    }
    return *this;
  }
  Raw &add(Raw const &other) {
    bytes.insert(bytes.end(), other.bytes.begin(), other.bytes.end());
    return *this;
  }
};

/** The header around a body, with the length the header must have. */
inline Bytes documentOf(Raw const &body, unsigned version = 1, unsigned flags = 0) {
  Raw header;
  header.list({'E', 'B', 'I', 'N', version & 0xFF, version >> 8, flags & 0xFF, flags >> 8});
  std::uint64_t const length = body.bytes.size();
  for (unsigned i = 0; i < 8; ++i) {
    header.u8(static_cast<unsigned>((length >> (8 * i)) & 0xFF));
  }
  header.add(body);
  return header.bytes;
}

/** Make the header agree with the bytes there are (to get a damaged body past the length check). */
inline Bytes withLength(Bytes document) {
  std::uint64_t const length = document.size() - binaryHeaderBytes;
  for (unsigned i = 0; i < 8; ++i) {
    document[8 + i] = static_cast<std::uint8_t>(length >> (8 * i));
  }
  return document;
}

inline Raw noTypes() { return Raw().varint(0).varint(0); }

inline Raw typeOfTag(unsigned tag) { return Raw().u8(tag); }
inline Raw typeOfTag(unsigned tag, unsigned width) { return Raw().u8(tag).u8(width); }
inline Raw typeOfTag(unsigned tag, Raw const &element) { return Raw().u8(tag).add(element); }

/** A document with no types: a root type and a value. */
inline Bytes simple(Raw const &root, Raw const &value) {
  Raw body = noTypes();
  body.add(root).add(value);
  return documentOf(body);
}

struct FieldSpec {
  std::string name;
  Raw type;
};

/** The schema of one struct (and no enums), then the root (that struct) and the value. */
inline Bytes oneStruct(std::string_view name, std::uint64_t version, std::vector<FieldSpec> const &fields,
                       Raw const &value) {
  Raw body;
  body.varint(0).varint(1).text(name).varint(version).varint(fields.size());
  for (FieldSpec const &field : fields) {
    body.text(field.name).add(field.type);
  }
  body.u8(tStruct).varint(0).add(value);
  return documentOf(body);
}

inline std::string hexOf(Bytes const &bytes) {
  static constexpr char digits[] = "0123456789abcdef";
  std::string out;
  for (std::uint8_t byte : bytes) {
    out += digits[byte >> 4];
    out += digits[byte & 15];
  }
  return out;
}

// ---- Using the library -----------------------------------------------------------------------------------------------

template <class T> Bytes write(T const &object, BinaryWriteOptions const &options = {}) {
  auto const bytes = toBinary(object, options);
  REQUIRE_MESSAGE(bytes.has_value(), bytes.error().path << ": " << bytes.error().message);
  return *bytes;
}

inline BinaryDocument read(Bytes const &document, BinaryLimits const &limits = BinaryLimits::untrusted()) {
  auto result = readBinary(document, limits);
  REQUIRE_MESSAGE(result.has_value(), result.error().path << ": " << result.error().message);
  return std::move(*result);
}

inline Issue errorOf(Bytes const &document, BinaryLimits const &limits = BinaryLimits::untrusted()) {
  auto result = readBinary(document, limits);
  REQUIRE(!result.has_value());
  return result.error();
}

inline bool contains(std::string_view text, std::string_view fragment) {
  return text.find(fragment) != std::string_view::npos;
}

/** The hex of what follows the header and the two zero counts of a document made with `simple`: root type, then value. */
inline std::string restOf(Bytes const &document) {
  return hexOf(Bytes(document.begin() + static_cast<std::ptrdiff_t>(binaryHeaderBytes + 2), document.end()));
}

/** The hex of a value alone: after the root type, which is `rootBytes` long. */
inline std::string valueHexOf(Bytes const &document, std::size_t rootBytes) {
  return hexOf(
      Bytes(document.begin() + static_cast<std::ptrdiff_t>(binaryHeaderBytes + 2 + rootBytes), document.end()));
}

/** The last `count` bytes, as hex. */
inline std::string lastOf(Bytes const &document, std::size_t count) {
  return hexOf(Bytes(document.end() - static_cast<std::ptrdiff_t>(count), document.end()));
}

template <class T> Value valueOf(T const &object) {
  auto const value = toValue(object);
  REQUIRE(value.has_value());
  return *value;
}

inline JsonStyle compactStyle() {
  JsonStyle style;
  style.pretty = false;
  return style;
}

template <class T> T roundTrip(T const &original) {
  Bytes const bytes = write(original);
  T loaded{};
  auto const report = loadBinary(bytes, loaded);
  REQUIRE(report.has_value());
  CHECK(report->issues.empty());
  return loaded;
}

/** A tree `count` nodes deep, one child each. */
inline fixtures::Node deepTree(int count) {
  fixtures::Node root{"n0", {}};
  fixtures::Node *at = &root;
  for (int i = 1; i < count; ++i) {
    at->children.push_back(fixtures::Node{"n" + std::to_string(i), {}});
    at = &at->children.back();
  }
  return root;
}

// ---- Types of these tests' own ---------------------------------------------------------------------------------------

/** The first version of test.Light, as an old file had it. */
struct LightV1 {
  std::int32_t intensity = 0;
  std::string name;
};
ENGINE_TYPE(LightV1, "test.Light", 1, ENGINE_FIELD(intensity), ENGINE_FIELD(name))

struct SettingsOld {
  std::int32_t a = 0;
  float b = 0;
  std::string gone;
  std::int64_t big = 0;
};
ENGINE_TYPE(SettingsOld, "test.Settings", 1, ENGINE_FIELD(a), ENGINE_FIELD(b), ENGINE_FIELD(gone), ENGINE_FIELD(big))

struct SettingsNew {
  std::int64_t a = 0;
  double b = 0;
  std::int32_t big = 0;
  std::string added = "dflt";
};
ENGINE_TYPE(SettingsNew, "test.Settings", 1, ENGINE_FIELD(a), ENGINE_FIELD(b), ENGINE_FIELD(big), ENGINE_FIELD(added))

struct ClashA {
  std::int32_t x = 0;
};
ENGINE_TYPE(ClashA, "test.Clash", 1, ENGINE_FIELD(x))
struct ClashB {
  std::int32_t y = 0;
};
ENGINE_TYPE(ClashB, "test.Clash", 1, ENGINE_FIELD(y))
struct Clashing {
  ClashA a;
  ClashB b;
};
ENGINE_TYPE(Clashing, "test.Clashing", 1, ENGINE_FIELD(a), ENGINE_FIELD(b))

/** A map that iterates the wrong way round for the format: keys in decreasing order. */
struct Backwards {
  std::map<std::string, std::int32_t, std::greater<>> entries;
};
ENGINE_TYPE(Backwards, "test.Backwards", 1, ENGINE_FIELD(entries))

/** A blob next to other things, the way a chunk of a save would hold its voxels. */
struct Chunk {
  std::string name;
  std::vector<std::uint8_t> voxels;
  std::vector<std::vector<std::uint8_t>> layers;
};
ENGINE_TYPE(Chunk, "test.Chunk", 1, ENGINE_FIELD(name), ENGINE_FIELD(voxels), ENGINE_FIELD(layers))

/** An unsigned enum with a value that is negative if it is taken as signed. */
enum class Wide : std::uint8_t { Low = 1, High = 200 };
ENGINE_ENUM(Wide, "test.Wide", ENGINE_ENUMERATOR(Low), ENGINE_ENUMERATOR(High))

/** Two names for one number, a name twice, an empty name and a name with a NUL: enums no schema may hold. */
enum class Alias : std::uint8_t { A = 1, B = 1 };
ENGINE_ENUM(Alias, "test.Alias", ENGINE_ENUMERATOR(A), ENGINE_ENUMERATOR(B))
enum class SameName : std::uint8_t { A = 1 };
ENGINE_ENUM(SameName, "test.SameName", ENGINE_ENUMERATOR(A), ::serialization::EnumValue{"A", 2})
enum class NoName : std::uint8_t { A = 1 };
ENGINE_ENUM(NoName, "test.NoName", ENGINE_ENUMERATOR(A), ::serialization::EnumValue{"", 2})
enum class NulName : std::uint8_t { A = 1 };
ENGINE_ENUM(NulName, "test.NulName", ENGINE_ENUMERATOR(A), ::serialization::EnumValue{std::string_view("a\0b", 3), 2})

/** One enum used by two fields: the schema lists it once. */
struct TwoModes {
  Mode first = Mode::Fast;
  Mode second = Mode::Off;
};
ENGINE_TYPE(TwoModes, "test.TwoModes", 1, ENGINE_FIELD(first), ENGINE_FIELD(second))

/**
 * Structs that can be found only through one kind of container each, with names in the opposite order to the order they
 * are met in (so that a schema in discovery order would show).
 */
struct ReachD4 {
  std::int32_t x = 0;
};
ENGINE_TYPE(ReachD4, "test.Reach.D4", 1, ENGINE_FIELD(x))
struct ReachC3 {
  std::int32_t x = 0;
};
ENGINE_TYPE(ReachC3, "test.Reach.C3", 1, ENGINE_FIELD(x))
struct ReachB2 {
  std::int32_t x = 0;
};
ENGINE_TYPE(ReachB2, "test.Reach.B2", 1, ENGINE_FIELD(x))
struct ReachA1 {
  std::int32_t x = 0;
};
ENGINE_TYPE(ReachA1, "test.Reach.A1", 1, ENGINE_FIELD(x))
struct Reach {
  std::optional<ReachD4> viaOptional;
  std::array<ReachC3, 2> viaArray{};
  std::map<std::string, ReachB2> viaMap;
  std::vector<ReachA1> viaVector;
};
ENGINE_TYPE(Reach, "test.Reach", 1, ENGINE_FIELD(viaOptional), ENGINE_FIELD(viaArray), ENGINE_FIELD(viaMap),
            ENGINE_FIELD(viaVector))

/** A struct of a high version, the largest there is. */
inline constexpr FieldDesc fineFieldsForVersion[] = {detail::fieldOf<std::int32_t>("a", 0)};
inline constexpr StructDesc largestVersionStruct{"test.LargestVersion", 4294967295u, 4, fineFieldsForVersion};

// Descriptors made by hand, with something wrong in the schema that the macros would not let through.
inline constexpr FieldDesc dollarFields[] = {detail::fieldOf<std::int32_t>("$x", 0)};
inline constexpr FieldDesc emptyNameFields[] = {detail::fieldOf<std::int32_t>("", 0)};
inline constexpr FieldDesc twiceFields[] = {detail::fieldOf<std::int32_t>("a", 0), detail::fieldOf<std::int32_t>("a", 0)};
inline constexpr FieldDesc fineFields[] = {detail::fieldOf<std::int32_t>("a", 0)};
inline constexpr StructDesc dollarStruct{"test.Dollar", 1, 4, dollarFields};
inline constexpr StructDesc emptyNameStruct{"test.EmptyName", 1, 4, emptyNameFields};
inline constexpr StructDesc twiceStruct{"test.Twice", 1, 4, twiceFields};
inline constexpr StructDesc versionZeroStruct{"test.VersionZero", 0, 4, fineFields};
inline constexpr StructDesc badNameStruct{"1bad", 1, 4, fineFields};

template <StructDesc const &Desc> TypeDesc handMade() {
  TypeDesc type;
  type.kind = Kind::Struct;
  type.size = Desc.size;
  type.structure = []() noexcept -> StructDesc const & { return Desc; };
  return type;
}

/** A context with a fixed numbering: entity i of the document is `known[i]`. */
class Numbering final : public ReferenceContext {
public:
  std::vector<ecs::Entity> known;
  std::set<std::string> assets;
  /** Handles (as bits) of entities that are gone: they are written as null. */
  std::set<std::uint64_t> gone;
  /** Number every entity as the largest number there is. */
  bool largest = false;

  std::expected<std::optional<std::uint64_t>, std::string> writeEntity(std::uint64_t handle) override {
    if (gone.contains(handle)) {
      return std::optional<std::uint64_t>();
    }
    if (largest) {
      return std::optional<std::uint64_t>(std::numeric_limits<std::uint64_t>::max());
    }
    for (std::size_t i = 0; i < known.size(); ++i) {
      if (std::bit_cast<std::uint64_t>(known[i]) == handle) {
        return std::optional<std::uint64_t>(i);
      }
    }
    return std::unexpected(std::string("nobody numbered this entity"));
  }

  std::expected<std::uint64_t, std::string> readEntity(std::uint64_t number) override {
    if (number >= known.size()) {
      return std::unexpected("no entity " + std::to_string(number));
    }
    return std::bit_cast<std::uint64_t>(known[static_cast<std::size_t>(number)]);
  }

  void noteAsset(std::string const &path) override { assets.insert(path); }
};

} // namespace binaryfixtures
