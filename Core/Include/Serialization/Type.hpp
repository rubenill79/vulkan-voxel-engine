#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * @brief What the engine knows about its data types: Docs/adr/003-reflection-and-serialization.md.
 *
 * A **type descriptor** is plain `constexpr` data that says what a C++ type is made of: a number of some width, a
 * string, an enum with named values, a struct with named fields at offsets, a sequence, a fixed-size array, an
 * optional, a map from strings. One walker (`Convert.hpp`) reads and writes any type through it, and so will the
 * editor's inspector and the script bridge. Descriptors of the standard types and enums come with the language
 * (`typeOf<T>()`); a struct says what it is with `ENGINE_TYPE`, next to its definition:
 *
 * @code
 * struct Light { float intensity{}; glm::vec3 color{}; std::string label; };
 * ENGINE_TYPE(Light, "engine.Light", 1,
 *             ENGINE_FIELD(intensity).range(0, 100).unit("lm"),
 *             ENGINE_FIELD(color).color(),
 *             ENGINE_FIELD(label).renamedFrom("name"))
 * @endcode
 *
 * The rules for a described struct: an aggregate with public members and no base class that has members; no raw
 * pointers, references, `std::function` or virtual functions; the default member initialisers are what a field missing
 * from a file becomes. Every member must be listed: the macro fails the build when the list and the struct disagree in
 * count (it cannot see a wrong kind or a wrong name, so each type gets a round-trip test).
 *
 * With C++26 reflection, `ENGINE_TYPE` is replaced by a function that reads the struct itself; nothing that uses a
 * descriptor changes. Clang 22 has none yet.
 */
namespace serialization {

struct TypeDesc;
struct StructDesc;
struct EnumDesc;

/** @brief A descriptor is reached through a function, so that a type may contain itself (a tree of nodes). */
using TypeRef = TypeDesc const &(*)() noexcept;
using StructRef = StructDesc const &(*)() noexcept;
using EnumRef = EnumDesc const &(*)() noexcept;

/** @brief Passed to the functions that describe a type, so that they are found by the type's own namespace. */
template <class T> struct Tag {};

enum class Kind : std::uint8_t {
  Bool,
  Int,        ///< A signed integer of `TypeDesc::bytes` bytes.
  UInt,       ///< An unsigned one.
  Float,      ///< `float` (4 bytes) or `double` (8).
  String,     ///< `std::string`, UTF-8.
  Enum,       ///< An enum with named values (`enumeration`); `bytes` and `isSigned` say how it is stored.
  Struct,     ///< A struct with named fields (`structure`).
  Sequence,   ///< A `std::vector<T>`, elements of `element`.
  FixedArray, ///< `count` elements of `element` one after the other: `std::array<T, N>`, or a vector like `glm::vec3`.
  Optional,   ///< A `std::optional<T>`.
  Map,        ///< A `std::map<std::string, T>`, in key order.
  Entity,     ///< An `ecs::Entity` (`bytes` 8): `null`, or the number of an entity in the document (`Reference.hpp`).
  Asset,      ///< A virtual path, laid out as a `std::string` (`assets::AssetRef<T>`): a string, or `null` when empty.
  Blob,       ///< A `std::vector<std::uint8_t>`: raw bytes in one block (`blob`). In text a base64 string.
};

/** @brief What the walker may do to a sequence without knowing its element type (a `std::vector`). */
struct SequenceOps {
  std::size_t (*size)(void const *sequence);
  void const *(*at)(void const *sequence, std::size_t index);
  void *(*atMutable)(void *sequence, std::size_t index);
  /** Makes it `count` long; new elements are value-initialised, and shrinking drops the rest. */
  void (*resize)(void *sequence, std::size_t count);
};

struct OptionalOps {
  bool (*has)(void const *optional);
  void const *(*get)(void const *optional);
  /** Makes it hold a value (a default one if it held none) and returns it. */
  void *(*emplace)(void *optional);
  void (*reset)(void *optional);
};

struct MapOps {
  std::size_t (*size)(void const *map);
  /** Calls `visit` for every entry in key order. */
  void (*forEach)(void const *map, void *context,
                  void (*visit)(void *context, std::string const &key, void const *value));
  void (*clear)(void *map);
  /** Returns the value of the key, adding a default one if there was none. */
  void *(*insert)(void *map, std::string const &key);
  /** Returns the value of the key, or null if there is none; nothing is added. */
  void const *(*find)(void const *map, std::string const &key);
};

/** @brief What the walker may do to a blob (a `std::vector<std::uint8_t>`): bulk bytes, never looked at one by one. */
struct BlobOps {
  std::size_t (*size)(void const *blob);
  /** The first byte; null is fine when it is empty. */
  std::uint8_t const *(*data)(void const *blob);
  /** Makes it hold a copy of these `count` bytes. */
  void (*assign)(void *blob, std::uint8_t const *bytes, std::size_t count);
};

/** @brief What a type is. Plain data; the pointers are to other descriptors and to the operations of containers. */
struct TypeDesc {
  Kind kind = Kind::Bool;
  /** @brief Int, UInt, Float: the width of the number in bytes; Enum: of its underlying type. */
  std::uint8_t bytes = 0;
  /** @brief Enum: whether the underlying type is signed. */
  bool isSigned = false;
  /** @brief `sizeof` the C++ type. */
  std::uint32_t size = 0;
  /** @brief FixedArray: the number of elements. */
  std::uint32_t count = 0;
  TypeRef element = nullptr;
  StructRef structure = nullptr;
  EnumRef enumeration = nullptr;
  SequenceOps const *sequence = nullptr;
  OptionalOps const *optional = nullptr;
  MapOps const *map = nullptr;
  BlobOps const *blob = nullptr;
};

// ---- Fields and structs --------------------------------------------------------------------------------------------

/** @brief How many former names a field may keep, for files written before it was renamed. */
inline constexpr std::size_t maxFieldAliases = 3;

enum FieldFlag : std::uint8_t {
  FieldHidden = 1,   ///< The inspector does not show it.
  FieldReadOnly = 2, ///< The inspector shows it but does not change it.
  FieldColor = 4,    ///< A vec3 or vec4 that is a colour: the inspector gives it a picker.
};

/** @brief One field of a struct. Built with `ENGINE_FIELD(name)` and the calls that follow it. */
struct FieldDesc {
  std::string_view name;
  std::uint32_t offset = 0;
  TypeRef type = nullptr;
  std::uint8_t flags = 0;
  /** @brief For a number (or a vector of them): the range the inspector offers. Reading does not enforce it. */
  bool hasRange = false;
  double rangeMin = 0;
  double rangeMax = 0;
  std::string_view unitName;
  /** @brief A key for the localized help text, not the text. */
  std::string_view tooltipKey;
  /** @brief Former names, tried when `name` is not in a file. */
  std::array<std::string_view, maxFieldAliases> aliases{};

