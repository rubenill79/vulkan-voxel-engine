#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "App/MemoryCommand.hpp"
#include "Memory/Tracker.hpp"

namespace {

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

cvar::CommandResult run(std::vector<std::string> const &arguments, memory::Tracker const &tracker) {
  return app::memoryCommand(arguments, tracker);
}

/** The line of a table that starts with two spaces and `name`, or an empty string. */
std::string lineOf(std::string_view text, std::string_view name) {
  std::string const start = "  " + std::string(name);
  std::size_t at = 0;
  while (at < text.size()) {
    std::size_t end = text.find('\n', at);
    if (end == std::string_view::npos) {
      end = text.size();
    }
    std::string_view const line = text.substr(at, end - at);
    if (line.starts_with(start)) {
      return std::string(line);
    }
    at = end + 1;
  }
  return {};
}

} // namespace

TEST_CASE("memory_with_no_categories_shows_the_process_and_says_there_are_none") {
  memory::Tracker tracker;
  cvar::CommandResult const result = run({}, tracker);
  CHECK(result.ok);
  CHECK(contains(result.text, "process: "));
  CHECK(contains(result.text, "resident (peak "));
  CHECK(contains(result.text, "no tracked categories"));
  // `status` is the same command. The process line is a moment's reading and differs from call to call; the rest does not.
  std::string const again = run({"status"}, tracker).text;
  CHECK(again.substr(again.find('\n')) == result.text.substr(result.text.find('\n')));
}

TEST_CASE("memory_lists_each_category_with_its_numbers_sorted_by_name") {
  memory::Tracker tracker;
  memory::Category &chunks = tracker.category("world.chunks", {.budget = 1024});
  memory::Category &heap = tracker.category("mod.heap", {.limit = 4096});
  void *const c1 = chunks.allocate(1024);
  void *const c2 = chunks.allocate(1024); // 2 KiB against a budget of 1 KiB
  void *const h1 = heap.allocate(4000);
  CHECK(heap.tryAllocate(500) == nullptr); // over the limit: refused, and counted

  cvar::CommandResult const result = run({}, tracker);
  CHECK(result.ok);
  CHECK(contains(result.text, "2 tracked categories hold 5.9 KiB:"));
  CHECK_FALSE(result.text.ends_with('\n')); // lines are separated, not ended
  CHECK(contains(result.text, "name"));
  for (std::string_view const column : {"live", "peak", "blocks", "limit", "budget"}) {
    CHECK_MESSAGE(contains(result.text, column), column);
  }

  std::string const chunkLine = lineOf(result.text, "world.chunks");
  std::string const heapLine = lineOf(result.text, "mod.heap");
  REQUIRE_FALSE(chunkLine.empty());
  REQUIRE_FALSE(heapLine.empty());
  CHECK(result.text.find(heapLine) < result.text.find(chunkLine)); // mod.heap before world.chunks

  CHECK(contains(chunkLine, "2.0 KiB"));
  CHECK(contains(chunkLine, "1.0 KiB")); // the budget
  CHECK(contains(chunkLine, "over budget"));
  CHECK(contains(chunkLine, " - ")); // no limit
  CHECK_FALSE(contains(chunkLine, "refused"));

  CHECK(contains(heapLine, "3.9 KiB")); // 4,000 bytes
  CHECK(contains(heapLine, "4.0 KiB")); // the limit
  CHECK(contains(heapLine, "1 refused"));
  CHECK_FALSE(contains(heapLine, "over budget"));

  chunks.deallocate(c1, 1024);
  chunks.deallocate(c2, 1024);
  heap.deallocate(h1, 4000);
}

TEST_CASE("memory_says_category_in_the_singular_for_one") {
  memory::Tracker tracker;
  tracker.category("only.one");
  CHECK(contains(run({}, tracker).text, "1 tracked category holds 0 B:"));
}

