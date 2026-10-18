#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory_resource>
#include <string>
#include <thread>
#include <vector>

#include <doctest/doctest.h>
#include "Assets/Cache.hpp"
#include "Memory/Category.hpp"
#include "Support/TempDir.hpp"

namespace {

namespace fs = std::filesystem;
using assets::CookedCache;
using assets::ErrorCode;

std::pmr::memory_resource &heap() { return *std::pmr::get_default_resource(); }

std::vector<std::byte> patterned(std::size_t count, unsigned seed = 1) {
  std::vector<std::byte> bytes(count);
  for (std::size_t i = 0; i < count; ++i) {
    bytes[i] = static_cast<std::byte>((i * 31 + seed * 17) & 0xFF);
  }
  return bytes;
}

std::vector<std::byte> fileBytes(fs::path const &file) {
  std::ifstream in(file, std::ios::binary);
  std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<std::byte> bytes(raw.size());
  for (std::size_t i = 0; i < raw.size(); ++i) {
    bytes[i] = static_cast<std::byte>(raw[i]);
  }
  return bytes;
}

void overwrite(fs::path const &file, std::vector<std::byte> const &bytes) {
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  out.write(reinterpret_cast<char const *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

} // namespace

TEST_CASE("cooked_bytes_stored_in_the_cache_come_back_the_same") {
  support::TempDir dir;
  CookedCache const cache(dir.path() / "cache");
  for (std::size_t size : {std::size_t{0}, std::size_t{1}, std::size_t{23}, std::size_t{24}, std::size_t{4096}, std::size_t{100'001}}) {
    INFO("size " << size);
    std::vector<std::byte> const bytes = patterned(size, static_cast<unsigned>(size));
    std::uint64_t const key = 0x1000 + size;
    CHECK_FALSE(cache.contains(key));
    REQUIRE(cache.store(key, bytes).has_value());
    CHECK(cache.contains(key));
    auto const loaded = cache.load(key, heap());
    REQUIRE(loaded.has_value());
    CHECK(std::vector<std::byte>(loaded->begin(), loaded->end()) == bytes);
  }
}

TEST_CASE("a_cooked_file_is_named_by_its_key_in_a_folder_of_the_first_two_digits") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  fs::path const path = cache.objectPath(0xab12cd34ef567890ull);
  CHECK(path == dir.path() / "objects" / "ab" / "ab12cd34ef567890.bin");
  CHECK(cache.objectPath(0x1ull) == dir.path() / "objects" / "00" / "0000000000000001.bin");
  CHECK(cache.manifestPath() == dir.path() / "manifest.json");

  REQUIRE(cache.store(0xab12cd34ef567890ull, patterned(10)).has_value());
  CHECK(fs::exists(path));
  CHECK(fs::file_size(path) == CookedCache::headerBytes + 10);
}

TEST_CASE("a_file_is_a_header_with_the_size_and_the_hash_and_then_the_payload") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  std::vector<std::byte> const payload = patterned(300);
  REQUIRE(cache.store(7, payload).has_value());
  std::vector<std::byte> const raw = fileBytes(cache.objectPath(7));
  REQUIRE(raw.size() == CookedCache::headerBytes + 300);
  CHECK(std::string(reinterpret_cast<char const *>(raw.data()), 8) == "ENGCOOK1");
  // The payload size, little-endian, then the payload itself after 24 bytes.
  CHECK(std::to_integer<int>(raw[8]) == (300 & 0xFF));
  CHECK(std::to_integer<int>(raw[9]) == (300 >> 8));
  for (int i = 10; i < 16; ++i) {
    CHECK(std::to_integer<int>(raw[i]) == 0);
  }
  CHECK(std::vector<std::byte>(raw.begin() + CookedCache::headerBytes, raw.end()) == payload);
}

TEST_CASE("loading_a_key_that_is_not_there_says_not_found") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  auto const missing = cache.load(99, heap());
  REQUIRE_FALSE(missing.has_value());
  CHECK(missing.error().code == ErrorCode::NotFound);
}

TEST_CASE("a_damaged_cooked_file_is_refused_in_every_way_it_can_be_damaged") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  std::vector<std::byte> const payload = patterned(500);

  auto const damagedWith = [&](auto change) {
    REQUIRE(cache.store(1, payload).has_value());
    std::vector<std::byte> raw = fileBytes(cache.objectPath(1));
    change(raw);
    overwrite(cache.objectPath(1), raw);
    auto const loaded = cache.load(1, heap());
    REQUIRE_FALSE(loaded.has_value());
    CHECK(loaded.error().code == ErrorCode::Io);
    CHECK(loaded.error().message.find("damaged") != std::string::npos);
    CHECK(cache.remove(1));
  };

