#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <memory_resource>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Memory/Category.hpp"
#include "Support/CountingResource.hpp"
#include "Support/TempDir.hpp"
#include "VFS/Source.hpp"
#include "VFS/Vfs.hpp"

namespace {

using vfs::Error;
using vfs::ErrorCode;
using vfs::Limits;
using vfs::MemorySource;
using vfs::Vfs;

template <typename T> T must(std::expected<T, Error> result) {
  INFO((result ? std::string() : result.error().message));
  REQUIRE(result.has_value());
  return std::move(*result);
}

std::vector<std::byte> bytesOf(std::size_t count) {
  std::vector<std::byte> bytes(count);
  for (std::size_t i = 0; i < count; ++i) {
    bytes[i] = static_cast<std::byte>((i * 7 + 3) & 0xFF);
  }
  return bytes;
}

// A source that only knows how to read into a std::vector, to see the default of the charged read.
class PlainSource final : public vfs::Source {
public:
  MemorySource inner;
  mutable int plainReads = 0;

  std::expected<vfs::Scan, Error> scan(Limits const &limits) const override { return inner.scan(limits); }

  using vfs::Source::read;
  std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const override {
    ++plainReads;
    return inner.read(path, maxSize);
  }
};

} // namespace

TEST_CASE("a_read_into_a_category_gives_the_same_bytes_and_counts_them_while_they_live") {
  support::TempDir dir;
  std::vector<std::byte> const original = bytesOf(100'000);
  REQUIRE(dir.writeBytes("big.bin", original));
  auto memory = std::make_shared<MemorySource>();
  memory->set("held.bin", original);

  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path())));
  must(files.mount("memory", memory));

  memory::Category category("test.charged.counts");
  {
    std::pmr::vector<std::byte> const fromDisk = must(files.read("big.bin", category));
    CHECK(std::vector<std::byte>(fromDisk.begin(), fromDisk.end()) == original);
    CHECK(category.liveBytes() == original.size());
    CHECK(fromDisk.get_allocator().resource() == &category);

    std::pmr::vector<std::byte> const fromMemory = must(files.read("held.bin", category));
    CHECK(std::vector<std::byte>(fromMemory.begin(), fromMemory.end()) == original);
    CHECK(category.liveBytes() == 2 * original.size());
  }
  CHECK(category.liveBytes() == 0);
}

TEST_CASE("a_folder_source_reads_straight_into_the_resource_with_one_allocation") {
  support::TempDir dir;
  REQUIRE(dir.writeBytes("one.bin", bytesOf(5000)));
  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path())));

  support::CountingResource counting;
  {
    std::pmr::vector<std::byte> const bytes = must(files.read("one.bin", counting));
    CHECK(bytes.size() == 5000);
    CHECK(counting.allocations.load() == 1);
    CHECK(counting.liveBytes.load() == 5000);
  }
  CHECK(counting.liveBytes.load() == 0);
}

TEST_CASE("a_read_into_a_category_over_its_limit_is_refused_and_keeps_nothing") {
  support::TempDir dir;
  REQUIRE(dir.writeBytes("big.bin", bytesOf(10'000)));
  auto memory = std::make_shared<MemorySource>();
  memory->set("held.bin", bytesOf(10'000));
  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path())));
  must(files.mount("memory", memory));

  memory::Category category("test.charged.limit", memory::CategoryOptions{.limit = 4096});
  for (std::string_view const path : {"big.bin", "held.bin"}) {
    INFO(path);
    auto const refused = files.read(path, category);
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().code == ErrorCode::LimitExceeded);
    CHECK(category.liveBytes() == 0);
  }
  CHECK(category.stats().refused >= 2);

  // Under the limit the same category still serves.
  auto small = std::make_shared<MemorySource>();
  small->set("small.bin", bytesOf(100));
  must(files.mount("small", small));
  std::pmr::vector<std::byte> const fits = must(files.read("small.bin", category));
  CHECK(fits.size() == 100);
}

TEST_CASE("a_charged_read_still_refuses_a_file_over_the_layers_size_limit_before_allocating") {
  support::TempDir dir;
  REQUIRE(dir.writeBytes("big.bin", bytesOf(2000)));
  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path()), Limits{.maxFileSize = 1000}));
  // The scan leaves a file over the limit out, so grow it after the mount: the read has to catch it.
  REQUIRE(dir.writeBytes("ok.bin", bytesOf(500)));
  REQUIRE(files.rescan().errors.empty());
  REQUIRE(files.exists("ok.bin"));
  REQUIRE(dir.writeBytes("ok.bin", bytesOf(4000)));

  support::CountingResource counting;
  auto const refused = files.read("ok.bin", counting);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  CHECK(counting.allocations.load() == 0);
}

TEST_CASE("a_plain_read_also_refuses_a_file_over_the_layers_size_limit") {
  support::TempDir dir;
  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path()), Limits{.maxFileSize = 1000}));
  REQUIRE(dir.writeBytes("ok.bin", bytesOf(500)));
  REQUIRE(files.rescan().errors.empty());
  REQUIRE(files.exists("ok.bin"));
  CHECK(files.read("ok.bin").has_value());
  REQUIRE(dir.writeBytes("ok.bin", bytesOf(4000))); // grown since the scan
  auto const refused = files.read("ok.bin");
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
}

TEST_CASE("a_charged_read_reports_a_missing_file_and_a_bad_path_like_the_plain_read") {
  Vfs files;
  must(files.mount("memory", std::make_shared<MemorySource>()));
  support::CountingResource counting;
  auto const missing = files.read("nothing/here.bin", counting);
  REQUIRE_FALSE(missing.has_value());
  CHECK(missing.error().code == files.read("nothing/here.bin").error().code);
  CHECK(missing.error().code == ErrorCode::NotFound);
  auto const bad = files.read("../escape.bin", counting);
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().code == ErrorCode::InvalidPath);
  CHECK(counting.allocations.load() == 0);
}

TEST_CASE("a_source_that_only_reads_plainly_gets_a_charged_read_by_copying") {
  auto source = std::make_shared<PlainSource>();
  std::vector<std::byte> const original = bytesOf(3000);
  source->inner.set("copy.bin", original);
  Vfs files;
  must(files.mount("plain", source));

  support::CountingResource counting;
  {
    std::pmr::vector<std::byte> const bytes = must(files.read("copy.bin", counting));
    CHECK(std::vector<std::byte>(bytes.begin(), bytes.end()) == original);
    CHECK(source->plainReads == 1);
    CHECK(counting.liveBytes.load() == original.size());
  }
  CHECK(counting.liveBytes.load() == 0);

  counting.allowed.store(0); // the resource refuses
  auto const refused = files.read("copy.bin", counting);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);

  REQUIRE(source->inner.remove("copy.bin")); // the index still lists it, the source no longer has it
  auto const gone = files.read("copy.bin", counting);
  REQUIRE_FALSE(gone.has_value());
  CHECK(gone.error().code == ErrorCode::NotFound);
}

TEST_CASE("a_refusing_resource_makes_a_folder_read_fail_with_limit_exceeded") {
  support::TempDir dir;
  REQUIRE(dir.writeBytes("f.bin", bytesOf(64)));
  Vfs files;
  must(files.mount("disk", vfs::directorySource(dir.path())));
  support::CountingResource counting;
  counting.allowed.store(0);
  auto const refused = files.read("f.bin", counting);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
}
