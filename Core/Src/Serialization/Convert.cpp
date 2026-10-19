#include "Serialization/Convert.hpp"

#include <bit>
#include <charconv>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "Serialization/Registry.hpp"

namespace serialization {

namespace {

static_assert(std::endian::native == std::endian::little,
              "numbers are stored by their low bytes, as on a little-endian machine");

/** Half way between the largest `float` and 2^128: a `double` at least this large rounds to infinity as a `float`. */
constexpr double floatOverflow = 0x1.ffffffp+127;

/** The largest integer a `float` / `double` holds exactly along with all the ones below it. */
constexpr std::int64_t exactFloatInteger = std::int64_t{1} << 24;
constexpr std::int64_t exactDoubleInteger = std::int64_t{1} << 53;

/** How many names to list when a string is not one of an enum's. */
constexpr std::size_t maxListedEnumerators = 12;

std::string_view kindName(Value const &value) noexcept {
  switch (value.kind()) {
  case Value::Kind::Null:
    return "null";
  case Value::Kind::Bool:
    return "a bool";
  case Value::Kind::Int:
  case Value::Kind::UInt:
    return "an integer";
  case Value::Kind::Real:
    return "a real number";
  case Value::Kind::String:
    return "a string";
  case Value::Kind::Array:
    return "an array";
  case Value::Kind::Object:
    return "an object";
  }
  return "something";
}

std::uint64_t loadBits(void const *source, unsigned bytes) noexcept {
  std::uint64_t bits = 0;
  std::memcpy(&bits, source, bytes);
  return bits;
}

std::int64_t signExtend(std::uint64_t bits, unsigned bytes) noexcept {
  if (bytes >= 8) {
    return static_cast<std::int64_t>(bits);
  }
  unsigned const shift = 64 - 8 * bytes;
  return static_cast<std::int64_t>(bits << shift) >> shift;
}

void storeBits(void *target, unsigned bytes, std::uint64_t bits) noexcept { std::memcpy(target, &bits, bytes); }

std::int64_t minimumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::int64_t>::min() : -(std::int64_t{1} << (8 * bytes - 1));
}

std::int64_t maximumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::int64_t>::max() : (std::int64_t{1} << (8 * bytes - 1)) - 1;
}

std::uint64_t unsignedMaximumOf(unsigned bytes) noexcept {
  return bytes >= 8 ? std::numeric_limits<std::uint64_t>::max() : (std::uint64_t{1} << (8 * bytes)) - 1;
}

/** A set of field numbers: one word for a struct of up to 64 fields, which is nearly all of them. */
class FieldSet {
public:
  explicit FieldSet(std::size_t count) : large_(count > 64 ? count : 0) {}
  bool test(std::size_t index) const { return large_.empty() ? ((small_ >> index) & 1u) != 0 : large_[index] != 0; }
  void set(std::size_t index) {
    if (large_.empty()) {
      small_ |= std::uint64_t{1} << index;
    } else {
      large_[index] = 1;
    }
  }

private:
  std::uint64_t small_ = 0;
  std::vector<char> large_;
};

// ---- Reading ----------------------------------------------------------------------------------------------------

class Reader {
public:
  explicit Reader(ReadOptions const &options) : options_(options) {}

  ReadReport run(TypeDesc const &type, void *object, Value const &value) {
    read(type, object, value);
    return std::move(report_);
  }

private:
  void note(Severity severity, std::size_t offset, std::string const &path, std::string message) {
    (severity == Severity::Error ? report_.errors : report_.warnings) += 1;
    if (report_.issues.size() < options_.maxIssues) {
      Issue issue;
      issue.severity = severity;
      issue.path = path;
      issue.offset = offset;
      issue.message = std::move(message);
      report_.issues.push_back(std::move(issue));
    }
  }

  /** The offset a problem with `value` is reported at: its own, else the closest enclosing value's. */
  std::size_t offsetOf(Value const &value) const noexcept {
    return value.offset() != Value::noOffset ? value.offset() : offset_;
  }

  bool error(Value const &value, std::string message) {
    note(Severity::Error, offsetOf(value), path_, std::move(message));
    return false;
  }

  bool expected(Value const &value, std::string_view what) {
    return error(value, std::format("expected {}, found {}", what, kindName(value)));
  }

