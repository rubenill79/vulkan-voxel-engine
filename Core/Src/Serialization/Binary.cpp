#include "Serialization/Binary.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <unordered_map>
#include <utility>

#include "Internal.hpp"
#include "Serialization/Utf8.hpp"

namespace serialization {

namespace {

using detail::isValidTypeName;
using detail::loadBits;
using detail::maximumOf;
using detail::minimumOf;
using detail::signExtend;
using detail::unsignedMaximumOf;

/** The reader is recursive; this is how deep it may go whatever the limits say. */
constexpr std::size_t hardMaxDepth = 256;

/** How many names to show of a name that is wrong. */
constexpr std::size_t maxShownName = 40;

/** The tag byte of a type in the schema. These numbers are the file format: never change one. */
enum class Tag : std::uint8_t {
  Bool = 0,
  Int = 1,
  UInt = 2,
  Float = 3,
  String = 4,
  Enum = 5,
  Struct = 6,
  Sequence = 7,
  FixedArray = 8,
  Optional = 9,
  Map = 10,
  Entity = 11,
  Asset = 12,
  Blob = 13,
  Last = Blob,
};

bool validIntegerWidth(unsigned bytes) noexcept { return bytes == 1 || bytes == 2 || bytes == 4 || bytes == 8; }

bool validFloatWidth(unsigned bytes) noexcept { return bytes == 4 || bytes == 8; }

/** Why a string cannot be in a document (it is not UTF-8, or it has a NUL), or nothing if it can. */
std::optional<std::string> textProblem(std::string_view text) {
  if (std::size_t const bad = firstInvalidUtf8(text); bad != std::string_view::npos) {
    return std::format("the string is not valid UTF-8 (byte {})", bad);
  }
  if (!text.empty() && std::memchr(text.data(), 0, text.size()) != nullptr) {
    return "the string has a NUL (U+0000) in it, which a document cannot hold";
  }
  return std::nullopt;
}

/** Why a field name cannot be in a schema, or nothing if it can (the registry's rule, plus the text rule). */
std::optional<std::string> fieldNameProblem(std::string_view name) {
  if (name.empty() || name[0] == '$') {
    return "a field has an empty name or one that starts with '$' (those are the format's own)";
  }
  return textProblem(name);
}

/** One step down from the root, kept so that the path can be made when (and only when) something goes wrong. */
struct PathFrame {
  std::string_view key;
  std::size_t index = 0;
  bool isIndex = false;
};

std::string pathOf(std::vector<PathFrame> const &frames) {
  std::string path = "$";
  for (PathFrame const &frame : frames) {
    if (frame.isIndex) {
      appendPathIndex(path, frame.index);
    } else {
      appendPathKey(path, frame.key);
    }
  }
  return path;
}

// ---- Writing ----------------------------------------------------------------------------------------------------

class BinaryWriter {
public:
  explicit BinaryWriter(BinaryWriteOptions const &options) : options_(options) {}

  std::expected<std::vector<std::uint8_t>, Issue> run(TypeDesc const &root, void const *object) {
    if (!collect(root) || !checkSchema()) {
      return std::unexpected(std::move(*failure_));
    }
    out_.insert(out_.end(), binaryMagic.begin(), binaryMagic.end());
    putFixed(binaryFormatVersion, 2);
    putFixed(0, 2); // flags
    putFixed(0, 8); // the length of the body, set at the end
    if (!writeSchema() || !writeTypeExpr(root) || !write(root, object)) {
      return std::unexpected(std::move(*failure_));
    }
    std::uint64_t const body = out_.size() - binaryHeaderBytes;
    for (unsigned i = 0; i < 8; ++i) {
      out_[8 + i] = static_cast<std::uint8_t>(body >> (8 * i));
    }
    return std::move(out_);
  }

private:
  bool fail(std::string message) {
    if (!failure_) {
      Issue issue;
      issue.severity = Severity::Error;
      issue.path = frames_.empty() && !inValues_ ? std::string() : pathOf(frames_);
      issue.message = std::move(message);
      failure_ = std::move(issue);
    }
    return false;
  }

  // -- The bytes

  void put(std::uint8_t byte) { out_.push_back(byte); }

  void putFixed(std::uint64_t value, unsigned bytes) {
    for (unsigned i = 0; i < bytes; ++i) {
      out_.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
    }
  }

  void putVarint(std::uint64_t value) {
    while (value >= 0x80) {
      out_.push_back(static_cast<std::uint8_t>(value | 0x80));
      value >>= 7;
    }
    out_.push_back(static_cast<std::uint8_t>(value));
  }

  void putZigzag(std::int64_t value) {
    putVarint((static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63));
  }

  void putRaw(void const *data, std::size_t size) {
    auto const *bytes = static_cast<std::uint8_t const *>(data);
    out_.insert(out_.end(), bytes, bytes + size);
  }

  void putName(std::string_view name) {
    putVarint(name.size());
    putRaw(name.data(), name.size());
  }

  // -- The schema