TEST_CASE("memory_refuses_what_it_does_not_know") {
  memory::Tracker tracker;
  cvar::CommandResult const unknown = run({"frobnicate"}, tracker);
  CHECK_FALSE(unknown.ok);
  CHECK(contains(unknown.text, "frobnicate"));
  CHECK(contains(unknown.text, app::memoryUsage));
  CHECK_FALSE(run({"status", "extra"}, tracker).ok);
}

TEST_CASE("memory_lines_its_columns_up_under_the_longest_name") {
  memory::Tracker tracker;
  tracker.category("world.a_rather_long_name_for_a_category");
  tracker.category("a.b");
  std::string const text = run({}, tracker).text;
  std::vector<std::string> lines;
  for (std::size_t at = 0; at <= text.size();) {
    std::size_t end = text.find('\n', at);
    if (end == std::string::npos) {
      end = text.size();
    }
    lines.push_back(text.substr(at, end - at));
    at = end + 1;
  }
  REQUIRE(lines.size() == 5); // the process, the count, the header and the two rows
  CHECK(lines[2].size() == lines[3].size());
  CHECK(lines[3].size() == lines[4].size());
}

TEST_CASE("memory_shows_the_live_bytes_before_the_peak_and_the_limit_before_the_budget") {
  memory::Tracker tracker;
  memory::Category &swing = tracker.category("mem.swing");
  void *const a = swing.allocate(3072);
  void *const b = swing.allocate(1024);
  static_cast<void>(swing.stats()); // the peak of a category without a limit is the highest that a reading has seen
  swing.deallocate(a, 3072);        // live 1 KiB, peak 4 KiB
  memory::Category &capped = tracker.category("mem.capped", {.limit = 8192, .budget = 2048});
  void *const c = capped.allocate(100);

  std::string const text = run({}, tracker).text;
  std::string const swingLine = lineOf(text, "mem.swing");
  std::string const cappedLine = lineOf(text, "mem.capped");
  REQUIRE_FALSE(swingLine.empty());
  REQUIRE_FALSE(cappedLine.empty());
  REQUIRE(swingLine.find("1.0 KiB") != std::string::npos);
  REQUIRE(swingLine.find("4.0 KiB") != std::string::npos);
  CHECK(swingLine.find("1.0 KiB") < swingLine.find("4.0 KiB"));
  REQUIRE(cappedLine.find("8.0 KiB") != std::string::npos);
  REQUIRE(cappedLine.find("2.0 KiB") != std::string::npos);
  CHECK(cappedLine.find("8.0 KiB") < cappedLine.find("2.0 KiB"));

  swing.deallocate(b, 1024);
  capped.deallocate(c, 100);
}

TEST_CASE("memory_reports_the_resident_size_and_its_peak_as_two_different_numbers_after_a_big_block_is_freed") {
#if defined(__SANITIZE_ADDRESS__)
  // AddressSanitizer keeps a freed block in its quarantine, still mapped, so the resident size does not come down (the
  // first CI run on Linux: 138.6 MiB both times).
  MESSAGE("skipped: AddressSanitizer's quarantine keeps the freed block resident");
  return;
#endif
  constexpr std::size_t bytes = std::size_t{96} << 20;
  {
    auto block = std::make_unique_for_overwrite<unsigned char[]>(bytes);
    for (std::size_t i = 0; i < bytes; i += 4096) {
      block[i] = 1;
    }
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < bytes; i += 4096) {
      sum += block[i];
    }
    CHECK(sum > 0); // read back, so that the writes cannot be left out
  } // and given back: the peak stays where it was, the resident size comes down

  memory::Tracker tracker;
  std::string const text = run({}, tracker).text;
  std::string_view const middle = " resident (peak ";
  REQUIRE(text.starts_with("process: "));
  std::size_t const residentEnd = text.find(middle);
  REQUIRE(residentEnd != std::string::npos);
  std::string const resident = text.substr(9, residentEnd - 9);
  std::size_t const peakBegin = residentEnd + middle.size();
  std::string const peak = text.substr(peakBegin, text.find(')', peakBegin) - peakBegin);
  CHECK_FALSE(resident.empty());
  CHECK(resident != peak);
}
