#include "Assets/Importers.hpp"

#include <cstring>
#include <format>
#include <utility>

#include "Logging/Log.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Registry.hpp"

namespace assets {

namespace {

logging::Channel const channel{"assets.import"};

/** Text as bytes in memory from `memory`. */
Bytes toBytes(std::string_view text, std::pmr::memory_resource &memory) {
  Bytes bytes{std::pmr::polymorphic_allocator<std::byte>(&memory)};
  bytes.resize(text.size());
  if (!text.empty()) {
    std::memcpy(bytes.data(), text.data(), text.size());
  }
  return bytes;
}

/** Compact JSON of a value, or why it cannot be written. */
std::expected<Bytes, std::string> compactJson(serialization::Value const &value, ImportContext &context) {
  serialization::JsonStyle style;
  style.pretty = false;
  std::expected<std::string, serialization::Issue> const text = serialization::writeJson(value, style);
  if (!text) {
    return std::unexpected(std::format("{}: cannot write the data as JSON: {}", context.path(), text.error().message));
  }
  return toBytes(*text, context.memory());
}

} // namespace

RawImporter::RawImporter(std::vector<std::string> suffixes, std::uint32_t version)
    : suffixes_(std::move(suffixes)), version_(version) {}

std::expected<Bytes, std::string> RawImporter::import(ImportContext &context) const {
  std::span<std::byte const> const source = context.source();
  Bytes bytes{std::pmr::polymorphic_allocator<std::byte>(&context.memory())};
  bytes.assign(source.begin(), source.end());
  return bytes;
}

JsonImporter::JsonImporter(std::vector<std::string> suffixes, std::uint32_t version)
    : suffixes_(std::move(suffixes)), version_(version) {}

std::expected<Bytes, std::string> JsonImporter::import(ImportContext &context) const {
  std::string_view const text = context.sourceText();
  std::expected<serialization::Value, serialization::Issue> parsed =
      serialization::parseJson(text, serialization::ParseLimits::untrusted());
  if (!parsed) {
    return std::unexpected(serialization::format(parsed.error(), context.path(), text));
  }
  return compactJson(*parsed, context);
}

std::expected<Bytes, std::string> importTyped(ImportContext &context, serialization::TypeDesc const &type, void *object,
                                              serialization::TypeRegistry const *registry) {
  std::string_view const text = context.sourceText();
  std::expected<serialization::Value, serialization::Issue> parsed =
      serialization::parseJson(text, serialization::ParseLimits::untrusted());
  if (!parsed) {
    return std::unexpected(serialization::format(parsed.error(), context.path(), text));
  }

  serialization::ReadOptions options;
  options.registry = registry;
  serialization::ReadReport const report = serialization::readObject(type, object, *parsed, options);
  std::string problems;
  for (serialization::Issue const &issue : report.issues) {
    std::string line = serialization::format(issue, context.path(), text);
    if (issue.severity == serialization::Severity::Warning) {
      logging::warning(channel, "{}", line);
    } else {
      problems += problems.empty() ? "" : "\n";
      problems += line;
    }
  }
  if (!report.ok()) {
    if (report.suppressed() > 0) {
      problems += std::format("\n{}: and {} more problems", context.path(), report.suppressed());
    }
    return std::unexpected(std::move(problems));
  }

  std::expected<serialization::Value, serialization::Issue> const made = serialization::writeObject(type, object);
  if (!made) {
    return std::unexpected(std::format("{}: cannot write the data back: {}", context.path(), made.error().message));
  }
  return compactJson(*made, context);
}

} // namespace assets