  /** Find every struct and enum reachable from the type. */
  bool collect(TypeDesc const &type) {
    switch (type.kind) {
    case Kind::Struct: {
      StructDesc const &desc = type.structure();
      if (!seen_.insert(&desc).second) {
        return true;
      }
      structs_.push_back(&desc);
      for (FieldDesc const &field : desc.fields) {
        if (field.type == nullptr) {
          return fail(std::format("the field \"{}\" of {} has no type", field.name, desc.name));
        }
        if (!collect(field.type())) {
          return false;
        }
      }
      return true;
    }
    case Kind::Enum: {
      EnumDesc const &desc = type.enumeration();
      if (seen_.insert(&desc).second) {
        enums_.push_back(&desc);
      }
      return true;
    }
    case Kind::Sequence:
    case Kind::FixedArray:
    case Kind::Optional:
    case Kind::Map:
      return collect(type.element());
    default:
      return true;
    }
  }

  /** Put the types in name order and refuse a schema that the reader would refuse. */
  bool checkSchema() {
    std::ranges::sort(structs_, {}, &StructDesc::name);
    std::ranges::sort(enums_, {}, &EnumDesc::name);

    std::set<std::string_view> names;
    auto const checkName = [&](std::string_view name) {
      if (!isValidTypeName(name)) {
        return fail(std::format("\"{}\" is not a valid type name: it starts with a letter, holds only letters, digits "
                                "and _ . : -, and is at most 128 bytes",
                                name.substr(0, maxShownName)));
      }
      if (!names.insert(name).second) {
        return fail(std::format("the name \"{}\" is used by two different types", name));
      }
      return true;
    };

    for (std::size_t i = 0; i < enums_.size(); ++i) {
      EnumDesc const &desc = *enums_[i];
      if (!checkName(desc.name)) {
        return false;
      }
      std::set<std::string_view> valueNames;
      std::set<std::int64_t> numbers;
      for (EnumValue const &entry : desc.values) {
        if (entry.name.empty() || !valueNames.insert(entry.name).second) {
          return fail(std::format("a value name of the enum {} is empty or used twice: \"{}\"", desc.name,
                                  entry.name.substr(0, maxShownName)));
        }
        if (auto const problem = textProblem(entry.name)) {
          return fail(std::format("a value name of the enum {}: {}", desc.name, *problem));
        }
        if (!numbers.insert(entry.value).second) {
          return fail(std::format("two values of the enum {} have the number {}", desc.name, entry.value));
        }
      }
      enumIndex_.emplace(&desc, static_cast<std::uint32_t>(i));
    }
    for (std::size_t i = 0; i < structs_.size(); ++i) {
      StructDesc const &desc = *structs_[i];
      if (!checkName(desc.name)) {
        return false;
      }
      if (desc.version == 0) {
        return fail(std::format("the version of {} starts at 1", desc.name));
      }
      std::set<std::string_view> fieldNames;
      for (FieldDesc const &field : desc.fields) {
        if (auto const problem = fieldNameProblem(field.name)) {
          return fail(std::format("{}: {}", desc.name, *problem));
        }
        if (!fieldNames.insert(field.name).second) {
          return fail(std::format("the field name \"{}\" of {} is used twice", field.name, desc.name));
        }
      }
      structIndex_.emplace(&desc, static_cast<std::uint32_t>(i));
    }
    return true;
  }

  bool writeSchema() {
    putVarint(enums_.size());
    for (EnumDesc const *desc : enums_) {
      putName(desc->name);
      putVarint(desc->values.size());
      for (EnumValue const &entry : desc->values) {
        putName(entry.name);
        putZigzag(entry.value);
      }
    }
    putVarint(structs_.size());
    for (StructDesc const *desc : structs_) {
      putName(desc->name);
      putVarint(desc->version);
      putVarint(desc->fields.size());
      for (FieldDesc const &field : desc->fields) {
        putName(field.name);
        if (!writeTypeExpr(field.type())) {
          return false;
        }
      }
    }
    return true;
  }

  bool writeTypeExpr(TypeDesc const &type) {
    switch (type.kind) {
    case Kind::Bool:
      put(static_cast<std::uint8_t>(Tag::Bool));
      return true;
    case Kind::Int:
    case Kind::UInt:
      if (!validIntegerWidth(type.bytes)) {
        return fail(std::format("an integer of {} bytes cannot be written", type.bytes));
      }
      put(static_cast<std::uint8_t>(type.kind == Kind::Int ? Tag::Int : Tag::UInt));
      put(type.bytes);
      return true;
    case Kind::Float:
      if (!validFloatWidth(type.bytes)) {
        return fail(std::format("a float of {} bytes cannot be written", type.bytes));
      }
      put(static_cast<std::uint8_t>(Tag::Float));
      put(type.bytes);
      return true;
    case Kind::String:
      put(static_cast<std::uint8_t>(Tag::String));
      return true;
    case Kind::Enum:
      put(static_cast<std::uint8_t>(Tag::Enum));
      putVarint(enumIndex_.at(&type.enumeration()));
      return true;
    case Kind::Struct:
      put(static_cast<std::uint8_t>(Tag::Struct));
      putVarint(structIndex_.at(&type.structure()));
      return true;
    case Kind::Sequence:
      put(static_cast<std::uint8_t>(Tag::Sequence));
      return writeTypeExpr(type.element());
    case Kind::FixedArray:
      put(static_cast<std::uint8_t>(Tag::FixedArray));
      putVarint(type.count);
      return writeTypeExpr(type.element());
    case Kind::Optional:
      put(static_cast<std::uint8_t>(Tag::Optional));
      return writeTypeExpr(type.element());
    case Kind::Map:
      put(static_cast<std::uint8_t>(Tag::Map));
      return writeTypeExpr(type.element());
    case Kind::Entity:
      put(static_cast<std::uint8_t>(Tag::Entity));
      return true;
    case Kind::Asset:
      put(static_cast<std::uint8_t>(Tag::Asset));
      return true;
    case Kind::Blob:
      put(static_cast<std::uint8_t>(Tag::Blob));
      return true;
    }
    return fail("a type of a kind this format does not know");
  }

