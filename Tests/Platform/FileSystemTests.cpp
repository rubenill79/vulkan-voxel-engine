#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include <doctest/doctest.h>
#include "Platform/FileSystem.hpp"
#include "Support/TempDir.hpp"

namespace {

namespace fs = std::filesystem;
using platform::DirectoryEntry;
using platform::EntryKind;
using platform::listDirectory;
using platform::listDirectoryPortable;

std::vector<DirectoryEntry> sorted(std::vector<DirectoryEntry> entries) {
  std::ranges::sort(entries, {}, &DirectoryEntry::name);
  return entries;
}

std::vector<DirectoryEntry> listed(fs::path const &directory) {
  auto result = listDirectory(directory);
  INFO((result ? std::string() : result.error()));
  REQUIRE(result.has_value());
  return sorted(std::move(*result));
}

DirectoryEntry const *find(std::vector<DirectoryEntry> const &entries, std::string_view name) {
  for (DirectoryEntry const &entry : entries) {
    if (entry.name == name) {
      return &entry;
    }
  }
  return nullptr;
}

} // namespace

TEST_CASE("a_directory_lists_its_files_and_folders_with_sizes") {
  support::TempDir dir;
  REQUIRE(dir.write("a.txt", "abc"));
  REQUIRE(dir.write("empty.bin", ""));
  REQUIRE(dir.write("sub/inner.txt", "0123456789"));
  REQUIRE(dir.write("caf\xC3\xA9.txt", "xy"));

  std::vector<DirectoryEntry> const entries = listed(dir.path());
  REQUIRE(entries.size() == 4);

  DirectoryEntry const *a = find(entries, "a.txt");
  REQUIRE(a != nullptr);
  CHECK(a->kind == EntryKind::File);
  CHECK(a->size == 3);
  CHECK(a->validName);
  CHECK(a->modified != 0);

  DirectoryEntry const *empty = find(entries, "empty.bin");
  REQUIRE(empty != nullptr);
  CHECK(empty->kind == EntryKind::File);
  CHECK(empty->size == 0);

  DirectoryEntry const *sub = find(entries, "sub");
  REQUIRE(sub != nullptr);
  CHECK(sub->kind == EntryKind::Directory);

  DirectoryEntry const *accented = find(entries, "caf\xC3\xA9.txt"); // names come back as UTF-8
  REQUIRE(accented != nullptr);
  CHECK(accented->size == 2);

  CHECK(find(entries, ".") == nullptr);
  CHECK(find(entries, "..") == nullptr);
}

TEST_CASE("an_empty_directory_lists_nothing") {
  support::TempDir dir;
  CHECK(listed(dir.path()).empty());
}

TEST_CASE("a_directory_with_many_entries_is_listed_whole") {
  // Enough entries to need several buffers' worth of native enumeration.
  support::TempDir dir;
  constexpr int count = 700;
  for (int i = 0; i < count; ++i) {
    REQUIRE(dir.write("file-" + std::to_string(i) + ".txt", std::string(static_cast<std::size_t>(i % 7), 'x')));
  }
  std::vector<DirectoryEntry> const entries = listed(dir.path());
  REQUIRE(entries.size() == count);
  for (int i = 0; i < count; ++i) {
    DirectoryEntry const *entry = find(entries, "file-" + std::to_string(i) + ".txt");
    REQUIRE(entry != nullptr);
    CHECK(entry->size == static_cast<std::uint64_t>(i % 7));
  }
}

TEST_CASE("the_native_and_the_portable_listing_agree") {
  support::TempDir dir;
  REQUIRE(dir.write("one.txt", "1"));
  REQUIRE(dir.write("two.txt", "22"));
  REQUIRE(dir.write("sub/three.txt", "333"));
  REQUIRE(dir.write("\xE6\x97\xA5\xE6\x9C\xAC/\xE8\xAA\x9E.txt", "4444"));

  for (fs::path const &directory : {dir.path(), dir.at("sub"), dir.at("\xE6\x97\xA5\xE6\x9C\xAC")}) {
    CAPTURE(directory.string());
    std::vector<DirectoryEntry> const native = listed(directory);
    auto portableResult = listDirectoryPortable(directory);
    REQUIRE(portableResult.has_value());
    std::vector<DirectoryEntry> const portable = sorted(std::move(*portableResult));

    REQUIRE(native.size() == portable.size());
    for (std::size_t i = 0; i < native.size(); ++i) {
      CHECK(native[i].name == portable[i].name);
      CHECK(native[i].kind == portable[i].kind);
      CHECK(native[i].size == portable[i].size);
      CHECK(native[i].validName == portable[i].validName);
    }
  }
}

TEST_CASE("a_missing_directory_or_a_file_is_an_error_that_names_it") {
  support::TempDir dir;
  REQUIRE(dir.write("file.txt", "x"));

  for (fs::path const &path : {dir.at("nope"), dir.at("file.txt")}) {
    CAPTURE(path.string());
    auto native = listDirectory(path);
    REQUIRE_FALSE(native.has_value());
    CHECK(native.error().find("cannot list") != std::string::npos);

    auto portable = listDirectoryPortable(path);
    REQUIRE_FALSE(portable.has_value());
    CHECK(portable.error().find("cannot list") != std::string::npos);
  }
}