  bool read(TypeDesc const &type, void *object, Value const &value) {
    if (depth_ >= options_.maxDepth) {
      return error(value, std::format("nested more than {} levels deep", options_.maxDepth));
    }
    ++depth_;
    std::size_t const savedOffset = offset_;
    if (value.offset() != Value::noOffset) {
      offset_ = value.offset();
    }
    bool const ok = readKind(type, object, value);
    --depth_;
    offset_ = savedOffset;
    return ok;
  }

  bool readKind(TypeDesc const &type, void *object, Value const &value) {
    switch (type.kind) {
    case Kind::Bool:
      if (auto const flag = value.asBool()) {
        *static_cast<bool *>(object) = *flag;
        return true;
      }
      return expected(value, "a bool");
    case Kind::Int:
      return readSigned(type, object, value);
    case Kind::UInt:
      return readUnsigned(type, object, value);
    case Kind::Float:
      return readFloat(type, object, value);
    case Kind::String:
      if (std::string const *text = value.asString()) {
        *static_cast<std::string *>(object) = *text;
        return true;
      }
      return expected(value, "a string");
    case Kind::Enum:
      return readEnum(type, object, value);
    case Kind::Struct:
      return readStruct(type, object, value);
    case Kind::Sequence:
      return readSequence(type, object, value);
    case Kind::FixedArray:
      return readFixedArray(type, object, value);
    case Kind::Optional:
      return readOptional(type, object, value);
    case Kind::Map:
      return readMap(type, object, value);
    case Kind::Entity:
      return readEntity(object, value);
    case Kind::Asset:
      return readAsset(object, value);
    }
    return false;
  }

  bool readEntity(void *object, Value const &value) {
    if (value.isNull()) {
      storeBits(object, 8, nullEntityBits);
      return true;
    }
    if (!value.isInteger()) {
      return expected(value, "null or the number of an entity (a whole number)");
    }
    std::optional<std::uint64_t> const number = value.asUInt64();
    if (!number) {
      return error(value, "the number of an entity is not negative");
    }
    if (options_.references == nullptr) {
      return error(value, "this refers to an entity, and there is no document to count the entities in");
    }
    std::expected<std::uint64_t, std::string> const handle = options_.references->readEntity(*number);
    if (!handle) {
      return error(value, handle.error());
    }
    storeBits(object, 8, *handle);
    return true;
  }

  bool readAsset(void *object, Value const &value) {
    std::string &path = *static_cast<std::string *>(object);
    if (value.isNull()) {
      path.clear();
      return true;
    }
    std::string const *text = value.asString();
    if (text == nullptr) {
      return expected(value, "the virtual path of an asset (a string) or null");
    }
    path = *text;
    if (!path.empty() && options_.references != nullptr) {
      options_.references->noteAsset(path);
    }
    return true;
  }

  bool readSigned(TypeDesc const &type, void *object, Value const &value) {
    if (!value.isInteger()) {
      return expected(value, "an integer");
    }
    auto const number = value.asInt64();
    if (!number || *number < minimumOf(type.bytes) || *number > maximumOf(type.bytes)) {
      return error(value, std::format("the integer does not fit in {} bits (from {} to {})", 8 * type.bytes,
                                      minimumOf(type.bytes), maximumOf(type.bytes)));
    }
    storeBits(object, type.bytes, static_cast<std::uint64_t>(*number));
    return true;
  }

  bool readUnsigned(TypeDesc const &type, void *object, Value const &value) {
    if (!value.isInteger()) {
      return expected(value, "an integer");
    }
    auto const number = value.asUInt64();
    if (!number || *number > unsignedMaximumOf(type.bytes)) {
      return error(value, std::format("the integer does not fit in {} unsigned bits (from 0 to {})", 8 * type.bytes,
                                      unsignedMaximumOf(type.bytes)));
    }
    storeBits(object, type.bytes, *number);
    return true;
  }

  bool readFloat(TypeDesc const &type, void *object, Value const &value) {
    double number = 0;
    if (value.isReal()) {
      number = *value.asReal();
    } else if (value.isInteger()) {
      std::int64_t const limit = type.bytes == 4 ? exactFloatInteger : exactDoubleInteger;
      auto const integer = value.asInt64();
      if (!integer || *integer < -limit || *integer > limit) {
        return error(value, std::format("the integer is beyond {} and would not be held exactly as a {}: write it "
                                        "as a real",
                                        limit, type.bytes == 4 ? "float" : "double"));
      }
      number = static_cast<double>(*integer);
    } else {
      return expected(value, "a number");
    }
    if (type.bytes == 4) {
      if (number >= floatOverflow || number <= -floatOverflow) {
        return error(value, "the number is too large for a float");
      }
      float const narrowed = static_cast<float>(number);
      std::memcpy(object, &narrowed, sizeof narrowed);
    } else {
      std::memcpy(object, &number, sizeof number);
    }
    return true;
  }