  // -- The values

  bool write(TypeDesc const &type, void const *object) {
    inValues_ = true;
    if (depth_ >= options_.maxDepth) {
      return fail(std::format("nested more than {} levels deep", options_.maxDepth));
    }
    ++depth_;
    bool const ok = writeKind(type, object);
    --depth_;
    return ok;
  }

  bool writeKind(TypeDesc const &type, void const *object) {
    switch (type.kind) {
    case Kind::Bool:
      put(*static_cast<bool const *>(object) ? 1 : 0);
      return true;
    case Kind::Int:
      putZigzag(signExtend(loadBits(object, type.bytes), type.bytes));
      return true;
    case Kind::UInt:
      putVarint(loadBits(object, type.bytes));
      return true;
    case Kind::Float:
      return writeFloat(type, object);
    case Kind::String:
      return writeString(*static_cast<std::string const *>(object));
    case Kind::Enum:
      return writeEnum(type, object);
    case Kind::Struct:
      return writeStruct(type, object);
    case Kind::Sequence:
      return writeSequence(type, object);
    case Kind::FixedArray:
      return writeFixedArray(type, object);
    case Kind::Optional: {
      OptionalOps const &ops = *type.optional;
      if (!ops.has(object)) {
        put(0);
        return true;
      }
      put(1);
      return write(type.element(), ops.get(object));
    }
    case Kind::Map:
      return writeMap(type, object);
    case Kind::Entity:
      return writeEntity(object);
    case Kind::Asset:
      return writeAsset(*static_cast<std::string const *>(object));
    case Kind::Blob: {
      BlobOps const &ops = *type.blob;
      std::size_t const size = ops.size(object);
      putVarint(size);
      if (size != 0) {
        putRaw(ops.data(object), size);
      }
      return true;
    }
    }
    return fail("a value of a kind this format does not know");
  }

  bool writeString(std::string_view text) {
    if (auto const problem = textProblem(text)) {
      return fail(*problem);
    }
    putName(text);
    return true;
  }

  bool writeFloat(TypeDesc const &type, void const *object) {
    if (type.bytes == 4) {
      float number = 0;
      std::memcpy(&number, object, sizeof number);
      if (!std::isfinite(number)) {
        return fail("a float that is NaN or infinite cannot be written");
      }
      putRaw(&number, sizeof number);
    } else {
      double number = 0;
      std::memcpy(&number, object, sizeof number);
      if (!std::isfinite(number)) {
        return fail("a double that is NaN or infinite cannot be written");
      }
      putRaw(&number, sizeof number);
    }
    return true;
  }

  bool writeEnum(TypeDesc const &type, void const *object) {
    std::uint64_t const bits = loadBits(object, type.bytes);
    std::int64_t const number = type.isSigned ? signExtend(bits, type.bytes) : static_cast<std::int64_t>(bits);
    EnumDesc const &enumeration = type.enumeration();
    for (EnumValue const &entry : enumeration.values) {
      if (entry.value == number) {
        putZigzag(number);
        return true;
      }
    }
    return fail(std::format("the value {} of the enum {} has no name", number, enumeration.name));
  }

  bool writeStruct(TypeDesc const &type, void const *object) {
    StructDesc const &desc = type.structure();
    for (FieldDesc const &field : desc.fields) {
      frames_.push_back({field.name});
      bool const ok = write(field.type(), static_cast<char const *>(object) + field.offset);
      frames_.pop_back();
      if (!ok) {
        return false;
      }
    }
    return true;
  }

  bool writeSequence(TypeDesc const &type, void const *object) {
    SequenceOps const &ops = *type.sequence;
    TypeDesc const &element = type.element();
    std::size_t const count = ops.size(object);
    putVarint(count);
    frames_.push_back({{}, 0, true});
    for (std::size_t i = 0; i < count; ++i) {
      frames_.back().index = i;
      if (!write(element, ops.at(object, i))) {
        return false;
      }
    }
    frames_.pop_back();
    return true;
  }

  bool writeFixedArray(TypeDesc const &type, void const *object) {
    TypeDesc const &element = type.element();
    frames_.push_back({{}, 0, true});
    for (std::size_t i = 0; i < type.count; ++i) {
      frames_.back().index = i;
      if (!write(element, static_cast<char const *>(object) + i * element.size)) {
        return false;
      }
    }
    frames_.pop_back();
    return true;
  }

