#pragma once

#include <cstdint>
#include <optional>

namespace platform {

/** @brief What the operating system says this process holds, in bytes. */
struct ProcessMemory {
  /** Memory that is in RAM now (Windows: the working set; Linux: the resident set). */
  std::uint64_t residentBytes = 0;
  /** The most `residentBytes` has been since the process began. */
  std::uint64_t peakResidentBytes = 0;
  /**
   * Memory the process has for itself (Windows: the private commit, which includes what is committed but not touched yet;
   * Linux: resident pages that are not shared with another process). The two are not the same thing: compare a number
   * with itself over time, not with the other system's.
   */
  std::uint64_t privateBytes = 0;
};

/**
 * @brief The process's memory as the operating system sees it: everything, what goes through a `memory::Category` and what
 * does not, the heap's own overhead and the program's image.
 * @return The numbers, or nothing if the system would not say. The Linux branch reads `/proc/self`; it compiles against
 * Linux headers but has never been run (that is for the Linux CI).
 */
std::optional<ProcessMemory> processMemory();

} // namespace platform
