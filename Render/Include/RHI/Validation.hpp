#pragma once

#include <cstdint>
#include <string>

#include <vulkan/vulkan.hpp>

#include "Logging/Log.hpp"

/**
 * @file
 * What the Vulkan validation layer says becomes lines of the log, on the channel `vulkan.validation`, and the log's counts of that
 * channel are the test: a scripted run ends by asking whether there was a warning or an error (CLAUDE.md, "Testing").
 */
namespace rhi {

/** @brief The channel the layer's messages are written to. */
logging::Channel validationChannel();

/** @brief The log level of a message of this severity: errors and warnings keep theirs, information is `Debug`, the chatter `Trace`. */
logging::Level validationLevel(vk::DebugUtilsMessageSeverityFlagBitsEXT severity) noexcept;

/**
 * @brief The line for a message: its kinds (`validation`, `performance`, `general`), the layer's name for it and its text. The text
 * is the layer's, untouched.
 * @param idName The message's id name (`VUID-vkCmdDraw-...`), or null.
 */
std::string formatValidationMessage(vk::DebugUtilsMessageTypeFlagsEXT types, char const *idName, char const *message);

/** @brief How many warnings and errors the channel has written since the program started. */
struct ValidationCounts {
  std::uint64_t warnings = 0;
  std::uint64_t errors = 0;

  std::uint64_t total() const noexcept { return warnings + errors; }
  friend bool operator==(ValidationCounts const &, ValidationCounts const &) noexcept = default;
};

ValidationCounts validationCounts();

} // namespace rhi