  bool writeMap(TypeDesc const &type, void const *object) {
    struct Context {
      BinaryWriter *writer;
      TypeDesc const *element;
      std::string const *previous = nullptr;
      bool ok = true;
    } context{this, &type.element()};
    putVarint(type.map->size(object));
    type.map->forEach(object, &context, [](void *raw, std::string const &key, void const *entry) {
      auto &state = *static_cast<Context *>(raw);
      if (!state.ok) {
        return;
      }
      BinaryWriter &self = *state.writer;
      self.frames_.push_back({key});
      if (state.previous != nullptr && !(std::string_view(*state.previous) < std::string_view(key))) {
        state.ok = self.fail("the keys of a map must be in increasing byte order (a std::map with another comparison "
                             "cannot be written)");
      } else {
        state.ok = self.writeString(key) && self.write(*state.element, entry);
      }
      self.frames_.pop_back();
      state.previous = &key;
    });
    return context.ok;
  }

  bool writeEntity(void const *object) {
    std::uint64_t const handle = loadBits(object, 8);
    if (isNullEntity(handle)) {
      put(0);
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
    if (!*number) {
      put(0);
      return true;
    }
    if (**number == std::numeric_limits<std::uint64_t>::max()) {
      return fail("the number of the entity is too large to write");
    }
    putVarint(**number + 1);
    return true;
  }

  bool writeAsset(std::string const &path) {
    if (!path.empty() && options_.references != nullptr) {
      options_.references->noteAsset(path);
    }
    return writeString(path);
  }

  BinaryWriteOptions options_;
  std::vector<std::uint8_t> out_;
  std::vector<StructDesc const *> structs_;
  std::vector<EnumDesc const *> enums_;
  std::set<void const *> seen_;
  std::unordered_map<void const *, std::uint32_t> structIndex_;
  std::unordered_map<void const *, std::uint32_t> enumIndex_;
  std::vector<PathFrame> frames_;
  bool inValues_ = false;
  std::size_t depth_ = 0;
  std::optional<Issue> failure_;
};

// ---- Reading ----------------------------------------------------------------------------------------------------

class BinaryDecoder {
public:
  BinaryDecoder(std::span<std::uint8_t const> bytes, BinaryLimits const &limits)
      : bytes_(bytes), end_(bytes.size()), limits_(limits), maxDepth_(std::min(limits.maxDepth, hardMaxDepth)) {}

  std::expected<BinaryDocument, Issue> run() {
    if (!readHeader() || !readSchema()) {
      return std::unexpected(std::move(*failure_));
    }
    std::uint32_t root = 0;
    if (!readTypeExpr(0, root)) {
      return std::unexpected(std::move(*failure_));
    }
    inValues_ = true;
    BinaryDocument document;
    if (!readValue(root, document.value)) {
      return std::unexpected(std::move(*failure_));
    }
    if (pos_ != end_) {
      failAt(pos_, std::format("{} bytes follow the value", end_ - pos_));
      return std::unexpected(std::move(*failure_));
    }
    if (typeNodes_[root].tag == Tag::Struct) {
      document.rootType = std::string(structs_[typeNodes_[root].index].name);
    }
    return document;
  }

private:
  static constexpr std::uint32_t noNode = 0xffffffffu;

  /** A type of the schema. Nodes are numbered in the order they were read, and refer to each other by number. */
  struct TypeNode {
    Tag tag = Tag::Bool;
    std::uint8_t bytes = 0;
    /** An enum's or a struct's number, or a fixed array's length. */
    std::uint32_t index = 0;
    std::uint32_t element = noNode;
  };

  struct EnumInfo {
    std::string_view name;
    std::vector<std::pair<std::string_view, std::int64_t>> values;
  };

  struct FieldInfo {
    std::string_view name;
    std::uint32_t type = noNode;
  };

  struct StructInfo {
    std::string_view name;
    std::uint32_t version = 1;
    std::vector<FieldInfo> fields;
  };

  bool failAt(std::size_t offset, std::string message) {
    if (!failure_) {
      Issue issue;
      issue.severity = Severity::Error;
      issue.path = inValues_ ? pathOf(frames_) : std::string();
      issue.offset = offset;
      issue.message = std::move(message);
      failure_ = std::move(issue);
    }
    return false;
  }

  std::size_t remaining() const noexcept { return end_ - pos_; }

  /** What a value that starts at `offset` is told its place is (it is kept in 32 bits). */
  static std::uint32_t offsetOf(std::size_t offset) noexcept {
    return offset < Value::noOffset ? static_cast<std::uint32_t>(offset) : Value::noOffset;
  }

  // -- The bytes

  bool readByte(std::uint8_t &byte) {
    if (pos_ >= end_) {
      return failAt(pos_, "the document ends inside a value");
    }
    byte = bytes_[pos_++];
    return true;
  }

