#include "Profiler/Trace.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <ostream>
#include <string_view>
#include <system_error>

#include "Serialization/Utf8.hpp"

namespace profiler {

namespace {

/** The track of the frames: a thread id that no thread has (they start at 1). */
constexpr std::uint32_t frameTrack = 0;
constexpr int processId = 1;
/** The GPU's tracks are a process of their own in the trace (Perfetto groups them under it), and a thread there for each track. */
constexpr int gpuProcessId = 2;

/** Events are collected in a string and handed to the stream in pieces, so a trace of millions of zones is never whole in memory. */
constexpr std::size_t flushSize = std::size_t{1} << 16;

void appendEscaped(std::string &out, std::string_view text) {
  bool const utf8 = serialization::isValidUtf8(text);
  for (char const c : text) {
    auto const byte = static_cast<unsigned char>(c);
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (byte < 0x20 || (!utf8 && byte >= 0x80)) {
        out += std::format("\\u{:04x}", byte);
      } else {
        out += c;
      }
    }
  }
}

/** Microseconds with three decimals: the nanoseconds are exact, and a double would not keep them over a long capture. */
void appendMicroseconds(std::string &out, std::uint64_t ns) { out += std::format("{}.{:03}", ns / 1000, ns % 1000); }

void appendName(std::string &out, std::string_view text) {
  out += '"';
  appendEscaped(out, text);
  out += '"';
}

} // namespace

void writeChromeTrace(Capture const &capture, std::ostream &out, TraceOptions const &options) {
  // Times are from the earliest begin, so that the numbers are small and the file does not depend on the clock's start.
  std::uint64_t origin = 0;
  bool any = false;
  auto const consider = [&](std::uint64_t ns) {
    origin = any ? std::min(origin, ns) : ns;
    any = true;
  };
  for (ThreadTrack const &thread : capture.threads) {
    for (ZoneRecord const &zone : thread.zones) {
      consider(zone.beginNs);
    }
  }
  for (ThreadTrack const &gpu : capture.gpuTracks) {
    for (ZoneRecord const &zone : gpu.zones) {
      consider(zone.beginNs);
    }
  }
  for (FrameRecord const &frame : capture.frames) {
    consider(frame.beginNs);
  }

  std::string chunk = "{\"traceEvents\":[\n";
  auto const flush = [&](bool force) {
    if (force || chunk.size() >= flushSize) {
      out.write(chunk.data(), static_cast<std::streamsize>(chunk.size()));
      chunk.clear();
    }
  };
  bool first = true;
  auto const begin = [&] {
    chunk += first ? "" : ",\n";
    first = false;
  };
  auto const metadata = [&](int process, std::uint32_t track, char const *what, std::string_view argument, bool text) {
    begin();
    chunk += std::format("{{\"ph\":\"M\",\"pid\":{},\"tid\":{},\"name\":\"{}\",\"args\":{{\"{}\":", process, track, what,
                         text ? "name" : "sort_index");
    if (text) {
      appendName(chunk, argument);
    } else {
      chunk += argument;
    }
    chunk += "}}";
  };

  begin();
  chunk += std::format("{{\"ph\":\"M\",\"pid\":{},\"name\":\"process_name\",\"args\":{{\"name\":", processId);
  appendName(chunk, options.processName);
  chunk += "}}";
  metadata(processId, frameTrack, "thread_name", "Frames", true);
  metadata(processId, frameTrack, "thread_sort_index", "0", false);
  for (ThreadTrack const &thread : capture.threads) {
    metadata(processId, thread.id, "thread_name", thread.name, true);
    metadata(processId, thread.id, "thread_sort_index", std::to_string(thread.id), false);
  }
  if (!capture.gpuTracks.empty()) {
    begin();
    chunk += std::format("{{\"ph\":\"M\",\"pid\":{},\"name\":\"process_name\",\"args\":{{\"name\":\"GPU\"}}}}", gpuProcessId);
    for (ThreadTrack const &gpu : capture.gpuTracks) {
      metadata(gpuProcessId, gpu.id, "thread_name", gpu.name, true);
      metadata(gpuProcessId, gpu.id, "thread_sort_index", std::to_string(gpu.id), false);
    }
  }

  for (FrameRecord const &frame : capture.frames) {
    begin();
    chunk += std::format("{{\"ph\":\"X\",\"cat\":\"frame\",\"pid\":{},\"tid\":{},\"name\":\"frame {}\",\"ts\":", processId,
                         frameTrack, frame.index);
    appendMicroseconds(chunk, frame.beginNs - origin);
    chunk += ",\"dur\":";
    appendMicroseconds(chunk, frame.endNs >= frame.beginNs ? frame.endNs - frame.beginNs : 0);
    chunk += '}';
    flush(false);
  }
  for (ThreadTrack const &thread : capture.threads) {
    for (ZoneRecord const &zone : thread.zones) {
      if (zone.name >= capture.names.size()) {
        continue; // not a zone of this capture; summarize() says so loudly, a trace just leaves it out
      }
      begin();
      chunk += std::format("{{\"ph\":\"X\",\"cat\":\"zone\",\"pid\":{},\"tid\":{},\"name\":", processId, thread.id);
      appendName(chunk, capture.names[zone.name]);
      chunk += ",\"ts\":";
      appendMicroseconds(chunk, zone.beginNs - origin);
      chunk += ",\"dur\":";
      appendMicroseconds(chunk, zone.endNs >= zone.beginNs ? zone.endNs - zone.beginNs : 0);
      chunk += '}';
      flush(false);
    }
  }
  for (ThreadTrack const &gpu : capture.gpuTracks) {
    for (ZoneRecord const &zone : gpu.zones) {
      if (zone.name >= capture.names.size()) {
        continue;
      }
      begin();
      chunk += std::format("{{\"ph\":\"X\",\"cat\":\"gpu\",\"pid\":{},\"tid\":{},\"name\":", gpuProcessId, gpu.id);
      appendName(chunk, capture.names[zone.name]);
      chunk += ",\"ts\":";
      appendMicroseconds(chunk, zone.beginNs - origin);
      chunk += ",\"dur\":";
      appendMicroseconds(chunk, zone.endNs >= zone.beginNs ? zone.endNs - zone.beginNs : 0);
      chunk += '}';
      flush(false);
    }
  }
  chunk += std::format("\n],\"displayTimeUnit\":\"ms\",\"otherData\":{{\"zonesDropped\":{}}}}}\n", capture.droppedZones);
  flush(true);
}

std::expected<std::uintmax_t, std::string> saveChromeTrace(Capture const &capture, std::filesystem::path const &file,
                                                           TraceOptions const &options) {
  std::error_code error;
  if (file.has_parent_path()) {
    std::filesystem::create_directories(file.parent_path(), error);
    if (error) {
      return std::unexpected(std::format("cannot make {}: {}", file.parent_path().string(), error.message()));
    }
  }
  std::filesystem::path temporary = file;
  temporary += ".tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (!stream) {
      return std::unexpected(std::format("cannot write {}", temporary.string()));
    }
    writeChromeTrace(capture, stream, options);
    stream.flush();
    if (!stream) {
      stream.close();
      std::filesystem::remove(temporary, error);
      return std::unexpected(std::format("cannot write {}", temporary.string()));
    }
  }
  std::uintmax_t const size = std::filesystem::file_size(temporary, error);
  std::filesystem::rename(temporary, file, error);
  if (error) {
    std::string message = std::format("cannot replace {}: {}", file.string(), error.message());
    std::error_code ignored;
    std::filesystem::remove(temporary, ignored);
    return std::unexpected(std::move(message));
  }
  return size;
}

} // namespace profiler