  bool readEnum(TypeDesc const &type, void *object, Value const &value) {
    std::string const *name = value.asString();
    if (name == nullptr) {
      return expected(value, "the name of a value of the enum (a string)");
    }
    EnumDesc const &enumeration = type.enumeration();
    for (EnumValue const &entry : enumeration.values) {
      if (entry.name == *name) {
        storeBits(object, type.bytes, static_cast<std::uint64_t>(entry.value));
        return true;
      }
    }
    std::string known;
    std::size_t listed = 0;
    for (EnumValue const &entry : enumeration.values) {
      if (listed == maxListedEnumerators) {
        known += ", ...";
        break;
      }
      known += (listed++ == 0 ? "\"" : ", \"");
      known += entry.name;
      known += '"';
    }
    return error(value, std::format("\"{}\" is not a value of {} (it has {})", name->substr(0, 40),
                                    enumeration.name, known));
  }

  /** Bring the object up to the struct's version, if it says it is from an older one. False if it cannot be read. */
  bool upgrade(StructDesc const &desc, Value const &value, Value &storage, Value const *&source) {
    Value const *versionValue = value.find(versionKey);
    if (versionValue == nullptr) {
      return true;
    }
    std::size_t const pathLength = path_.size();
    appendPathKey(path_, versionKey);
    auto const found = versionValue->asUInt64();
    bool ok = true;
    if (!versionValue->isInteger() || !found || *found == 0 || *found > std::numeric_limits<std::uint32_t>::max()) {
      ok = error(*versionValue, "the version must be a whole number from 1");
    } else if (*found > desc.version) {
      ok = error(*versionValue, std::format("the data of {} is version {}, newer than the {} this build reads",
                                            desc.name, *found, desc.version));
    } else if (*found < desc.version) {
      ok = migrate(desc, value, static_cast<std::uint32_t>(*found), storage, *versionValue);
      if (ok) {
        source = &storage;
      }
    }
    path_.resize(pathLength);
    return ok;
  }

  bool migrate(StructDesc const &desc, Value const &value, std::uint32_t from, Value &storage,
               Value const &versionValue) {
    if (options_.registry == nullptr) {
      return error(versionValue, std::format("the data of {} is version {}, older than the {} this build reads, and no "
                                             "registry with migrations was given",
                                             desc.name, from, desc.version));
    }
    storage = value;
    for (std::uint32_t version = from; version < desc.version; ++version) {
      TypeRegistry::Migration const *step = options_.registry->migration(desc.name, version);
      if (step == nullptr) {
        return error(versionValue, std::format("there is no migration of {} from version {} to {}", desc.name,
                                               version, version + 1));
      }
      std::string reason;
      if (!(*step)(storage, reason)) {
        return error(versionValue, std::format("the migration of {} from version {} to {} failed: {}", desc.name,
                                               version, version + 1, reason));
      }
      if (!storage.isObject()) {
        return error(versionValue, std::format("the migration of {} from version {} left something that is not an "
                                               "object",
                                               desc.name, version));
      }
      storage.set(std::string(versionKey), Value::integer(static_cast<std::int64_t>(version) + 1));
    }
    return true;
  }