  bool readVarint(std::uint64_t &value) {
    std::size_t const start = pos_;
    value = 0;
    for (unsigned i = 0;; ++i) {
      if (pos_ >= end_) {
        return failAt(start, "the document ends inside a number");
      }
      std::uint8_t const byte = bytes_[pos_++];
      if (i == 9 && byte > 1) {
        return failAt(start, "a number is larger than 64 bits, or longer than 10 bytes");
      }
      value |= std::uint64_t{byte & 0x7Fu} << (7 * i);
      if ((byte & 0x80) == 0) {
        if (byte == 0 && i > 0) {
          return failAt(start, "a number is not in its shortest form");
        }
        return true;
      }
    }
  }

  bool readZigzag(std::int64_t &value) {
    std::uint64_t raw = 0;
    if (!readVarint(raw)) {
      return false;
    }
    value = static_cast<std::int64_t>(raw >> 1) ^ -static_cast<std::int64_t>(raw & 1);
    return true;
  }

  /** A varint length and that many bytes of UTF-8 without a NUL, as a view into the input. */
  bool readText(std::string_view &text, std::size_t maxBytes) {
    std::size_t const start = pos_;
    std::uint64_t length = 0;
    if (!readVarint(length)) {
      return false;
    }
    if (length > maxBytes) {
      return failAt(start, std::format("a string of {} bytes is over the limit of {}", length, maxBytes));
    }
    if (length > remaining()) {
      return failAt(start, "the document ends inside a string");
    }
    text = std::string_view(reinterpret_cast<char const *>(bytes_.data()) + pos_, static_cast<std::size_t>(length));
    if (std::size_t const bad = firstInvalidUtf8(text); bad != std::string_view::npos) {
      return failAt(pos_ + bad, std::format("the string is not valid UTF-8 (byte {} of it)", bad));
    }
    if (void const *nul = text.empty() ? nullptr : std::memchr(text.data(), 0, text.size()); nul != nullptr) {
      return failAt(pos_ + static_cast<std::size_t>(static_cast<char const *>(nul) - text.data()),
                    "the string has a NUL (U+0000) in it, which a document cannot hold");
    }
    pos_ += static_cast<std::size_t>(length);
    return true;
  }

  // -- The header and the schema

  bool readHeader() {
    if (bytes_.size() > limits_.maxInputBytes) {
      return failAt(0, std::format("the document is {} bytes, over the limit of {}", bytes_.size(),
                                   limits_.maxInputBytes));
    }
    if (bytes_.size() < binaryHeaderBytes) {
      return failAt(0, std::format("too short to be a binary document ({} bytes)", bytes_.size()));
    }
    if (std::memcmp(bytes_.data(), binaryMagic.data(), binaryMagic.size()) != 0) {
      return failAt(0, "not a binary document: it does not start with EBIN");
    }
    auto const fixed = [&](std::size_t at, unsigned count) {
      std::uint64_t value = 0;
      for (unsigned i = 0; i < count; ++i) {
        value |= std::uint64_t{bytes_[at + i]} << (8 * i);
      }
      return value;
    };
    std::uint64_t const version = fixed(4, 2);
    if (version == 0) {
      return failAt(4, "format version 0 does not exist");
    }
    if (version > binaryFormatVersion) {
      return failAt(4, std::format("the document is format version {}, newer than the {} this build reads", version,
                                   binaryFormatVersion));
    }
    if (std::uint64_t const flags = fixed(6, 2); flags != 0) {
      return failAt(6, std::format("the document has flags (0x{:x}) that this build does not know", flags));
    }
    std::uint64_t const body = fixed(8, 8);
    std::uint64_t const present = bytes_.size() - binaryHeaderBytes;
    if (body > present) {
      return failAt(8, std::format("the header says the body is {} bytes and only {} follow: the document is cut short",
                                   body, present));
    }
    if (body < present) {
      return failAt(8, std::format("the header says the body is {} bytes and {} follow", body, present));
    }
    pos_ = binaryHeaderBytes;
    return true;
  }

  bool readSchema() {
    std::uint64_t enumCount = 0;
    std::size_t start = pos_;
    if (!readVarint(enumCount)) {
      return false;
    }
    if (enumCount > limits_.maxTypes) {
      return failAt(start, std::format("{} enums are more than the limit of {} types", enumCount, limits_.maxTypes));
    }
    std::set<std::string_view> names;
    for (std::uint64_t i = 0; i < enumCount; ++i) {
      EnumInfo info;
      if (!readTypeName(info.name, i == 0 ? std::string_view() : enums_.back().name, i > 0, names) ||
          !readEnumValues(info)) {
        return false;
      }
      enums_.push_back(std::move(info));
    }

    start = pos_;
    std::uint64_t structCount = 0;
    if (!readVarint(structCount)) {
      return false;
    }
    if (structCount > limits_.maxTypes - enumCount) {
      return failAt(start, std::format("{} structs and {} enums are more than the limit of {} types", structCount,
                                       enumCount, limits_.maxTypes));
    }
    structCount_ = static_cast<std::size_t>(structCount);
    for (std::uint64_t i = 0; i < structCount; ++i) {
      StructInfo info;
      if (!readTypeName(info.name, i == 0 ? std::string_view() : structs_.back().name, i > 0, names) ||
          !readStructBody(info)) {
        return false;
      }
      structs_.push_back(std::move(info));
    }
    return true;
  }

