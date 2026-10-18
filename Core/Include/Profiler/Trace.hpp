#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <iosfwd>
#include <string>

#include "Profiler/Profiler.hpp"

namespace profiler {

/** @brief How a capture is written as a trace. */
struct TraceOptions {
  /** The process's name in the viewer. */
  std::string processName = "engine";
};

/**
 * @brief Write a capture in the Chrome trace event format, which Perfetto (https://ui.perfetto.dev) and `chrome://tracing`
 * open: one track per thread, one for the frames, a zone as a complete event (`"ph": "X"`) with its time in microseconds
 * (three decimals: nanoseconds) from the capture's first moment.
 *
 * Zone names are escaped for JSON; a name that is not valid UTF-8 (a thread's name cut in the middle of a character)
 * is written with each byte at or above 0x80 as the code point of that value, so the file is always valid JSON. One event per
 * line.
 */
void writeChromeTrace(Capture const &capture, std::ostream &out, TraceOptions const &options = {});

/**
 * @brief Write the trace to a file, through a temporary file that is renamed over it, so a failure never leaves half a
 * trace; the folders on the way are made.
 * @return The size of the file in bytes, or what went wrong.
 */
std::expected<std::uintmax_t, std::string> saveChromeTrace(Capture const &capture, std::filesystem::path const &file,
                                                           TraceOptions const &options = {});

} // namespace profiler