  bool readStruct(TypeDesc const &type, void *object, Value const &value) {
    StructDesc const &desc = type.structure();
    if (!value.isObject()) {
      return expected(value, "an object");
    }
    Value migrated;
    Value const *source = &value;
    if (!upgrade(desc, value, migrated, source)) {
      return false;
    }
    Value::Object const &members = *source->asObject();
    FieldSet assigned(desc.fields.size());
    bool ok = true;
    for (std::size_t m = 0; m < members.size(); ++m) {
      std::string const &key = members.key(m);
      Value const &child = members.value(m);
      std::size_t const pathLength = path_.size();
      appendPathKey(path_, key);

      std::size_t field = desc.fields.size();
      bool viaAlias = false;
      for (std::size_t f = 0; f < desc.fields.size() && field == desc.fields.size(); ++f) {
        if (desc.fields[f].name == key) {
          field = f;
        } else {
          for (std::string_view alias : desc.fields[f].aliases) {
            if (!alias.empty() && alias == key) {
              field = f;
              viaAlias = true;
              break;
            }
          }
        }
      }

      if (field == desc.fields.size()) {
        if (key.empty() || key[0] != '$') {
          note(Severity::Warning, offsetOf(child), path_, std::format("{} has no field \"{}\" (ignored)", desc.name,
                                                                      key.substr(0, 40)));
        }
      } else if (viaAlias && members.find(desc.fields[field].name) != nullptr) {
        note(Severity::Warning, offsetOf(child), path_,
             std::format("\"{}\" is the former name of \"{}\", which is also there: this one is ignored", key,
                         desc.fields[field].name));
      } else if (assigned.test(field)) {
        note(Severity::Warning, offsetOf(child), path_,
             std::format("\"{}\" sets the field \"{}\" again: this one is ignored", key, desc.fields[field].name));
      } else {
        assigned.set(field);
        FieldDesc const &fieldDesc = desc.fields[field];
        ok = read(fieldDesc.type(), static_cast<char *>(object) + fieldDesc.offset, child) && ok;
      }
      path_.resize(pathLength);
    }
    return ok;
  }

  /** Account for `count` elements of `size` bytes about to be made; false (with the error) if over the budget. */
  bool spend(Value const &value, std::size_t count, std::size_t size) {
    std::size_t const bytes = count * size;
    if (size != 0 && (bytes / size != count || bytes > options_.maxBytes - spentBytes_)) {
      return error(value, std::format("the data would take more than {} bytes in memory", options_.maxBytes));
    }
    spentBytes_ += bytes;
    return true;
  }

  bool readSequence(TypeDesc const &type, void *object, Value const &value) {
    Value::Array const *elements = value.asArray();
    if (elements == nullptr) {
      return expected(value, "an array");
    }
    TypeDesc const &element = type.element();
    SequenceOps const &ops = *type.sequence;
    if (!spend(value, elements->size(), element.size)) {
      return false;
    }
    ops.resize(object, 0);
    ops.resize(object, elements->size());
    bool ok = true;
    std::size_t const pathLength = path_.size();
    for (std::size_t i = 0; i < elements->size(); ++i) {
      appendPathIndex(path_, i);
      ok = read(element, ops.atMutable(object, i), (*elements)[i]) && ok;
      path_.resize(pathLength);
    }
    return ok;
  }

  bool readFixedArray(TypeDesc const &type, void *object, Value const &value) {
    Value::Array const *elements = value.asArray();
    if (elements == nullptr) {
      return expected(value, std::format("an array of {} elements", type.count));
    }
    if (elements->size() != type.count) {
      return error(value, std::format("expected an array of exactly {} elements, found {}", type.count,
                                      elements->size()));
    }
    TypeDesc const &element = type.element();
    bool ok = true;
    std::size_t const pathLength = path_.size();
    for (std::size_t i = 0; i < elements->size(); ++i) {
      appendPathIndex(path_, i);
      ok = read(element, static_cast<char *>(object) + i * element.size, (*elements)[i]) && ok;
      path_.resize(pathLength);
    }
    return ok;
  }

  bool readOptional(TypeDesc const &type, void *object, Value const &value) {
    OptionalOps const &ops = *type.optional;
    if (value.isNull()) {
      ops.reset(object);
      return true;
    }
    bool const had = ops.has(object);
    if (!spend(value, 1, type.element().size)) {
      return false;
    }
    bool const ok = read(type.element(), ops.emplace(object), value);
    if (!ok && !had) {
      ops.reset(object);
    }
    return ok;
  }

  bool readMap(TypeDesc const &type, void *object, Value const &value) {
    Value::Object const *members = value.asObject();
    if (members == nullptr) {
      return expected(value, "an object");
    }
    TypeDesc const &element = type.element();
    MapOps const &ops = *type.map;
    if (!spend(value, members->size(), element.size + 64)) { // 64: the node's own overhead, roughly
      return false;
    }
    ops.clear(object);
    bool ok = true;
    std::size_t const pathLength = path_.size();
    for (std::size_t i = 0; i < members->size(); ++i) {
      appendPathKey(path_, members->key(i));
      ok = read(element, ops.insert(object, members->key(i)), members->value(i)) && ok;
      path_.resize(pathLength);
    }
    return ok;
  }

