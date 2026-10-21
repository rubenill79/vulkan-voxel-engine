#include "RHI/Validation.hpp"

#include <format>
#include <string_view>

namespace rhi {

logging::Channel validationChannel() {
  static logging::Channel const channel{"vulkan.validation"};
  return channel;
}

logging::Level validationLevel(vk::DebugUtilsMessageSeverityFlagBitsEXT severity) noexcept {
  switch (severity) {
  case vk::DebugUtilsMessageSeverityFlagBitsEXT::eError:
    return logging::Level::Error;
  case vk::DebugUtilsMessageSeverityFlagBitsEXT::eWarning:
    return logging::Level::Warning;
  case vk::DebugUtilsMessageSeverityFlagBitsEXT::eInfo:
    return logging::Level::Debug;
  default:
    return logging::Level::Trace;
  }
}

std::string formatValidationMessage(vk::DebugUtilsMessageTypeFlagsEXT types, char const *idName, char const *message) {
  std::string kinds;
  auto add = [&kinds](std::string_view name) {
    if (!kinds.empty()) {
      kinds += '+';
    }
    kinds += name;
  };
  if (types & vk::DebugUtilsMessageTypeFlagBitsEXT::eValidation) {
    add("validation");
  }
  if (types & vk::DebugUtilsMessageTypeFlagBitsEXT::ePerformance) {
    add("performance");
  }
  if (types & vk::DebugUtilsMessageTypeFlagBitsEXT::eGeneral) {
    add("general");
  }
  if (kinds.empty()) {
    kinds = "unknown";
  }
  return std::format("[{}] {}: {}", kinds, idName != nullptr ? idName : "-", message != nullptr ? message : "");
}

ValidationCounts validationCounts() {
  logging::Channel const channel = validationChannel();
  return {channel.count(logging::Level::Warning), channel.count(logging::Level::Error) + channel.count(logging::Level::Fatal)};
}

} // namespace rhi