  SUBCASE("cut short in the payload") { damagedWith([](auto &raw) { raw.resize(raw.size() - 1); }); }
  SUBCASE("cut short in the header") { damagedWith([](auto &raw) { raw.resize(10); }); }
  SUBCASE("empty") { damagedWith([](auto &raw) { raw.clear(); }); }
  SUBCASE("longer than it says") { damagedWith([](auto &raw) { raw.push_back(std::byte{0}); }); }
  SUBCASE("one payload bit changed") {
    damagedWith([](auto &raw) { raw[CookedCache::headerBytes + 100] ^= std::byte{0x01}; });
  }
  SUBCASE("the hash changed") { damagedWith([](auto &raw) { raw[16] ^= std::byte{0x80}; }); }
  SUBCASE("the magic changed") { damagedWith([](auto &raw) { raw[0] = std::byte{'X'}; }); }
  SUBCASE("the size changed") { damagedWith([](auto &raw) { raw[8] ^= std::byte{0x01}; }); }
}

TEST_CASE("storing_a_key_that_is_there_changes_nothing_and_a_removed_one_can_be_stored_again") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  std::vector<std::byte> const first = patterned(64, 1);
  std::vector<std::byte> const second = patterned(64, 2); // same size, other bytes: what a key collision would look like
  REQUIRE(cache.store(5, first).has_value());
  REQUIRE(cache.store(5, second).has_value());
  auto const kept = cache.load(5, heap());
  REQUIRE(kept.has_value());
  CHECK(std::vector<std::byte>(kept->begin(), kept->end()) == first); // content-addressed: the first stays

  CHECK(cache.remove(5));
  CHECK_FALSE(cache.remove(5));
  CHECK_FALSE(cache.contains(5));
  REQUIRE(cache.store(5, second).has_value());
  auto const again = cache.load(5, heap());
  REQUIRE(again.has_value());
  CHECK(std::vector<std::byte>(again->begin(), again->end()) == second);
}

TEST_CASE("a_file_of_another_size_under_the_same_key_is_replaced") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  REQUIRE(cache.store(5, patterned(10)).has_value());
  std::vector<std::byte> const longer = patterned(20);
  REQUIRE(cache.store(5, longer).has_value());
  auto const loaded = cache.load(5, heap());
  REQUIRE(loaded.has_value());
  CHECK(std::vector<std::byte>(loaded->begin(), loaded->end()) == longer);
}

TEST_CASE("a_load_into_a_category_counts_the_bytes_and_is_refused_over_its_limit") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  REQUIRE(cache.store(3, patterned(10'000)).has_value());

  memory::Category roomy("test.cache.roomy");
  {
    auto const loaded = cache.load(3, roomy);
    REQUIRE(loaded.has_value());
    CHECK(roomy.liveBytes() == 10'000);
  }
  CHECK(roomy.liveBytes() == 0);

  memory::Category tight("test.cache.tight", memory::CategoryOptions{.limit = 5000});
  auto const refused = cache.load(3, tight);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  CHECK(tight.liveBytes() == 0);
}

TEST_CASE("the_cache_lists_its_files_and_leaves_out_what_is_not_one") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  CHECK(cache.objects().empty()); // no folder yet
  REQUIRE(cache.store(0xff00000000000001ull, patterned(5)).has_value());
  REQUIRE(cache.store(0x0100000000000002ull, patterned(7)).has_value());
  REQUIRE(cache.store(0x0100000000000003ull, patterned(0)).has_value());
  // Things that live in the folder and are not cooked files.
  REQUIRE(dir.write("objects/01/stranger.txt", "x"));
  REQUIRE(dir.write("objects/01/0100000000000009.bin.tmp", "x"));
  REQUIRE(dir.write("objects/01/short.bin", "x"));
  REQUIRE(dir.write("objects/01/zz00000000000009.bin", "x")); // 16 characters, not hex
  REQUIRE(dir.write("objects/01/0100000000000zz9.bin", "x")); // starts like a key and then is not one
  REQUIRE(dir.write("objects/01/0100000000000009x.bin", "x")); // a key and one character more
  REQUIRE(dir.write("objects/01/0100000000000009.xyz", "x")); // a key with another extension
  REQUIRE(dir.write("0100000000000009.bin", "x")); // named like a cooked file, but not in the folder of them
  REQUIRE(std::filesystem::create_directories(dir.at("objects/01/0100000000000007.bin"))); // a folder with a key's name

  std::vector<CookedCache::Object> const objects = cache.objects();
  REQUIRE(objects.size() == 3);
  CHECK(objects[0].key == 0x0100000000000002ull);
  CHECK(objects[0].fileBytes == CookedCache::headerBytes + 7);
  CHECK(objects[1].key == 0x0100000000000003ull);
  CHECK(objects[1].fileBytes == CookedCache::headerBytes);
  CHECK(objects[2].key == 0xff00000000000001ull);
  CHECK(objects[2].fileBytes == CookedCache::headerBytes + 5);
}

TEST_CASE("temporary_files_a_crashed_writer_left_are_removed_and_cooked_files_stay") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  REQUIRE(cache.store(0x0100000000000002ull, patterned(7)).has_value());
  REQUIRE(dir.write("objects/01/0100000000000002.bin.abc.0.tmp", "half a file"));
  REQUIRE(dir.write("objects/ff/stray.tmp", "x"));
  REQUIRE(dir.write("objects/ff/keep.txt", "x"));
  CHECK(cache.removeTemporaries() == 2);
  CHECK(cache.removeTemporaries() == 0);
  CHECK(fs::exists(cache.objectPath(0x0100000000000002ull)));
  CHECK(fs::exists(dir.at("objects/ff/keep.txt")));
  CHECK_FALSE(fs::exists(dir.at("objects/ff/stray.tmp")));
}

TEST_CASE("a_store_leaves_no_temporary_file_behind") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  for (std::uint64_t key = 0; key < 20; ++key) {
    REQUIRE(cache.store(key * 0x0101010101010101ull, patterned(50 + key)).has_value());
  }
  CHECK(cache.removeTemporaries() == 0);
  CHECK(cache.objects().size() == 20);
}