  ReadOptions options_;
  ReadReport report_;
  std::string path_ = "$";
  std::size_t offset_ = Issue::noOffset;
  std::size_t depth_ = 0;
  std::size_t spentBytes_ = 0;
};

// ---- Writing ----------------------------------------------------------------------------------------------------

class ObjectWriter {
public:
  explicit ObjectWriter(WriteOptions const &options) : options_(options) {}

  std::expected<Value, Issue> run(TypeDesc const &type, void const *object) {
    Value result;
    if (!write(type, object, result)) {
      return std::unexpected(std::move(*failure_));
    }
    return result;
  }

private:
  bool fail(std::string message) {
    if (!failure_) {
      Issue issue;
      issue.severity = Severity::Error;
      issue.path = path_;
      issue.message = std::move(message);
      failure_ = std::move(issue);
    }
    return false;
  }

  /**
   * A `float` as a real that reads back as the same `float` through the reader, in the fewest digits: the shortest text
   * of the float, if it, read as a double and narrowed, is the float; else the float's own value as a double.
   */
  static double realOf(float number) {
    char text[64];
    auto const printed = std::to_chars(text, text + sizeof text, number);
    double shortest = 0;
    auto const parsed = std::from_chars(text, printed.ptr, shortest);
    if (parsed.ec == std::errc{} && std::bit_cast<std::uint32_t>(static_cast<float>(shortest)) ==
                                        std::bit_cast<std::uint32_t>(number)) {
      return shortest;
    }
    return static_cast<double>(number);
  }

  bool write(TypeDesc const &type, void const *object, Value &out) {
    if (depth_ >= options_.maxDepth) {
      return fail(std::format("nested more than {} levels deep", options_.maxDepth));
    }
    ++depth_;
    bool const ok = writeKind(type, object, out);
    --depth_;
    return ok;
  }

  bool writeKind(TypeDesc const &type, void const *object, Value &out) {
    switch (type.kind) {
    case Kind::Bool:
      out = Value::boolean(*static_cast<bool const *>(object));
      return true;
    case Kind::Int:
      out = Value::integer(signExtend(loadBits(object, type.bytes), type.bytes));
      return true;
    case Kind::UInt:
      out = Value::unsignedInteger(loadBits(object, type.bytes));
      return true;
    case Kind::Float:
      return writeFloat(type, object, out);
    case Kind::String:
      out = Value::string(*static_cast<std::string const *>(object));
      return true;
    case Kind::Enum:
      return writeEnum(type, object, out);
    case Kind::Struct:
      return writeStruct(type, object, out);
    case Kind::Sequence:
      return writeSequence(type, object, out);
    case Kind::FixedArray:
      return writeFixedArray(type, object, out);
    case Kind::Optional: {
      OptionalOps const &ops = *type.optional;
      if (!ops.has(object)) {
        out = Value();
        return true;
      }
      return write(type.element(), ops.get(object), out);
    }
    case Kind::Map:
      return writeMap(type, object, out);
    case Kind::Entity:
      return writeEntity(object, out);
    case Kind::Asset:
      return writeAsset(object, out);
    }
    return false;
  }

  bool writeEntity(void const *object, Value &out) {
    std::uint64_t const handle = loadBits(object, 8);
    if (isNullEntity(handle)) {
      out = Value();
      return true;
    }
    if (options_.references == nullptr) {
      return fail("an entity is written only into a document that numbers its entities (a snapshot), and there is none "
                  "here");
    }
    std::expected<std::optional<std::uint64_t>, std::string> const number = options_.references->writeEntity(handle);
    if (!number) {
      return fail(number.error());
    }
    out = *number ? Value::unsignedInteger(**number) : Value();
    return true;
  }

  bool writeAsset(void const *object, Value &out) {
    std::string const &path = *static_cast<std::string const *>(object);
    if (path.empty()) {
      out = Value();
      return true;
    }
    if (options_.references != nullptr) {
      options_.references->noteAsset(path);
    }
    out = Value::string(path);
    return true;
  }