  constexpr FieldDesc range(double minimum, double maximum) const {
    FieldDesc copy = *this;
    copy.hasRange = true;
    copy.rangeMin = minimum;
    copy.rangeMax = maximum;
    return copy;
  }
  constexpr FieldDesc unit(std::string_view name_) const {
    FieldDesc copy = *this;
    copy.unitName = name_;
    return copy;
  }
  constexpr FieldDesc tooltip(std::string_view key) const {
    FieldDesc copy = *this;
    copy.tooltipKey = key;
    return copy;
  }
  constexpr FieldDesc hidden() const {
    FieldDesc copy = *this;
    copy.flags |= FieldHidden;
    return copy;
  }
  constexpr FieldDesc readOnly() const {
    FieldDesc copy = *this;
    copy.flags |= FieldReadOnly;
    return copy;
  }
  constexpr FieldDesc color() const {
    FieldDesc copy = *this;
    copy.flags |= FieldColor;
    return copy;
  }
  /** @brief Up to three former names of this field (the most recent first). */
  constexpr FieldDesc renamedFrom(std::string_view first, std::string_view second = {},
                                  std::string_view third = {}) const {
    FieldDesc copy = *this;
    copy.aliases = {first, second, third};
    return copy;
  }
};

/** @brief A struct: a stable name, a version, and its fields in order. */
struct StructDesc {
  /** @brief Stable, not the C++ name: `engine.Light`, `somemod:Furnace`. */
  std::string_view name;
  /** @brief Starts at 1; goes up when a change of the meaning of the data needs a migration. */
  std::uint32_t version = 1;
  std::uint32_t size = 0;
  std::span<FieldDesc const> fields;
};

struct EnumValue {
  std::string_view name;
  std::int64_t value = 0;
};

struct EnumDesc {
  std::string_view name;
  std::span<EnumValue const> values;
};

// ---- Describing a type ---------------------------------------------------------------------------------------------

template <class T> constexpr TypeDesc const &typeOf() noexcept;

/**
 * @brief A type whose layout the engine knows without it being a struct: specialise this with a `static constexpr
 * TypeDesc value`. `GlmTypes.hpp` does it for glm's vectors and quaternions.
 */
template <class T> struct Leaf {};

namespace detail {

template <class T> struct IsVector : std::false_type {};
template <class E, class A> struct IsVector<std::vector<E, A>> : std::true_type {
  using Element = E;
};

template <class T> struct IsStdArray : std::false_type {};
template <class E, std::size_t N> struct IsStdArray<std::array<E, N>> : std::true_type {
  using Element = E;
  static constexpr std::size_t count = N;
};

template <class T> struct IsOptional : std::false_type {};
template <class E> struct IsOptional<std::optional<E>> : std::true_type {
  using Element = E;
};

template <class T> struct IsStringMap : std::false_type {};
template <class E, class C, class A> struct IsStringMap<std::map<std::string, E, C, A>> : std::true_type {
  using Element = E;
};

template <class V> inline constexpr SequenceOps sequenceOps{
    [](void const *sequence) -> std::size_t { return static_cast<V const *>(sequence)->size(); },
    [](void const *sequence, std::size_t index) -> void const * {
      return &(*static_cast<V const *>(sequence))[index];
    },
    [](void *sequence, std::size_t index) -> void * { return &(*static_cast<V *>(sequence))[index]; },
    [](void *sequence, std::size_t count) { static_cast<V *>(sequence)->resize(count); }};

template <class O> inline constexpr OptionalOps optionalOps{
    [](void const *optional) -> bool { return static_cast<O const *>(optional)->has_value(); },
    [](void const *optional) -> void const * { return &**static_cast<O const *>(optional); },
    [](void *optional) -> void * {
      O &value = *static_cast<O *>(optional);
      if (!value.has_value()) {
        value.emplace();
      }
      return &*value;
    },
    [](void *optional) { static_cast<O *>(optional)->reset(); }};

template <class M> inline constexpr MapOps mapOps{
    [](void const *map) -> std::size_t { return static_cast<M const *>(map)->size(); },
    [](void const *map, void *context, void (*visit)(void *, std::string const &, void const *)) {
      for (auto const &entry : *static_cast<M const *>(map)) {
        visit(context, entry.first, &entry.second);
      }
    },
    [](void *map) { static_cast<M *>(map)->clear(); },
    [](void *map, std::string const &key) -> void * { return &(*static_cast<M *>(map))[key]; },
    [](void const *map, std::string const &key) -> void const * {
      M const &entries = *static_cast<M const *>(map);
      auto const found = entries.find(key);
      return found == entries.end() ? nullptr : &found->second;
    }};

inline constexpr BlobOps blobOps{
    [](void const *blob) -> std::size_t { return static_cast<std::vector<std::uint8_t> const *>(blob)->size(); },
    [](void const *blob) -> std::uint8_t const * { return static_cast<std::vector<std::uint8_t> const *>(blob)->data(); },
    [](void *blob, std::uint8_t const *bytes, std::size_t count) {
      static_cast<std::vector<std::uint8_t> *>(blob)->assign(bytes, bytes + count);
    }};

template <class T> constexpr TypeDesc makeTypeDesc() {
  TypeDesc desc;
  desc.size = static_cast<std::uint32_t>(sizeof(T));
  if constexpr (requires { Leaf<T>::value; }) {
    return Leaf<T>::value;
  } else if constexpr (std::is_same_v<T, bool>) {
    desc.kind = Kind::Bool;
  } else if constexpr (std::is_same_v<T, std::string>) {
    desc.kind = Kind::String;
  } else if constexpr (std::is_enum_v<T>) {
    desc.kind = Kind::Enum;
    desc.bytes = static_cast<std::uint8_t>(sizeof(T));
    desc.isSigned = std::is_signed_v<std::underlying_type_t<T>>;
    desc.enumeration = [] () noexcept -> EnumDesc const & { return engineDescribeEnum(Tag<T>{}); };
  } else if constexpr (std::is_integral_v<T>) {
    static_assert(!std::is_same_v<T, char> && !std::is_same_v<T, wchar_t> && !std::is_same_v<T, char8_t> &&
                      !std::is_same_v<T, char16_t> && !std::is_same_v<T, char32_t>,
                  "characters are not described: a string is std::string, a byte is std::uint8_t");
    desc.kind = std::is_signed_v<T> ? Kind::Int : Kind::UInt;
    desc.bytes = static_cast<std::uint8_t>(sizeof(T));
  } else if constexpr (std::is_floating_point_v<T>) {
    static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>, "long double is not described");
    desc.kind = Kind::Float;
    desc.bytes = static_cast<std::uint8_t>(sizeof(T));
  } else if constexpr (std::is_same_v<T, std::vector<std::uint8_t>>) {
    desc.kind = Kind::Blob;
    desc.blob = &blobOps;
  } else if constexpr (IsVector<T>::value) {
    static_assert(!std::is_same_v<typename IsVector<T>::Element, bool>,
                  "std::vector<bool> has no elements to point at: use a std::vector of a small integer, or a "
                  "std::vector<std::uint8_t>, which is a blob of bytes");
    desc.kind = Kind::Sequence;
    desc.element = &typeOf<typename IsVector<T>::Element>;
    desc.sequence = &sequenceOps<T>;
  } else if constexpr (IsStdArray<T>::value) {
    desc.kind = Kind::FixedArray;
    desc.element = &typeOf<typename IsStdArray<T>::Element>;
    desc.count = static_cast<std::uint32_t>(IsStdArray<T>::count);
  } else if constexpr (IsOptional<T>::value) {
    desc.kind = Kind::Optional;
    desc.element = &typeOf<typename IsOptional<T>::Element>;
    desc.optional = &optionalOps<T>;
  } else if constexpr (IsStringMap<T>::value) {
    desc.kind = Kind::Map;
    desc.element = &typeOf<typename IsStringMap<T>::Element>;
    desc.map = &mapOps<T>;
  } else if constexpr (requires { engineDescribe(Tag<T>{}); }) {
    desc.kind = Kind::Struct;
    desc.structure = [] () noexcept -> StructDesc const & { return engineDescribe(Tag<T>{}); };
  } else {
    static_assert(sizeof(T) == 0, "this type has no descriptor: add ENGINE_TYPE / ENGINE_ENUM next to it");
  }
  return desc;
}

template <class T> inline constexpr TypeDesc typeDescOf = makeTypeDesc<T>();

/**
 * @brief How many members a struct has, counted by a structured binding pack. The struct must be an aggregate.
 *
 * The count is a property of the type, so it is read off the return type of a function that is never called: nothing
 * is constructed, which matters because most described structs hold a `std::string`, `std::vector` or `std::map`, and
 * those cannot be made in a constant expression.
 */
template <class T> constexpr auto memberCountTag(T const &object) {
  auto const &[... members] = object;
  return std::integral_constant<std::size_t, sizeof...(members)>{};
}

template <class T>
inline constexpr std::size_t memberCount = decltype(memberCountTag(std::declval<T const &>()))::value;

template <class M> constexpr FieldDesc fieldOf(std::string_view name, std::size_t offset) {
  FieldDesc field;
  field.name = name;
  field.offset = static_cast<std::uint32_t>(offset);
  field.type = &typeOf<M>;
  return field;
}

} // namespace detail