TEST_CASE("eight_threads_storing_the_same_key_at_once_leave_one_good_file") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  std::vector<std::byte> const payload = patterned(200'000);
  std::atomic<int> failures{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&] {
      for (int round = 0; round < 25; ++round) {
        if (!cache.store(42, payload).has_value()) {
          failures.fetch_add(1);
        }
        auto const loaded = cache.load(42, heap());
        if (loaded.has_value() && std::vector<std::byte>(loaded->begin(), loaded->end()) != payload) {
          failures.fetch_add(1);
        }
      }
    });
  }
  for (std::thread &thread : threads) {
    thread.join();
  }
  CHECK(failures.load() == 0);
  CHECK(cache.objects().size() == 1);
  CHECK(cache.removeTemporaries() == 0);
  auto const loaded = cache.load(42, heap());
  REQUIRE(loaded.has_value());
  CHECK(std::vector<std::byte>(loaded->begin(), loaded->end()) == payload);
}

TEST_CASE("a_cache_folder_that_cannot_be_made_makes_the_store_fail_with_io") {
  support::TempDir dir;
  REQUIRE(dir.write("blocker", "a file where the folder should go"));
  CookedCache const cache(dir.at("blocker") / "cache");
  auto const stored = cache.store(1, patterned(10));
  REQUIRE_FALSE(stored.has_value());
  CHECK(stored.error().code == ErrorCode::Io);
}

TEST_CASE("a_file_shorter_than_its_header_is_not_there_for_contains_and_is_damaged_for_load") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  REQUIRE(dir.write("objects/00/0000000000000005.bin", "short"));
  CHECK_FALSE(cache.contains(5));
  auto const loaded = cache.load(5, heap());
  REQUIRE_FALSE(loaded.has_value());
  CHECK(loaded.error().code == ErrorCode::Io);
}

TEST_CASE("the_cache_lists_its_files_in_the_order_of_their_keys") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  for (std::uint64_t i = 1; i <= 40; ++i) {
    REQUIRE(cache.store(i * 0x9E3779B97F4A7C15ull, patterned(3)).has_value()); // keys all over the range, in no order
  }
  std::vector<CookedCache::Object> const objects = cache.objects();
  REQUIRE(objects.size() == 40);
  CHECK(std::ranges::is_sorted(objects, {}, &CookedCache::Object::key));
}

TEST_CASE("storing_over_a_file_another_reader_holds_open_leaves_the_cache_holding_a_file_for_the_key") {
  support::TempDir dir;
  CookedCache const cache(dir.path());
  REQUIRE(cache.store(5, patterned(10)).has_value());
  {
    std::ifstream holder(cache.objectPath(5), std::ios::binary); // on Windows a file that is open cannot be replaced
    REQUIRE(holder.is_open());
    CHECK(cache.store(5, patterned(20)).has_value()); // another size, so it is written; moving it into place may be refused
  }
  CHECK(cache.contains(5));
  CHECK(cache.removeTemporaries() == 0); // and the file that did not get its place is not left behind
}