  bool writeFloat(TypeDesc const &type, void const *object, Value &out) {
    double number = 0;
    if (type.bytes == 4) {
      float narrow = 0;
      std::memcpy(&narrow, object, sizeof narrow);
      if (!std::isfinite(narrow)) {
        return fail("a float that is NaN or infinite cannot be written");
      }
      number = realOf(narrow);
    } else {
      std::memcpy(&number, object, sizeof number);
      if (!std::isfinite(number)) {
        return fail("a double that is NaN or infinite cannot be written");
      }
    }
    out = Value::real(number);
    return true;
  }

  bool writeEnum(TypeDesc const &type, void const *object, Value &out) {
    std::uint64_t const bits = loadBits(object, type.bytes);
    std::int64_t const number = type.isSigned ? signExtend(bits, type.bytes) : static_cast<std::int64_t>(bits);
    EnumDesc const &enumeration = type.enumeration();
    for (EnumValue const &entry : enumeration.values) {
      if (entry.value == number) {
        out = Value::string(std::string(entry.name));
        return true;
      }
    }
    return fail(std::format("the value {} of the enum {} has no name", number, enumeration.name));
  }

  bool writeStruct(TypeDesc const &type, void const *object, Value &out) {
    StructDesc const &desc = type.structure();
    Value::Object members;
    if (options_.versions) {
      members.add(std::string(versionKey), Value::integer(desc.version));
    }
    std::size_t const pathLength = path_.size();
    for (FieldDesc const &field : desc.fields) {
      appendPathKey(path_, field.name);
      Value child;
      bool const ok = write(field.type(), static_cast<char const *>(object) + field.offset, child);
      path_.resize(pathLength);
      if (!ok) {
        return false;
      }
      members.add(std::string(field.name), std::move(child));
    }
    out = Value::object(std::move(members));
    return true;
  }

  bool writeSequence(TypeDesc const &type, void const *object, Value &out) {
    SequenceOps const &ops = *type.sequence;
    TypeDesc const &element = type.element();
    std::size_t const count = ops.size(object);
    Value::Array elements;
    elements.reserve(count);
    std::size_t const pathLength = path_.size();
    for (std::size_t i = 0; i < count; ++i) {
      appendPathIndex(path_, i);
      Value child;
      bool const ok = write(element, ops.at(object, i), child);
      path_.resize(pathLength);
      if (!ok) {
        return false;
      }
      elements.push_back(std::move(child));
    }
    out = Value::array(std::move(elements));
    return true;
  }

  bool writeFixedArray(TypeDesc const &type, void const *object, Value &out) {
    TypeDesc const &element = type.element();
    Value::Array elements;
    elements.reserve(type.count);
    std::size_t const pathLength = path_.size();
    for (std::size_t i = 0; i < type.count; ++i) {
      appendPathIndex(path_, i);
      Value child;
      bool const ok = write(element, static_cast<char const *>(object) + i * element.size, child);
      path_.resize(pathLength);
      if (!ok) {
        return false;
      }
      elements.push_back(std::move(child));
    }
    out = Value::array(std::move(elements));
    return true;
  }

  bool writeMap(TypeDesc const &type, void const *object, Value &out) {
    struct Context {
      ObjectWriter *writer;
      TypeDesc const *element;
      Value::Object members;
      bool ok = true;
    } context{this, &type.element(), {}, true};
    type.map->forEach(object, &context, [](void *raw, std::string const &key, void const *entry) {
      auto &state = *static_cast<Context *>(raw);
      if (!state.ok) {
        return;
      }
      std::size_t const pathLength = state.writer->path_.size();
      appendPathKey(state.writer->path_, key);
      Value child;
      state.ok = state.writer->write(*state.element, entry, child);
      state.writer->path_.resize(pathLength);
      if (state.ok) {
        state.members.add(key, std::move(child));
      }
    });
    if (!context.ok) {
      return false;
    }
    out = Value::object(std::move(context.members));
    return true;
  }

  WriteOptions options_;
  std::string path_ = "$";
  std::size_t depth_ = 0;
  std::optional<Issue> failure_;
};

} // namespace

ReadReport readObject(TypeDesc const &type, void *object, Value const &value, ReadOptions const &options) {
  return Reader(options).run(type, object, value);
}

std::expected<Value, Issue> writeObject(TypeDesc const &type, void const *object, WriteOptions const &options) {
  return ObjectWriter(options).run(type, object);
}

} // namespace serialization