/** @brief The descriptor of `T`: a built-in type, a described struct or enum, or a `Leaf`. */
template <class T> constexpr TypeDesc const &typeOf() noexcept { return detail::typeDescOf<T>; }

} // namespace serialization

/**
 * @brief Describe a struct: its stable name, its version, and its fields (each an `ENGINE_FIELD`), in the order they
 * are written. Place it right after the struct, in the same namespace.
 */
#define ENGINE_TYPE(Type, typeName, typeVersion, ...)                                                               \
  _Pragma("GCC diagnostic push") _Pragma("GCC diagnostic ignored \"-Winvalid-offsetof\"")                          \
  inline constexpr ::serialization::StructDesc const &engineDescribe(::serialization::Tag<Type>) noexcept {         \
    using Self [[maybe_unused]] = Type;                                                                             \
    /* The first entry is a placeholder that is not a field: a struct with no members (a marker component) would */ \
    /* otherwise be an array of length zero, which C++ does not have. */                                            \
    static constexpr ::serialization::FieldDesc fields[] = {::serialization::FieldDesc{}, __VA_ARGS__};             \
    static_assert(std::size(fields) - 1 == ::serialization::detail::memberCount<Type>,                              \
                  "ENGINE_TYPE: the fields listed are not all the members of " #Type);                              \
    static constexpr ::serialization::StructDesc desc{typeName, typeVersion, static_cast<std::uint32_t>(sizeof(Type)), \
                                                      std::span<::serialization::FieldDesc const>(fields).subspan(1)}; \
    return desc;                                                                                                    \
  }                                                                                                                 \
  _Pragma("GCC diagnostic pop")

/** @brief A field of the struct being described by `ENGINE_TYPE`; the calls of `FieldDesc` can follow. */
#define ENGINE_FIELD(member)                                                                                        \
  ::serialization::detail::fieldOf<decltype(Self::member)>(#member, __builtin_offsetof(Self, member))

/** @brief Describe an enum by the names of its values: `ENGINE_ENUM(Mode, "engine.Mode", ENGINE_ENUMERATOR(Fast))`. */
#define ENGINE_ENUM(Type, typeName, ...)                                                                            \
  inline constexpr ::serialization::EnumDesc const &engineDescribeEnum(::serialization::Tag<Type>) noexcept {       \
    using Self = Type;                                                                                              \
    static constexpr ::serialization::EnumValue values[] = {__VA_ARGS__};                                           \
    static constexpr ::serialization::EnumDesc desc{typeName, values};                                              \
    return desc;                                                                                                    \
  }

/** @brief A value of the enum being described by `ENGINE_ENUM`. */
#define ENGINE_ENUMERATOR(name) ::serialization::EnumValue{#name, static_cast<std::int64_t>(Self::name)}
