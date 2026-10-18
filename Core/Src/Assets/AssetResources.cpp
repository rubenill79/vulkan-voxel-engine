#include "Assets/AssetResources.hpp"

#include <format>

#include "Logging/Log.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Issue.hpp"
#include "Serialization/Json.hpp"

namespace assets::detail {

namespace {

logging::Channel const channel{"assets.resources"};

} // namespace

std::expected<void, std::string> decodeTyped(serialization::TypeDesc const &type, void *object,
                                             std::span<std::byte const> cooked, std::string_view path,
                                             serialization::TypeRegistry const *registry) {
  std::string_view const text(reinterpret_cast<char const *>(cooked.data()), cooked.size());
  std::expected<serialization::Value, serialization::Issue> parsed =
      serialization::parseJson(text, serialization::ParseLimits::trusted());
  if (!parsed) {
    return std::unexpected(serialization::format(parsed.error(), path, text));
  }

  serialization::ReadOptions options;
  options.registry = registry;
  serialization::ReadReport const report = serialization::readObject(type, object, *parsed, options);
  std::string problems;
  for (serialization::Issue const &issue : report.issues) {
    std::string line = serialization::format(issue, path, text);
    if (issue.severity == serialization::Severity::Warning) {
      logging::warning(channel, "{}", line);
    } else {
      problems += problems.empty() ? "" : "\n";
      problems += line;
    }
  }
  if (!report.ok()) {
    if (report.suppressed() > 0) {
      problems += std::format("\n{}: and {} more problems", path, report.suppressed());
    }
    return std::unexpected(std::move(problems));
  }
  return {};
}

void warnReloadFailed(std::string_view path, std::string_view why) {
  logging::warning(channel, "{}: the new cooked data cannot be used, so the old data stays: {}", path, why);
}

void warnRemoved(std::string_view path) {
  logging::warning(channel, "{}: the file is gone; the data that is loaded stays until nothing uses it", path);
}

} // namespace assets::detail
