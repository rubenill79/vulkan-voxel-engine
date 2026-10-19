#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

/**
 * @brief Data as it is read and written: Docs/adr/003-reflection-and-serialization.md.
 *
 * `Value` is the generic form of a document (null, bool, integer, real, string, array, object). Text goes through it
 * (`Json.hpp`), and so do migrations, patching and the editor's undo; the typed side is `Type.hpp` and `Convert.hpp`.
 */
namespace serialization {

/**
 * @brief One piece of generic data: null, a bool, an integer, a real, a string, an array or an object, or bytes.
 *
 * Integers and reals are different kinds, and an integer keeps all of its 64 bits: `Int` holds what fits in `int64_t`,
 * `UInt` only the values above that (so a number has one form, and `==` means what it says). A `Real` is always finite.
 * An object keeps its members in the order they were added, which is the order of a file, and has no two with the same
 * key when a parser made it (`set` replaces; `Object::add` does not check, it is for building quickly).
 * Equality is identity: `0.0` and `-0.0` differ, objects with the same members in another order differ, and where a
 * value was read from (`offset`) is not part of it.
 *
 * `Bytes` is a block of raw bytes (a blob): the binary format makes them, and the text writer shows them as a base64
 * string, but a parser never does (it makes a `String`, and the typed side reads that as the base64 it is).
 *
 * Objects are searched linearly: they are records of a few fields, not tables.
 */
class Value {
public:
  /** The order is the order of the alternatives in `storage_`, so a new kind goes last. */
  enum class Kind : std::uint8_t { Null, Bool, Int, UInt, Real, String, Array, Object, Bytes };

  using Array = std::vector<Value>;
  using Bytes = std::vector<std::uint8_t>;

  /**
   * @brief The members of an object, in order: keys and values side by side.
   *
   * (Two vectors and not one of pairs, because a class cannot hold a vector of a type that contains it.)
   */
  class Object {
  public:
    std::size_t size() const noexcept { return keys_.size(); }
    bool empty() const noexcept { return keys_.empty(); }
    std::string const &key(std::size_t index) const noexcept { return keys_[index]; }
    Value const &value(std::size_t index) const noexcept { return values_[index]; }
    Value &value(std::size_t index) noexcept { return values_[index]; }

    /** @brief Add a member at the end without looking for the key (a parser checks for repeats once, at the end). */
    void add(std::string key, Value value);
    /** @brief Make room for this many members, for a reader that knows how many there will be. */
    void reserve(std::size_t count);
    /** @brief The value of this key, or `nullptr`. Linear. */
    Value const *find(std::string_view key) const noexcept;
    Value *find(std::string_view key) noexcept;
    /** @brief Replace the value of the key in place, or add the member at the end. Returns the stored value. */
    Value &set(std::string key, Value value);

    friend bool operator==(Object const &a, Object const &b) noexcept;

  private:
    std::vector<std::string> keys_;
    std::vector<Value> values_;
  };

  /** @brief The offset of a value that was not read from text. */
  static constexpr std::uint32_t noOffset = 0xffffffffu;

  Value() noexcept;
  Value(Value const &other);
  Value(Value &&other) noexcept;
  Value &operator=(Value const &other);
  Value &operator=(Value &&other) noexcept;
  ~Value();

  /** @name Making a value (named, because a plain constructor from `bool`, `int` and `char const *` is a trap) @{ */
  static Value boolean(bool value);
  /** @brief Any integer that fits in `int64_t`. */
  static Value integer(std::int64_t value);
  /** @brief Any unsigned integer: the form is `Int` when it fits `int64_t`, `UInt` above. */
  static Value unsignedInteger(std::uint64_t value);
  /** @brief A real. Must be finite (JSON has no NaN or infinity, and neither has saved data). */
  static Value real(double value);
  static Value string(std::string value);
  static Value array(Array elements = {});
  static Value object(Object members = {});
  static Value bytes(Bytes data);
  /** @} */

  Kind kind() const noexcept;
  bool isNull() const noexcept { return kind() == Kind::Null; }
  bool isBool() const noexcept { return kind() == Kind::Bool; }
  /** @brief `Int` or `UInt`. */
  bool isInteger() const noexcept { return kind() == Kind::Int || kind() == Kind::UInt; }
  bool isReal() const noexcept { return kind() == Kind::Real; }
  bool isString() const noexcept { return kind() == Kind::String; }
  bool isArray() const noexcept { return kind() == Kind::Array; }
  bool isObject() const noexcept { return kind() == Kind::Object; }
  bool isBytes() const noexcept { return kind() == Kind::Bytes; }

  std::optional<bool> asBool() const noexcept;
  /** @brief The integer, if it is one that fits `int64_t`. */
  std::optional<std::int64_t> asInt64() const noexcept;
  /** @brief The integer, if it is one that fits `uint64_t` (so not a negative one). */
  std::optional<std::uint64_t> asUInt64() const noexcept;
  /** @brief The real, if it is a `Real` (an integer is not converted: that is the typed side's rule to apply). */
  std::optional<double> asReal() const noexcept;
  std::string const *asString() const noexcept;
  Array const *asArray() const noexcept;
  Array *asArray() noexcept;
  Object const *asObject() const noexcept;
  Object *asObject() noexcept;
  Bytes const *asBytes() const noexcept;

  /** @brief The member of an object with this key, or `nullptr` (also when this is not an object). */
  Value const *find(std::string_view key) const noexcept;
  Value *find(std::string_view key) noexcept;

  /** @brief Add an element to an array (this must be one). */
  void append(Value element);
  /** @brief Give an object a member: replaces the value of an existing key in place, else adds it at the end. */
  Value &set(std::string key, Value value);

  /** @brief This value and everything inside it, counted. */
  std::size_t nodeCount() const noexcept;

  /** @brief The byte offset in the text this was read from, or `noOffset`. For messages only. */
  std::uint32_t offset() const noexcept { return offset_; }
  void setOffset(std::uint32_t offset) noexcept { offset_ = offset; }

  friend bool operator==(Value const &a, Value const &b) noexcept;

private:
  std::variant<std::monostate, bool, std::int64_t, std::uint64_t, double, std::string, Array, Object, Bytes> storage_;
  std::uint32_t offset_ = noOffset;
};

inline Value::Value() noexcept = default;
inline Value::Value(Value const &other) = default;
inline Value::Value(Value &&other) noexcept = default;
inline Value &Value::operator=(Value const &other) = default;
inline Value &Value::operator=(Value &&other) noexcept = default;
inline Value::~Value() = default;

} // namespace serialization
