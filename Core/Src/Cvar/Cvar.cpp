#include "Cvar/Cvar.hpp"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <format>

#include "Assert/Assert.hpp"
#include "Logging/Log.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Utf8.hpp"

namespace cvar {

using serialization::Issue;
using serialization::Kind;
using serialization::Severity;
using serialization::TypeDesc;
using serialization::Value;

namespace {

logging::Channel const channel{"cvar"};

/** The version of the document layout (`"$version"`). */
constexpr std::int64_t documentVersion = 1;

/** Integer bounds below this are exact as doubles, and a value beyond it is outside any such bound. */
constexpr double exactIntegerLimit = 9007199254740992.0; // 2^53

constexpr std::size_t index(Layer layer) noexcept { return static_cast<std::size_t>(layer); }

bool isNameChar(char c) noexcept { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

/** `area.name`: two or more segments of lower case letters, digits and `_`, each starting with a letter. */
bool validName(std::string_view name) noexcept {
  if (name.size() < 3 || name.size() > 96) {
    return false;
  }
  std::size_t segments = 0;
  std::size_t start = 0;
  while (start <= name.size()) {
    std::size_t end = name.find('.', start);
    if (end == std::string_view::npos) {
      end = name.size();
    }
    std::string_view const segment = name.substr(start, end - start);
    if (segment.empty() || segment.front() < 'a' || segment.front() > 'z') {
      return false;
    }
    if (!std::all_of(segment.begin(), segment.end(), isNameChar)) {
      return false;
    }
    ++segments;
    start = end + 1;
  }
  return segments >= 2;
}

std::string_view trim(std::string_view text) noexcept {
  auto const space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
  while (!text.empty() && space(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && space(text.back())) {
    text.remove_suffix(1);
  }
  return text;
}

std::string typeText(TypeDesc const &type) {
  switch (type.kind) {
  case Kind::Bool:
    return "bool";
  case Kind::Int:
    return std::format("int{}", type.bytes * 8);
  case Kind::UInt:
    return std::format("uint{}", type.bytes * 8);
  case Kind::Float:
    return type.bytes == 4 ? "float" : "double";
  case Kind::String:
    return "string";
  case Kind::Enum:
    return std::format("enum {}", std::string(type.enumeration().name));
  case Kind::FixedArray:
    return std::format("{}[{}]", typeText(type.element()), type.count);
  default:
    return "?";
  }
}

std::optional<double> numberAt(TypeDesc const &type, void const *where) {
  auto const load = [where]<class N>() {
    N number{};
    std::memcpy(&number, where, sizeof(N));
    return static_cast<double>(number);
  };
  switch (type.kind) {
  case Kind::Int:
    switch (type.bytes) {
    case 1:
      return load.operator()<std::int8_t>();
    case 2:
      return load.operator()<std::int16_t>();
    case 4:
      return load.operator()<std::int32_t>();
    default:
      return load.operator()<std::int64_t>();
    }
  case Kind::UInt:
    switch (type.bytes) {
    case 1:
      return load.operator()<std::uint8_t>();
    case 2:
      return load.operator()<std::uint16_t>();
    case 4:
      return load.operator()<std::uint32_t>();
    default:
      return load.operator()<std::uint64_t>();
    }
  case Kind::Float:
    return type.bytes == 4 ? load.operator()<float>() : load.operator()<double>();
  default:
    return std::nullopt;
  }
}

/** Why the number, or a component of the vector, is outside the range; empty if it is inside. */
std::optional<std::string> rangeError(TypeDesc const &type, void const *where, Range range) {
  if (type.kind == Kind::FixedArray) {
    TypeDesc const &element = type.element();
    for (std::uint32_t i = 0; i < type.count; ++i) {
      std::optional<std::string> error =
          rangeError(element, static_cast<char const *>(where) + std::size_t{i} * element.size, range);
      if (error) {
        return std::format("component {}: {}", i, *error);
      }
    }
    return std::nullopt;
  }
  std::optional<double> const number = numberAt(type, where);
  if (!number || (*number >= range.minimum && *number <= range.maximum)) {
    return std::nullopt;
  }
  return std::format("{} is outside the range {} to {}", formatNumber(*number), formatNumber(range.minimum),
                     formatNumber(range.maximum));
}

/** A value as the text `set` reads back: an enum by its name, a string in quotes, the rest as compact JSON. */
std::string formatValue(TypeDesc const &type, Value const &value) {
  if (type.kind == Kind::Enum) {
    if (std::string const *name = value.asString()) {
      return *name;
    }
  }
  std::expected<std::string, Issue> text = serialization::writeJson(value, serialization::JsonStyle{.pretty = false});
  return text ? std::move(*text) : std::string("?");
}

/** Text typed by a person or found in the environment, made into the `Value` the typed reader will check. */
std::expected<Value, std::string> parseText(TypeDesc const &type, std::string_view text) {
  std::string_view const body = trim(text);
  bool const quoted = !body.empty() && body.front() == '"';
  switch (type.kind) {
  case Kind::Bool:
    if (body == "true" || body == "1") {
      return Value::boolean(true);
    }
    if (body == "false" || body == "0") {
      return Value::boolean(false);
    }
    return std::unexpected(std::format("expected true or false, found \"{}\"", std::string(body)));
  case Kind::String:
  case Kind::Enum:
    if (quoted) {
      std::expected<Value, Issue> parsed = serialization::parseJson(body);
      if (!parsed || !parsed->isString()) {
        return std::unexpected("a text in quotes must be one whole JSON string");
      }
      return std::move(*parsed);
    }
    if (type.kind == Kind::String) {
      if (text.size() > maxStringBytes) {
        return std::unexpected(std::format("the text is {} bytes; at most {} are kept", text.size(), maxStringBytes));
      }
      if (!serialization::isValidUtf8(text) || text.find('\0') != std::string_view::npos) {
        return std::unexpected("the text is not valid UTF-8 without NUL");
      }
      return Value::string(std::string(text));
    }
    return Value::string(std::string(body));
  default: {
    // A number or a vector: JSON; what is not JSON goes on as a string, and the typed reader says what it expected.
    std::expected<Value, Issue> parsed = serialization::parseJson(body);
    if (parsed) {
      return std::move(*parsed);
    }
    return Value::string(std::string(body));
  }
  }
}

} // namespace

std::string_view layerName(Layer layer) noexcept {
  switch (layer) {
  case Layer::Default:
    return "default";
  case Layer::Base:
    return "base";
  case Layer::User:
    return "user";
  case Layer::Override:
    return "command line";
  }
  return "?";
}

std::string formatNumber(double value) {
  if (value > -exactIntegerLimit && value < exactIntegerLimit) {
    auto const whole = static_cast<std::int64_t>(value);
    if (static_cast<double>(whole) == value) {
      return std::format("{}", whole);
    }
  }
  return std::format("{}", value);
}

void Report::add(std::string line) {
  ++errors;
  if (lines.size() < maxLines) {
    lines.push_back(std::move(line));
  } else {
    ++suppressed;
  }
}

// ---- The entries ----------------------------------------------------------------------------------------------------

struct Registry::Entry {
  std::string name;
  TypeDesc const *type = nullptr;
  Meta meta;
  std::unique_ptr<detail::StorageBase> storage;
  Value defaultValue;
  /** What each layer holds, as the canonical `Value` of the type (validated when it came in); `Default` is not used. */
  std::optional<Value> layers[layerCount];
  /** What the layers say now. */
  Value wanted;
  /** What the handles read. Equal to `wanted` except for a restart cvar after start-up. */
  Value active;
};

Registry::Registry(events::EventBus *bus) : bus_(bus), owner_(std::this_thread::get_id()) {}

Registry::~Registry() = default;

void Registry::assertOwner() const {
  ENGINE_ASSERT(std::this_thread::get_id() == owner_, "a cvar registry is used from the thread that made it");
}

Registry::Entry *Registry::lookup(std::string_view name) const {
  auto const found = entries_.find(name);
  return found == entries_.end() ? nullptr : found->second.get();
}

void Registry::loadStaging(Entry &entry, Value const &value) const {
  entry.storage->stageDefault();
  serialization::ReadReport const report = serialization::readObject(*entry.type, entry.storage->staging(), value);
  ENGINE_ASSERT(report.ok(), "a value that was checked when it came in is read again");
  static_cast<void>(report);
}

std::expected<Value, std::string> Registry::validate(Entry &entry, Value const &input) const {
  entry.storage->stageDefault();
  serialization::ReadReport const report = serialization::readObject(*entry.type, entry.storage->staging(), input);
  if (!report.ok()) {
    for (Issue const &issue : report.issues) {
      if (issue.severity == Severity::Error) {
        bool const root = issue.path.empty() || issue.path == "$";
        return std::unexpected(root ? issue.message : std::format("{}: {}", issue.path, issue.message));
      }
    }
    return std::unexpected("the value cannot be read");
  }
  if (entry.meta.range) {
    if (std::optional<std::string> error = rangeError(*entry.type, entry.storage->staging(), *entry.meta.range)) {
      return std::unexpected(std::move(*error));
    }
  }
  if (entry.type->kind == Kind::String) {
    if (std::string const *text = input.asString(); text != nullptr && text->size() > maxStringBytes) {
      return std::unexpected(std::format("the text is {} bytes; at most {} are kept", text->size(), maxStringBytes));
    }
  }
  std::expected<Value, Issue> canonical = serialization::writeObject(*entry.type, entry.storage->staging());
  if (!canonical) {
    return std::unexpected(canonical.error().message);
  }
  return std::move(*canonical);
}

Registry::Change Registry::recompute(Entry &entry) {
  Value const *effective = &entry.defaultValue;
  for (std::size_t layer = layerCount - 1; layer > index(Layer::Default); --layer) {
    if (entry.layers[layer]) {
      effective = &*entry.layers[layer];
      break;
    }
  }
  bool const frozen = started_ && entry.meta.restart;
  Change change;
  if (!(*effective == entry.wanted)) {
    entry.wanted = *effective;
    change.changed = true;
    if (!frozen) {
      loadStaging(entry, entry.wanted);
      entry.storage->publish();
      entry.active = entry.wanted;
    }
  }
  change.pendingRestart = frozen && !(entry.wanted == entry.active);
  return change;
}

void Registry::announce(Entry const &entry, Change change) {
  if (change.changed && bus_ != nullptr) {
    bus_->publish(Changed{entry.name, change.pendingRestart});
  }
}

// ---- Defining -------------------------------------------------------------------------------------------------------

Registry::Defined Registry::defineErased(std::string_view name, TypeDesc const &type,
                                         std::unique_ptr<detail::StorageBase> storage, Meta meta) {
  assertOwner();
  bool const nameOk = validName(name);
  ENGINE_CHECK(nameOk, std::format("\"{}\" is not a cvar name: area.name, in lower case letters, digits and _",
                                   std::string(name)));
  if (!nameOk) {
    return {};
  }
  std::expected<Value, Issue> defaultValue = serialization::writeObject(type, storage->staging());
  bool const defaultOk = defaultValue.has_value();
  ENGINE_CHECK(defaultOk,
               std::format("the default of {} cannot be written (a NaN or an infinity?)", std::string(name)));
  if (!defaultOk) {
    return {};
  }

  if (auto const existing = entries_.find(name); existing != entries_.end()) {
    Entry const &entry = *existing->second;
    bool const sameType = entry.type == &type;
    ENGINE_CHECK(sameType, std::format("{} is defined again with another type", std::string(name)));
    if (!sameType) {
      return {};
    }
    if (!(entry.defaultValue == *defaultValue)) {
      logging::warning(channel, "{} is defined again with another default; the first one stays", std::string(name));
    }
    return {entry.storage.get(), entry.name};
  }

  if (meta.range) {
    bool const integer = type.kind == Kind::Int || type.kind == Kind::UInt ||
                         (type.kind == Kind::FixedArray && type.element().kind != Kind::Float);
    static_cast<void>(integer);
    ENGINE_ASSERT(meta.range->minimum <= meta.range->maximum, "the range of a cvar is empty");
    ENGINE_ASSERT(!integer || (meta.range->minimum > -exactIntegerLimit && meta.range->maximum < exactIntegerLimit),
                  "the bounds of an integer cvar's range must be below 2^53");
  }
  if (meta.range) {
    std::optional<std::string> error = rangeError(type, storage->staging(), *meta.range);
    ENGINE_ASSERT(!error, std::format("the default of {} is outside its range", std::string(name)));
  }

  auto entry = std::make_unique<Entry>();
  entry->name = std::string(name);
  entry->type = &type;
  entry->meta = std::move(meta);
  entry->storage = std::move(storage);
  entry->defaultValue = *defaultValue;
  entry->wanted = *defaultValue;
  entry->active = *defaultValue;

  // Values that came before the definition: files read at start-up, the command line.
  for (std::size_t layer = index(Layer::Base); layer < layerCount; ++layer) {
    auto const pending = pending_[layer].find(entry->name);
    if (pending == pending_[layer].end()) {
      continue;
    }
    std::expected<Value, std::string> canonical = entry->meta.readOnly
                                                      ? std::unexpected(std::string("it is read only"))
                                                      : validate(*entry, pending->second);
    if (canonical) {
      entry->layers[layer] = std::move(*canonical);
    } else {
      logging::warning(channel, "{}: {}: {}", layerName(static_cast<Layer>(layer)), entry->name, canonical.error());
    }
    pending_[layer].erase(pending);
  }
  if (auto const pending = pendingText_.find(entry->name); pending != pendingText_.end()) {
    std::expected<Value, std::string> value = parseText(type, pending->second);
    std::expected<Value, std::string> canonical =
        entry->meta.readOnly ? std::unexpected(std::string("it is read only"))
        : value              ? validate(*entry, *value)
                             : std::unexpected(std::move(value.error()));
    if (canonical) {
      entry->layers[index(Layer::Override)] = std::move(*canonical);
    } else {
      logging::warning(channel, "{}: {}: {}", layerName(Layer::Override), entry->name, canonical.error());
    }
    pendingText_.erase(pending);
  }

  // The first value in use is the one the layers say, restart cvar or not: nothing has read the default yet.
  Value const *effective = &entry->defaultValue;
  for (std::size_t layer = layerCount - 1; layer > index(Layer::Default); --layer) {
    if (entry->layers[layer]) {
      effective = &*entry->layers[layer];
      break;
    }
  }
  if (!(*effective == entry->defaultValue)) {
    entry->wanted = *effective;
    entry->active = *effective;
    loadStaging(*entry, *effective);
    entry->storage->publish();
  }

  Entry &stored = *entries_.emplace(entry->name, std::move(entry)).first->second;
  return {stored.storage.get(), stored.name};
}

Registry::Defined Registry::findErased(std::string_view name, TypeDesc const &type) const {
  Entry const *entry = lookup(name);
  if (entry == nullptr || entry->type != &type) {
    return {};
  }
  return {entry->storage.get(), entry->name};
}

// ---- By text --------------------------------------------------------------------------------------------------------

std::expected<bool, std::string> Registry::setEntry(Entry &entry, std::string_view text, Layer layer) {
  if (entry.meta.readOnly) {
    return std::unexpected(std::format("{} is read only", entry.name));
  }
  std::expected<Value, std::string> value = parseText(*entry.type, text);
  if (!value) {
    return std::unexpected(std::format("{}: {}", entry.name, value.error()));
  }
  std::expected<Value, std::string> canonical = validate(entry, *value);
  if (!canonical) {
    return std::unexpected(std::format("{}: {}", entry.name, canonical.error()));
  }
  entry.layers[index(layer)] = std::move(*canonical);
  Change const change = recompute(entry);
  announce(entry, change);
  logging::debug(channel, "{}: {} = {}", layerName(layer), entry.name,
                 formatValue(*entry.type, *entry.layers[index(layer)]));
  return change.changed;
}

std::expected<bool, std::string> Registry::set(std::string_view name, std::string_view text, Layer layer) {
  assertOwner();
  ENGINE_ASSERT(layer != Layer::Default, "the default layer is the one in code: nothing is set in it");
  if (layer == Layer::Default) {
    return std::unexpected("the default layer cannot be set");
  }
  Entry *entry = lookup(name);
  if (entry == nullptr) {
    return std::unexpected(std::format("there is no cvar named {}", std::string(name)));
  }
  return setEntry(*entry, text, layer);
}

std::expected<bool, std::string> Registry::reset(std::string_view name, Layer layer) {
  assertOwner();
  ENGINE_ASSERT(layer != Layer::Default, "the default layer is the one in code: nothing is reset in it");
  if (layer == Layer::Default) {
    return std::unexpected("the default layer cannot be reset");
  }
  Entry *entry = lookup(name);
  if (entry == nullptr) {
    return std::unexpected(std::format("there is no cvar named {}", std::string(name)));
  }
  if (!entry->layers[index(layer)]) {
    return false;
  }
  entry->layers[index(layer)].reset();
  Change const change = recompute(*entry);
  announce(*entry, change);
  logging::debug(channel, "{}: {} reset", layerName(layer), entry->name);
  return change.changed;
}

std::expected<std::string, std::string> Registry::get(std::string_view name) const {
  assertOwner();
  Entry const *entry = lookup(name);
  if (entry == nullptr) {
    return std::unexpected(std::format("there is no cvar named {}", std::string(name)));
  }
  return formatValue(*entry->type, entry->active);
}

std::optional<Info> Registry::info(std::string_view name) const {
  assertOwner();
  Entry const *entry = lookup(name);
  if (entry == nullptr) {
    return std::nullopt;
  }
  Info info;
  info.name = entry->name;
  info.type = typeText(*entry->type);
  info.value = formatValue(*entry->type, entry->active);
  info.wanted = formatValue(*entry->type, entry->wanted);
  info.defaultValue = formatValue(*entry->type, entry->defaultValue);
  if (entry->type->kind == Kind::Enum) {
    for (serialization::EnumValue const &value : entry->type->enumeration().values) {
      info.choices.emplace_back(value.name);
    }
  }
  info.meta = entry->meta;
  for (std::size_t layer = layerCount - 1; layer > index(Layer::Default); --layer) {
    if (entry->layers[layer]) {
      info.source = static_cast<Layer>(layer);
      break;
    }
  }
  info.pendingRestart = !(entry->wanted == entry->active);
  return info;
}

std::vector<std::string> Registry::names(std::string_view prefix, bool includeHidden) const {
  assertOwner();
  std::vector<std::string> names;
  for (auto const &[name, entry] : entries_) {
    if (name.starts_with(prefix) && (includeHidden || !entry->meta.hidden)) {
      names.push_back(name);
    }
  }
  return names;
}

// ---- Layers as files ------------------------------------------------------------------------------------------------

Report Registry::loadDocument(Layer layer, std::string_view text, LoadOptions const &options) {
  assertOwner();
  Report report;
  ENGINE_ASSERT(layer != Layer::Default, "the default layer is the one in code: no file is loaded into it");
  if (layer == Layer::Default) {
    report.add("the default layer cannot be loaded");
    return report;
  }

  auto const problem = [&](std::string const &key, Value const &where, std::string message) {
    Issue issue;
    issue.path = "$";
    serialization::appendPathKey(issue.path, key);
    issue.offset = where.offset() == Value::noOffset ? Issue::noOffset : where.offset();
    issue.message = std::move(message);
    report.add(serialization::format(issue, options.file, text));
  };

  std::expected<Value, Issue> parsed = serialization::parseJson(text, options.limits);
  if (!parsed) {
    report.add(serialization::format(parsed.error(), options.file, text));
    return report;
  }
  Value::Object *root = parsed->asObject();
  if (root == nullptr) {
    Issue issue;
    issue.offset = parsed->offset() == Value::noOffset ? Issue::noOffset : parsed->offset();
    issue.message = "the document must be an object of \"name\": value";
    report.add(serialization::format(issue, options.file, text));
    return report;
  }
  if (root->size() > options.maxEntries) {
    report.add(std::format("{}: {} names; at most {} are read", std::string(options.file), root->size(),
                           options.maxEntries));
    return report;
  }
  if (Value const *version = root->find("$version")) {
    std::optional<std::int64_t> const number = version->asInt64();
    if (!number || *number != documentVersion) {
      problem("$version", *version, std::format("this build reads version {} of this document", documentVersion));
      return report;
    }
  }

  std::map<std::string, Value, std::less<>> kept;     // the names no cvar has yet
  std::map<std::string, Value, std::less<>> assigned; // the values for cvars that exist, as they will be held
  for (std::size_t i = 0; i < root->size(); ++i) {
    std::string const &key = root->key(i);
    Value &value = root->value(i);
    if (key.starts_with('$')) {
      continue;
    }
    if (!options.onlyPrefix.empty() && !key.starts_with(options.onlyPrefix)) {
      problem(key, value,
              std::format("only names that start with \"{}\" may be set here", std::string(options.onlyPrefix)));
      continue;
    }
    if (!validName(key)) {
      problem(key, value, "this is not a cvar name: area.name, in lower case letters, digits and _");
      continue;
    }
    Entry *entry = lookup(key);
    if (entry == nullptr) {
      kept.emplace(key, std::move(value));
      continue;
    }
    if (entry->meta.readOnly) {
      problem(key, value, "it is read only");
      continue;
    }
    std::expected<Value, std::string> canonical = validate(*entry, value);
    if (!canonical) {
      problem(key, value, std::move(canonical.error()));
      continue;
    }
    assigned.emplace(key, std::move(*canonical));
  }

  pending_[index(layer)] = std::move(kept);
  if (layer == Layer::Override) {
    pendingText_.clear();
  }
  for (auto const &[name, entry] : entries_) {
    std::optional<Value> next;
    if (auto const found = assigned.find(name); found != assigned.end()) {
      next = std::move(found->second);
    }
    if (entry->layers[index(layer)] == next) {
      continue;
    }
    entry->layers[index(layer)] = std::move(next);
    announce(*entry, recompute(*entry));
  }
  logging::debug(channel, "{}: {} read: {} cvars, {} names kept for later, {} errors", layerName(layer),
                 std::string(options.file), assigned.size(), pending_[index(layer)].size(), report.errors);
  return report;
}

std::string Registry::dumpLayer(Layer layer) const {
  assertOwner();
  ENGINE_ASSERT(layer != Layer::Default, "the default layer is the one in code: it is not a file");
  std::map<std::string, Value, std::less<>> items;
  if (layer != Layer::Default) {
    for (auto const &[name, entry] : entries_) {
      if (!entry->meta.saved || !entry->layers[index(layer)]) {
        continue;
      }
      Value const *below = &entry->defaultValue;
      for (std::size_t lower = index(layer) - 1; lower > index(Layer::Default); --lower) {
        if (entry->layers[lower]) {
          below = &*entry->layers[lower];
          break;
        }
      }
      if (!(*entry->layers[index(layer)] == *below)) {
        items.emplace(name, *entry->layers[index(layer)]);
      }
    }
    for (auto const &[name, value] : pending_[index(layer)]) {
      items.emplace(name, value);
    }
  }
  Value::Object document;
  document.add("$version", Value::integer(documentVersion));
  for (auto &[name, value] : items) {
    document.add(name, std::move(value));
  }
  std::expected<std::string, Issue> text = serialization::writeJson(Value::object(std::move(document)));
  ENGINE_CHECK(text.has_value(), "a cvar document cannot be written");
  return text ? std::move(*text) : std::string("{}");
}

Report Registry::applyAssignments(std::string_view assignments) {
  assertOwner();
  Report report;
  // Split on `;`, except inside a JSON string in quotes.
  std::vector<std::string_view> parts;
  bool inQuotes = false;
  std::size_t start = 0;
  for (std::size_t i = 0; i < assignments.size(); ++i) {
    char const c = assignments[i];
    if (inQuotes && c == '\\') {
      ++i;
    } else if (c == '"') {
      inQuotes = !inQuotes;
    } else if (c == ';' && !inQuotes) {
      parts.push_back(assignments.substr(start, i - start));
      start = i + 1;
    }
  }
  parts.push_back(assignments.substr(start));

  for (std::string_view const part : parts) {
    if (trim(part).empty()) {
      continue;
    }
    std::size_t const equals = part.find('=');
    if (equals == std::string_view::npos) {
      report.add(std::format("\"{}\": expected name=value", std::string(trim(part))));
      continue;
    }
    std::string_view const name = trim(part.substr(0, equals));
    std::string_view const text = trim(part.substr(equals + 1));
    if (!validName(name)) {
      report.add(std::format("\"{}\" is not a cvar name: area.name, in lower case letters, digits and _",
                             std::string(name)));
      continue;
    }
    if (Entry *entry = lookup(name)) {
      if (std::expected<bool, std::string> result = setEntry(*entry, text, Layer::Override); !result) {
        report.add(std::move(result.error()));
      }
    } else if (pendingText_.size() < LoadOptions{}.maxEntries || pendingText_.contains(name)) {
      pendingText_.insert_or_assign(std::string(name), std::string(text));
    } else {
      report.add(std::format("{}: too many names for cvars that are not defined", std::string(name)));
    }
  }
  return report;
}

Report Registry::applyEnvironment(char const *variable) {
  char const *text = std::getenv(variable);
  if (text == nullptr) {
    return {};
  }
  return applyAssignments(text);
}

std::vector<std::string> Registry::undefinedNames(Layer layer) const {
  assertOwner();
  std::vector<std::string> names;
  if (layer == Layer::Default) {
    return names;
  }
  for (auto const &[name, value] : pending_[index(layer)]) {
    names.push_back(name);
  }
  if (layer == Layer::Override) {
    for (auto const &[name, text] : pendingText_) {
      names.push_back(name);
    }
    std::sort(names.begin(), names.end());
  }
  return names;
}

} // namespace cvar