  /** A type's name: valid, after the one before it in byte order, and not the name of any other type. */
  bool readTypeName(std::string_view &name, std::string_view previous, bool hasPrevious,
                    std::set<std::string_view> &names) {
    std::size_t const start = pos_;
    if (!readText(name, limits_.maxStringBytes)) {
      return false;
    }
    if (!isValidTypeName(name)) {
      return failAt(start, std::format("\"{}\" is not a valid type name", name.substr(0, maxShownName)));
    }
    if (hasPrevious && !(previous < name)) {
      return failAt(start, std::format("the types are listed in increasing name order, and \"{}\" is not after \"{}\"",
                                       name, previous));
    }
    if (!names.insert(name).second) {
      return failAt(start, std::format("the name \"{}\" is used by an enum and a struct", name));
    }
    return true;
  }

  bool readEnumValues(EnumInfo &info) {
    std::size_t const start = pos_;
    std::uint64_t count = 0;
    if (!readVarint(count)) {
      return false;
    }
    if (count > limits_.maxMembers) {
      return failAt(start, std::format("the enum {} has {} values, over the limit of {}", info.name, count,
                                       limits_.maxMembers));
    }
    std::set<std::string_view> valueNames;
    std::set<std::int64_t> numbers;
    for (std::uint64_t i = 0; i < count; ++i) {
      std::size_t const entryStart = pos_;
      std::string_view valueName;
      std::int64_t number = 0;
      if (!readText(valueName, limits_.maxStringBytes) || !readZigzag(number)) {
        return false;
      }
      if (valueName.empty() || !valueNames.insert(valueName).second) {
        return failAt(entryStart, std::format("a value name of the enum {} is empty or used twice", info.name));
      }
      if (!numbers.insert(number).second) {
        return failAt(entryStart, std::format("two values of the enum {} have the number {}", info.name, number));
      }
      info.values.emplace_back(valueName, number);
    }
    return true;
  }

  bool readStructBody(StructInfo &info) {
    std::size_t start = pos_;
    std::uint64_t version = 0;
    if (!readVarint(version)) {
      return false;
    }
    if (version == 0 || version > std::numeric_limits<std::uint32_t>::max()) {
      return failAt(start, std::format("the version of {} must be from 1 to 4294967295", info.name));
    }
    info.version = static_cast<std::uint32_t>(version);

    start = pos_;
    std::uint64_t count = 0;
    if (!readVarint(count)) {
      return false;
    }
    if (count > limits_.maxMembers) {
      return failAt(start, std::format("the struct {} has {} fields, over the limit of {}", info.name, count,
                                       limits_.maxMembers));
    }
    std::set<std::string_view> fieldNames;
    for (std::uint64_t i = 0; i < count; ++i) {
      FieldInfo field;
      std::size_t const fieldStart = pos_;
      if (!readText(field.name, limits_.maxStringBytes)) {
        return false;
      }
      if (auto const problem = fieldNameProblem(field.name)) {
        return failAt(fieldStart, std::format("{}: {}", info.name, *problem));
      }
      if (!fieldNames.insert(field.name).second) {
        return failAt(fieldStart, std::format("the field name \"{}\" of {} is used twice", field.name, info.name));
      }
      if (!readTypeExpr(0, field.type)) {
        return false;
      }
      info.fields.push_back(field);
    }
    return true;
  }

  bool readTypeExpr(std::size_t depth, std::uint32_t &node) {
    std::size_t const start = pos_;
    if (depth >= maxDepth_) {
      return failAt(start, std::format("a type nested more than {} levels deep", maxDepth_));
    }
    std::uint8_t tagByte = 0;
    if (!readByte(tagByte)) {
      return false;
    }
    if (tagByte > static_cast<std::uint8_t>(Tag::Last)) {
      return failAt(start, std::format("the type tag {} is not one this build knows", tagByte));
    }
    TypeNode made;
    made.tag = static_cast<Tag>(tagByte);
    switch (made.tag) {
    case Tag::Int:
    case Tag::UInt:
    case Tag::Float: {
      std::size_t const widthAt = pos_;
      if (!readByte(made.bytes)) {
        return false;
      }
      if (made.tag == Tag::Float ? !validFloatWidth(made.bytes) : !validIntegerWidth(made.bytes)) {
        return failAt(widthAt, std::format("a number of {} bytes is not one this format has", made.bytes));
      }
      break;
    }
    case Tag::Enum:
    case Tag::Struct: {
      std::uint64_t index = 0;
      if (!readVarint(index)) {
        return false;
      }
      std::size_t const known = made.tag == Tag::Enum ? enums_.size() : structCount_;
      if (index >= known) {
        return failAt(start, std::format("the type refers to {} number {}, and the schema has {}",
                                         made.tag == Tag::Enum ? "enum" : "struct", index, known));
      }
      made.index = static_cast<std::uint32_t>(index);
      break;
    }
    case Tag::FixedArray: {
      std::uint64_t count = 0;
      if (!readVarint(count)) {
        return false;
      }
      if (count > std::numeric_limits<std::uint32_t>::max()) {
        return failAt(start, std::format("a fixed array of {} elements is too long", count));
      }
      made.index = static_cast<std::uint32_t>(count);
      if (!readTypeExpr(depth + 1, made.element)) {
        return false;
      }
      break;
    }
    case Tag::Sequence:
    case Tag::Optional:
    case Tag::Map:
      if (!readTypeExpr(depth + 1, made.element)) {
        return false;
      }
      break;
    default:
      break;
    }
    node = static_cast<std::uint32_t>(typeNodes_.size());
    typeNodes_.push_back(made);
    return true;
  }