TEST_CASE("the_modification_stamp_changes_when_a_file_is_rewritten") {
  support::TempDir dir;
  REQUIRE(dir.write("changed.txt", "aaa"));
  REQUIRE(dir.write("same.txt", "bbb"));

  std::vector<DirectoryEntry> const before = listed(dir.path());

  // Rewrite with the same size, and make the time differ by a lot, so the test does not depend on the clock's tick.
  REQUIRE(dir.write("changed.txt", "ccc"));
  fs::last_write_time(dir.at("changed.txt"), fs::last_write_time(dir.at("changed.txt")) + std::chrono::hours(1));

  std::vector<DirectoryEntry> const after = listed(dir.path());
  CHECK(find(before, "changed.txt")->size == find(after, "changed.txt")->size);
  CHECK(find(before, "changed.txt")->modified != find(after, "changed.txt")->modified);
  CHECK(find(before, "same.txt")->modified == find(after, "same.txt")->modified);
}

TEST_CASE("a_link_to_a_folder_is_reported_as_a_link_not_a_folder") {
  support::TempDir dir;
  REQUIRE(dir.write("outside/secret.txt", "secret"));
  REQUIRE(dir.write("layer/real.txt", "real"));
  if (!dir.linkDirectory("layer/jump", dir.at("outside"))) {
    MESSAGE("skipped: this system would not make a link to a folder");
    return;
  }

  std::vector<DirectoryEntry> const entries = listed(dir.at("layer"));
  REQUIRE(entries.size() == 2);
  CHECK(find(entries, "real.txt")->kind == EntryKind::File);
  REQUIRE(find(entries, "jump") != nullptr);
  CHECK(find(entries, "jump")->kind == EntryKind::Link);

#if !defined(_WIN32)
  // The portable listing sees a symbolic link. (On Windows it takes a junction for a folder: that is why the native
  // listing exists.)
  auto portable = listDirectoryPortable(dir.at("layer"));
  REQUIRE(portable.has_value());
  CHECK(find(*portable, "jump")->kind == EntryKind::Link);
#endif
}

TEST_CASE("a_symbolic_link_to_a_file_is_reported_as_a_link") {
  support::TempDir dir;
  REQUIRE(dir.write("outside/secret.txt", "secret"));
  REQUIRE(dir.write("layer/real.txt", "real"));
  if (!dir.linkFile("layer/filelink.txt", dir.at("outside/secret.txt"))) {
    MESSAGE("skipped: this system would not make a symbolic link to a file (Windows needs administrator rights)");
    return;
  }

  std::vector<DirectoryEntry> const entries = listed(dir.at("layer"));
  REQUIRE(find(entries, "filelink.txt") != nullptr);
  CHECK(find(entries, "filelink.txt")->kind == EntryKind::Link);
  CHECK(find(entries, "real.txt")->kind == EntryKind::File);
}

TEST_CASE("a_file_of_several_gigabytes_is_listed_with_its_whole_size") {
  support::TempDir dir;
  // Past 4 GiB, so that the high half of the size matters: a size kept in 32 bits would come out as 1 GiB + 123.
  constexpr std::uint64_t size = (std::uint64_t{5} << 30) + 123;
  if (!dir.makeSparseFile("huge.bin", size)) {
    MESSAGE("skipped: this file system would not make a sparse file of 5 GiB");
    return;
  }

  std::vector<DirectoryEntry> const native = listed(dir.path());
  REQUIRE(native.size() == 1);
  CHECK(native[0].kind == EntryKind::File);
  CHECK(native[0].size == size);

  auto portable = listDirectoryPortable(dir.path());
  REQUIRE(portable.has_value());
  REQUIRE(portable->size() == 1);
  CHECK((*portable)[0].size == size);
}

TEST_CASE("a_listing_stops_one_entry_past_what_it_was_allowed") {
  support::TempDir dir;
  for (int i = 0; i < 50; ++i) {
    REQUIRE(dir.write("f" + std::to_string(i) + ".txt", "x"));
  }

  using Lister = std::expected<std::vector<DirectoryEntry>, std::string> (*)(fs::path const &, std::size_t);
  for (Lister const lister : {static_cast<Lister>(listDirectory), static_cast<Lister>(listDirectoryPortable)}) {
    // Over the allowance, it reads just one entry more than allowed: enough to tell, and no more.
    for (std::size_t const allowed : {std::size_t{0}, std::size_t{1}, std::size_t{20}, std::size_t{49}}) {
      CAPTURE(allowed);
      auto result = lister(dir.path(), allowed);
      REQUIRE(result.has_value());
      CHECK(result->size() == allowed + 1);
    }
    // At or under it, everything.
    for (std::size_t const allowed : {std::size_t{50}, std::size_t{51}, std::size_t{100000}}) {
      CAPTURE(allowed);
      auto result = lister(dir.path(), allowed);
      REQUIRE(result.has_value());
      CHECK(result->size() == 50);
    }
  }
}
