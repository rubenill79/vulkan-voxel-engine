#include <string>

#include <doctest/doctest.h>

#include "Logging/Log.hpp"
#include "RHI/Validation.hpp"

using namespace rhi;
using Severity = vk::DebugUtilsMessageSeverityFlagBitsEXT;
using Kind = vk::DebugUtilsMessageTypeFlagBitsEXT;

TEST_CASE("a_validation_message_keeps_its_severity_as_a_log_level") {
  CHECK(validationLevel(Severity::eError) == logging::Level::Error);
  CHECK(validationLevel(Severity::eWarning) == logging::Level::Warning);
  CHECK(validationLevel(Severity::eInfo) == logging::Level::Debug);
  CHECK(validationLevel(Severity::eVerbose) == logging::Level::Trace);
}

TEST_CASE("a_validation_line_names_the_kinds_the_message_id_and_keeps_the_text_untouched") {
  CHECK(formatValidationMessage(Kind::eValidation, "VUID-vkCmdDraw-None-02699", "descriptor is missing") ==
        "[validation] VUID-vkCmdDraw-None-02699: descriptor is missing");
  CHECK(formatValidationMessage(Kind::eValidation | Kind::ePerformance, "BestPractices-x", "slow") ==
        "[validation+performance] BestPractices-x: slow");
  CHECK(formatValidationMessage(Kind::eGeneral, nullptr, "loaded") == "[general] -: loaded");
  CHECK(formatValidationMessage({}, "id", "text") == "[unknown] id: text");
  CHECK(formatValidationMessage(Kind::eValidation, "id", nullptr) == "[validation] id: ");
  // Braces and percent signs in the layer's text are not a format string.
  CHECK(formatValidationMessage(Kind::eValidation, "id", "the {descriptor} is %s") == "[validation] id: the {descriptor} is %s");
}

TEST_CASE("the_counts_of_the_validation_channel_see_the_warnings_and_errors_written_to_it_and_nothing_else") {
  ValidationCounts const before = validationCounts();
  logging::Channel const channel = validationChannel();
  CHECK(channel.name() == "vulkan.validation");

  logging::write(channel, logging::Level::Debug, "information");
  logging::write(channel, logging::Level::Trace, "chatter");
  CHECK(validationCounts() == before);

  logging::write(channel, logging::Level::Warning, formatValidationMessage(Kind::eValidation, "w", "one"));
  CHECK(validationCounts().warnings == before.warnings + 1);
  CHECK(validationCounts().errors == before.errors);

  logging::write(channel, logging::Level::Error, formatValidationMessage(Kind::eValidation, "e", "two"));
  logging::write(channel, logging::Level::Error, formatValidationMessage(Kind::eValidation, "e", "three"));
  CHECK(validationCounts().errors == before.errors + 2);
  CHECK(validationCounts().total() == before.total() + 3);

  // A line of the highest level is one the run must not have had either.
  logging::write(channel, logging::Level::Fatal, formatValidationMessage(Kind::eValidation, "f", "four"));
  CHECK(validationCounts().errors == before.errors + 3);
  CHECK(validationCounts().total() == before.total() + 4);
}