  // -- The values

  bool spendValue() {
    if (++valueCount_ > limits_.maxValues) {
      return failAt(pos_, std::format("the document holds more than {} values", limits_.maxValues));
    }
    return true;
  }

  bool readValue(std::uint32_t nodeIndex, Value &out) {
    if (depth_ >= maxDepth_) {
      return failAt(pos_, std::format("nested more than {} levels deep", maxDepth_));
    }
    if (!spendValue()) {
      return false;
    }
    ++depth_;
    std::size_t const start = pos_;
    bool const ok = readKind(typeNodes_[nodeIndex], out);
    --depth_;
    if (ok) {
      out.setOffset(offsetOf(start));
    }
    return ok;
  }

  bool readKind(TypeNode const &node, Value &out) {
    switch (node.tag) {
    case Tag::Bool: {
      std::uint8_t byte = 0;
      std::size_t const at = pos_;
      if (!readByte(byte)) {
        return false;
      }
      if (byte > 1) {
        return failAt(at, std::format("a bool is 0 or 1, and this is {}", byte));
      }
      out = Value::boolean(byte == 1);
      return true;
    }
    case Tag::Int: {
      std::size_t const at = pos_;
      std::int64_t number = 0;
      if (!readZigzag(number)) {
        return false;
      }
      if (number < minimumOf(node.bytes) || number > maximumOf(node.bytes)) {
        return failAt(at, std::format("the integer does not fit in {} bits (from {} to {})", 8 * node.bytes,
                                      minimumOf(node.bytes), maximumOf(node.bytes)));
      }
      out = Value::integer(number);
      return true;
    }
    case Tag::UInt: {
      std::size_t const at = pos_;
      std::uint64_t number = 0;
      if (!readVarint(number)) {
        return false;
      }
      if (number > unsignedMaximumOf(node.bytes)) {
        return failAt(at, std::format("the integer does not fit in {} unsigned bits (from 0 to {})", 8 * node.bytes,
                                      unsignedMaximumOf(node.bytes)));
      }
      out = Value::unsignedInteger(number);
      return true;
    }
    case Tag::Float:
      return readFloat(node, out);
    case Tag::String:
    case Tag::Asset:
      return readString(node.tag == Tag::Asset, out);
    case Tag::Enum:
      return readEnum(node, out);
    case Tag::Struct:
      return readStruct(node, out);
    case Tag::Sequence:
      return readSequence(node, out);
    case Tag::FixedArray:
      return readFixedArray(node, out);
    case Tag::Optional: {
      std::uint8_t flag = 0;
      std::size_t const at = pos_;
      if (!readByte(flag)) {
        return false;
      }
      if (flag > 1) {
        return failAt(at, std::format("the flag of an optional is 0 or 1, and this is {}", flag));
      }
      if (flag == 0) {
        out = Value();
        return true;
      }
      return readValue(node.element, out);
    }
    case Tag::Map:
      return readMap(node, out);
    case Tag::Entity: {
      std::uint64_t number = 0;
      if (!readVarint(number)) {
        return false;
      }
      out = number == 0 ? Value() : Value::unsignedInteger(number - 1);
      return true;
    }
    case Tag::Blob: {
      std::size_t const at = pos_;
      std::uint64_t length = 0;
      if (!readVarint(length)) {
        return false;
      }
      if (length > remaining()) {
        return failAt(at, std::format("a blob of {} bytes, and {} are left in the document", length, remaining()));
      }
      auto const first = bytes_.begin() + static_cast<std::ptrdiff_t>(pos_);
      out = Value::bytes(Value::Bytes(first, first + static_cast<std::ptrdiff_t>(length)));
      pos_ += static_cast<std::size_t>(length);
      return true;
    }
    }
    return failAt(pos_, "a type this build does not know");
  }

  bool readFloat(TypeNode const &node, Value &out) {
    if (remaining() < node.bytes) {
      return failAt(pos_, "the document ends inside a float");
    }
    std::size_t const at = pos_;
    if (node.bytes == 4) {
      float number = 0;
      std::memcpy(&number, bytes_.data() + pos_, sizeof number);
      pos_ += sizeof number;
      if (!std::isfinite(number)) {
        return failAt(at, "a float that is NaN or infinite");
      }
      out = Value::real(realOfFloat(number));
    } else {
      double number = 0;
      std::memcpy(&number, bytes_.data() + pos_, sizeof number);
      pos_ += sizeof number;
      if (!std::isfinite(number)) {
        return failAt(at, "a double that is NaN or infinite");
      }
      out = Value::real(number);
    }
    return true;
  }

  bool readString(bool isAsset, Value &out) {
    std::string_view text;
    if (!readText(text, limits_.maxStringBytes)) {
      return false;
    }
    out = isAsset && text.empty() ? Value() : Value::string(std::string(text));
    return true;
  }

