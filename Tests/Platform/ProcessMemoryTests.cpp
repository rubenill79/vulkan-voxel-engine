#include <cstddef>
#include <cstdint>
#include <memory>

#include <doctest/doctest.h>
#include "Platform/ProcessMemory.hpp"

TEST_CASE("the_process_memory_is_reported_with_numbers_that_make_sense") {
  std::optional<platform::ProcessMemory> const memory = platform::processMemory();
  REQUIRE(memory.has_value());
  CHECK(memory->residentBytes > (std::uint64_t{1} << 20)); // a program with a test framework in it is over a megabyte
  CHECK(memory->peakResidentBytes >= memory->residentBytes);
  CHECK(memory->privateBytes > 0);
}

TEST_CASE("touching_memory_raises_the_resident_and_private_sizes") {
  constexpr std::size_t bytes = std::size_t{64} << 20;
  constexpr std::size_t page = 4096;
  std::optional<platform::ProcessMemory> const before = platform::processMemory();
  REQUIRE(before.has_value());

  auto block = std::make_unique_for_overwrite<unsigned char[]>(bytes);
  for (std::size_t i = 0; i < bytes; i += page) {
    block[i] = static_cast<unsigned char>((i / page) | 1); // a write to each page: only then is it really there
  }
  std::uint64_t sum = 0;
  for (std::size_t i = 0; i < bytes; i += page) {
    sum += block[i]; // read back, so that the writes cannot be left out
  }
  CHECK(sum > 0);

  std::optional<platform::ProcessMemory> const after = platform::processMemory();
  REQUIRE(after.has_value());
  CHECK(after->residentBytes >= before->residentBytes + (std::uint64_t{48} << 20));
  CHECK(after->privateBytes >= before->privateBytes + (std::uint64_t{48} << 20));
  CHECK(after->peakResidentBytes >= after->residentBytes);
}