  bool readEnum(TypeNode const &node, Value &out) {
    std::size_t const at = pos_;
    std::int64_t number = 0;
    if (!readZigzag(number)) {
      return false;
    }
    EnumInfo const &info = enums_[node.index];
    for (auto const &[name, value] : info.values) {
      if (value == number) {
        out = Value::string(std::string(name));
        return true;
      }
    }
    return failAt(at, std::format("the number {} is not a value of the enum {}", number, info.name));
  }

  bool readStruct(TypeNode const &node, Value &out) {
    StructInfo const &info = structs_[node.index];
    if (!spendValue()) { // the "$version" member
      return false;
    }
    Value::Object members;
    members.reserve(info.fields.size() + 1);
    members.add(std::string(versionKey), Value::integer(info.version));
    for (FieldInfo const &field : info.fields) {
      frames_.push_back({field.name});
      Value child;
      bool const ok = readValue(field.type, child);
      frames_.pop_back();
      if (!ok) {
        return false;
      }
      members.add(std::string(field.name), std::move(child));
    }
    out = Value::object(std::move(members));
    return true;
  }

  bool readElements(std::uint64_t count, std::uint32_t element, Value &out) {
    Value::Array elements;
    elements.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(count, 4096)));
    frames_.push_back({{}, 0, true});
    for (std::uint64_t i = 0; i < count; ++i) {
      frames_.back().index = static_cast<std::size_t>(i);
      Value child;
      if (!readValue(element, child)) {
        return false;
      }
      elements.push_back(std::move(child));
    }
    frames_.pop_back();
    out = Value::array(std::move(elements));
    return true;
  }

  bool readSequence(TypeNode const &node, Value &out) {
    std::uint64_t count = 0;
    if (!readVarint(count)) {
      return false;
    }
    return readElements(count, node.element, out);
  }

  bool readFixedArray(TypeNode const &node, Value &out) { return readElements(node.index, node.element, out); }

  bool readMap(TypeNode const &node, Value &out) {
    std::uint64_t count = 0;
    if (!readVarint(count)) {
      return false;
    }
    Value::Object members;
    members.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(count, 4096)));
    std::string_view previous;
    for (std::uint64_t i = 0; i < count; ++i) {
      std::size_t const keyAt = pos_;
      std::string_view key;
      if (!readText(key, limits_.maxStringBytes)) {
        return false;
      }
      frames_.push_back({key});
      if (i > 0 && !(previous < key)) {
        return failAt(keyAt, "the keys of a map are in increasing byte order, each once");
      }
      Value child;
      bool const ok = readValue(node.element, child);
      frames_.pop_back();
      if (!ok) {
        return false;
      }
      members.add(std::string(key), std::move(child));
      previous = key;
    }
    out = Value::object(std::move(members));
    return true;
  }

  std::span<std::uint8_t const> bytes_;
  std::size_t pos_ = 0;
  std::size_t end_;
  BinaryLimits limits_;
  std::size_t maxDepth_;
  std::vector<TypeNode> typeNodes_;
  std::vector<EnumInfo> enums_;
  std::vector<StructInfo> structs_;
  std::size_t structCount_ = 0;
  std::vector<PathFrame> frames_;
  bool inValues_ = false;
  std::size_t depth_ = 0;
  std::size_t valueCount_ = 0;
  std::optional<Issue> failure_;
};

} // namespace

std::expected<std::vector<std::uint8_t>, Issue> writeBinary(TypeDesc const &type, void const *object,
                                                            BinaryWriteOptions const &options) {
  return BinaryWriter(options).run(type, object);
}

std::expected<BinaryDocument, Issue> readBinary(std::span<std::uint8_t const> bytes, BinaryLimits const &limits) {
  return BinaryDecoder(bytes, limits).run();
}

std::expected<ReadReport, Issue> loadBinaryObject(TypeDesc const &type, void *object,
                                                  std::span<std::uint8_t const> bytes, BinaryLimits const &limits,
                                                  ReadOptions const &options) {
  std::expected<BinaryDocument, Issue> document = readBinary(bytes, limits);
  if (!document) {
    return std::unexpected(std::move(document.error()));
  }
  if (type.kind == Kind::Struct && !document->rootType.empty() && document->rootType != type.structure().name) {
    Issue issue;
    issue.severity = Severity::Error;
    issue.message = std::format("the document holds a {}, and a {} was asked for", document->rootType,
                                type.structure().name);
    return std::unexpected(std::move(issue));
  }
  return readObject(type, object, document->value, options);
}

std::string formatBinary(Issue const &issue, std::string_view file) {
  std::string out(file);
  if (issue.offset != Issue::noOffset) {
    out += out.empty() ? "" : ": ";
    out += std::format("byte {}", issue.offset);
  }
  if (!out.empty()) {
    out += ": ";
  }
  out += issue.severity == Severity::Warning ? "warning: " : "error: ";
  if (!issue.path.empty()) {
    out += issue.path;
    out += ": ";
  }
  out += issue.message;
  return out;
}

} // namespace serialization
