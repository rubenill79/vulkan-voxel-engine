#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include <doctest/doctest.h>
#include "Support/TempDir.hpp"
#include "VFS/Source.hpp"
#include "VFS/Vfs.hpp"

namespace {

namespace fs = std::filesystem;
using vfs::Change;
using vfs::ChangeKind;
using vfs::Error;
using vfs::ErrorCode;
using vfs::FileStat;
using vfs::Limits;
using vfs::Report;
using vfs::SkipReason;
using vfs::Vfs;

template <typename T> T must(std::expected<T, Error> result) {
  INFO((result ? std::string() : result.error().message));
  REQUIRE(result.has_value());
  return std::move(*result);
}

ErrorCode failureOf(auto const &result) {
  REQUIRE_FALSE(result.has_value());
  return result.error().code;
}

using Lines = std::vector<std::string>;

Lines describe(std::vector<Change> const &changes) {
  Lines lines;
  for (Change const &change : changes) {
    char const mark = change.kind == ChangeKind::Added ? '+' : change.kind == ChangeKind::Modified ? '~' : '-';
    lines.push_back(mark + change.path);
  }
  return lines;
}

Lines paths(std::vector<FileStat> const &stats) {
  Lines result;
  for (FileStat const &stat : stats) {
    result.push_back(stat.path);
  }
  return result;
}

std::string readText(Vfs const &files, std::string_view path) {
  auto result = files.read(path);
  if (!result) {
    return "<error: " + result.error().message + ">";
  }
  return std::string(reinterpret_cast<char const *>(result->data()), result->size());
}

// Push a file's modification time far from where it was, so that a test never depends on the clock's tick.
void age(fs::path const &file, std::chrono::hours by = std::chrono::hours(1)) {
  fs::last_write_time(file, fs::last_write_time(file) + by);
}

} // namespace

TEST_CASE("a_folder_is_scanned_with_everything_below_it") {
  support::TempDir dir;
  REQUIRE(dir.write("top.txt", "hello"));
  REQUIRE(dir.write("Data/blocks.ini", "[stone]"));
  REQUIRE(dir.write("Data/deep/er/still.txt", "x"));
  REQUIRE(dir.write("empty.bin", ""));
  // Names that are not ASCII: the virtual paths are UTF-8 whatever the system calls them inside.
  REQUIRE(dir.write("caf\xC3\xA9/\xC3\xA7.txt", "accent"));
  REQUIRE(dir.write("\xE6\x97\xA5\xE6\x9C\xAC/\xE8\xAA\x9E.txt", "nihon"));

  Vfs files;
  Report const report = must(files.mount("base", vfs::directorySource(dir.path())));
  CHECK(report.skipped.empty());
  CHECK(report.errors.empty());

  CHECK(paths(must(files.walk())) == Lines{"Data/blocks.ini", "Data/deep/er/still.txt", "caf\xC3\xA9/\xC3\xA7.txt",
                                          "empty.bin", "top.txt", "\xE6\x97\xA5\xE6\x9C\xAC/\xE8\xAA\x9E.txt"});
  CHECK(must(files.stat("top.txt")).info.size == 5);
  CHECK(must(files.stat("empty.bin")).info.size == 0);
  CHECK(readText(files, "top.txt") == "hello");
  CHECK(readText(files, "Data/deep/er/still.txt") == "x");
  CHECK(readText(files, "caf\xC3\xA9/\xC3\xA7.txt") == "accent");
  CHECK(readText(files, "\xE6\x97\xA5\xE6\x9C\xAC/\xE8\xAA\x9E.txt") == "nihon");
  CHECK(readText(files, "empty.bin").empty());
  CHECK(files.isDirectory("Data/deep"));
}

TEST_CASE("a_file_is_read_byte_for_byte") {
  support::TempDir dir;
  // Zero bytes, a carriage return before a line feed, a Ctrl-Z, high bytes: nothing may be translated or cut.
  std::vector<std::byte> original;
  for (int i = 0; i < 256; ++i) {
    original.push_back(static_cast<std::byte>(i));
  }
  for (int i = 0; i < 3000; ++i) {
    original.push_back(static_cast<std::byte>(i % 3 == 0 ? '\r' : i % 3 == 1 ? '\n' : 0x1A));
  }
  REQUIRE(dir.writeBytes("blob.bin", original));

  Vfs files;
  must(files.mount("base", vfs::directorySource(dir.path())));
  std::vector<std::byte> const read = must(files.read("blob.bin"));
  CHECK(read.size() == original.size());
  CHECK(read == original);
  CHECK(must(files.stat("blob.bin")).info.size == original.size());
}

TEST_CASE("a_name_has_to_match_in_case_even_on_a_system_that_does_not_care") {
  support::TempDir dir;
  REQUIRE(dir.write("Textures/Grass.png", "g"));

  Vfs files;
  must(files.mount("base", vfs::directorySource(dir.path())));
  CHECK(readText(files, "Textures/Grass.png") == "g");
  CHECK_FALSE(files.exists("Textures/grass.png"));
  CHECK_FALSE(files.exists("textures/Grass.png"));
  CHECK(failureOf(files.read("Textures/grass.png")) == ErrorCode::NotFound);
}

TEST_CASE("a_folder_that_is_missing_or_not_a_folder_cannot_be_mounted") {
  support::TempDir dir;
  REQUIRE(dir.write("file.txt", "x"));

  Vfs files;
  auto missing = files.mount("missing", vfs::directorySource(dir.at("nope")));
  REQUIRE_FALSE(missing.has_value());
  CHECK(missing.error().code == ErrorCode::NotFound);
  CHECK(missing.error().message.find("missing") != std::string::npos);

  auto notAFolder = files.mount("file", vfs::directorySource(dir.at("file.txt")));
  REQUIRE_FALSE(notAFolder.has_value());
  CHECK(notAFolder.error().code == ErrorCode::Io);

  CHECK(files.layers().empty());
}

TEST_CASE("an_empty_folder_mounts_and_has_no_files") {
  support::TempDir dir;
  Vfs files;
  Report const report = must(files.mount("base", vfs::directorySource(dir.path())));
  CHECK(report.changes.empty());
  CHECK(files.fileCount() == 0);
  CHECK(files.layers() == Lines{"base"});
}

TEST_CASE("a_link_inside_a_folder_is_not_followed") {
  support::TempDir dir;
  REQUIRE(dir.write("outside/secret.txt", "secret"));
  REQUIRE(dir.write("outside/deeper/more.txt", "more"));
  REQUIRE(dir.write("layer/real.txt", "real"));
  REQUIRE(dir.write("layer/sub/ok.txt", "ok"));
  if (!dir.linkDirectory("layer/jump", dir.at("outside"))) {
    MESSAGE("skipped: this system would not make a link to a folder");
    return;
  }
  bool const fileLinked = dir.linkFile("layer/sub/filelink.txt", dir.at("outside/secret.txt"));

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.at("layer"))));

  // Only what is really inside the folder is there.
  CHECK(paths(must(files.walk())) == Lines{"real.txt", "sub/ok.txt"});
  CHECK_FALSE(files.exists("jump/secret.txt"));
  CHECK_FALSE(files.exists("jump/deeper/more.txt"));
  CHECK_FALSE(files.exists("sub/filelink.txt"));
  CHECK(failureOf(files.read("jump/secret.txt")) == ErrorCode::NotFound);

  // And the links are reported, so the author of the mod can see why.
  std::size_t const expectedLinks = fileLinked ? 2 : 1;
  REQUIRE(report.skipped.size() == expectedLinks);
  for (vfs::Skipped const &skipped : report.skipped) {
    CHECK(skipped.layer == "mod");
    CHECK(skipped.reason == SkipReason::Link);
  }
  CHECK(report.skipped[0].path == "jump");
  if (fileLinked) {
    CHECK(report.skipped[1].path == "sub/filelink.txt");
  }
  if (!fileLinked) {
    MESSAGE("the link to a file was not tried: this system would not make one (Windows needs administrator rights)");
  }
}

TEST_CASE("a_link_to_a_file_outside_the_folder_is_not_followed") {
  support::TempDir dir;
  REQUIRE(dir.write("outside/secret.txt", "secret"));
  REQUIRE(dir.write("layer/real.txt", "real"));
  if (!dir.linkFile("layer/filelink.txt", dir.at("outside/secret.txt"))) {
    MESSAGE("skipped: this system would not make a symbolic link to a file (Windows needs administrator rights)");
    return;
  }

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.at("layer"))));
  CHECK(paths(must(files.walk())) == Lines{"real.txt"});
  REQUIRE(report.skipped.size() == 1);
  CHECK(report.skipped[0].path == "filelink.txt");
  CHECK(report.skipped[0].reason == SkipReason::Link);
}

#if !defined(_WIN32)
TEST_CASE("names_the_system_can_hold_but_the_rules_refuse_are_skipped") {
  // Not on Windows: there such a name cannot be made by ordinary means (a colon would start an alternate data stream).
  support::TempDir dir;
  REQUIRE(dir.write("fine.txt", "x"));
  REQUIRE(dir.write("we:ird.txt", "x"));
  REQUIRE(dir.write("back\\slash.txt", "x"));
  REQUIRE(dir.write("badname*/inside.txt", "x"));
  REQUIRE(dir.write("bad\xFF" "utf8.txt", "x"));

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.path())));
  CHECK(paths(must(files.walk())) == Lines{"fine.txt"});
  CHECK(report.skipped.size() == 4);
  for (vfs::Skipped const &skipped : report.skipped) {
    CHECK(skipped.reason == SkipReason::InvalidPath);
  }
}
#endif

TEST_CASE("changes_on_disk_are_found_by_a_rescan") {
  support::TempDir dir;
  REQUIRE(dir.write("keep.txt", "keep"));
  REQUIRE(dir.write("edit.txt", "before"));
  REQUIRE(dir.write("same-size.txt", "aaaa"));
  REQUIRE(dir.write("gone.txt", "gone"));

  Vfs files;
  must(files.mount("base", vfs::directorySource(dir.path())));
  CHECK(files.rescan().changes.empty());

  REQUIRE(dir.write("edit.txt", "after, longer")); // a different size
  REQUIRE(dir.write("same-size.txt", "bbbb"));     // the same size: only the stamp can tell
  age(dir.at("same-size.txt"));
  REQUIRE(dir.write("sub/new.txt", "new"));
  fs::remove(dir.at("gone.txt"));

  Report const report = files.rescan();
  CHECK(describe(report.changes) == Lines{"~edit.txt", "-gone.txt", "~same-size.txt", "+sub/new.txt"});
  CHECK(readText(files, "edit.txt") == "after, longer");
  CHECK(readText(files, "same-size.txt") == "bbbb");
  CHECK(files.rescan().changes.empty());
}

TEST_CASE("a_file_deleted_after_the_scan_is_noticed_when_it_is_read_and_when_rescanning") {
  support::TempDir dir;
  REQUIRE(dir.write("a.txt", "a"));
  Vfs files;
  must(files.mount("base", vfs::directorySource(dir.path())));

  fs::remove(dir.at("a.txt"));
  CHECK(files.exists("a.txt")); // the index has not been told
  CHECK(failureOf(files.read("a.txt")) == ErrorCode::NotFound);
  CHECK(describe(files.rescan().changes) == Lines{"-a.txt"});
  CHECK_FALSE(files.exists("a.txt"));
}

TEST_CASE("a_mod_folder_over_a_base_folder_end_to_end") {
  support::TempDir dir;
  REQUIRE(dir.write("base/Textures/grass.png", "base grass"));
  REQUIRE(dir.write("base/Data/blocks.ini", "base blocks"));
  REQUIRE(dir.write("base/Data/items.ini", "base items"));
  REQUIRE(dir.write("mod/Data/blocks.ini", "mod blocks"));
  REQUIRE(dir.write("mod/Data/extra.ini", "mod extra"));
  REQUIRE(dir.write("mod/Textures/new.png", "mod new"));

  Vfs files;
  Report const base = must(files.mount("base", vfs::directorySource(dir.at("base"))));
  CHECK(describe(base.changes) == Lines{"+Data/blocks.ini", "+Data/items.ini", "+Textures/grass.png"});
  Report const mod = must(files.mount("mod", vfs::directorySource(dir.at("mod"))));
  CHECK(describe(mod.changes) == Lines{"~Data/blocks.ini", "+Data/extra.ini", "+Textures/new.png"});

  // The mod replaces one file, adds two, and leaves the rest alone.
  CHECK(readText(files, "Data/blocks.ini") == "mod blocks");
  CHECK(readText(files, "Data/items.ini") == "base items");
  CHECK(readText(files, "Data/extra.ini") == "mod extra");
  CHECK(readText(files, "Textures/grass.png") == "base grass");
  CHECK(readText(files, "Textures/new.png") == "mod new");
  CHECK(files.layersOf("Data/blocks.ini").size() == 2);

  // Editing the mod's file is a change; editing the base file under it is not.
  REQUIRE(dir.write("mod/Data/blocks.ini", "mod blocks, edited"));
  age(dir.at("mod/Data/blocks.ini"));
  CHECK(describe(files.rescan().changes) == Lines{"~Data/blocks.ini"});
  CHECK(readText(files, "Data/blocks.ini") == "mod blocks, edited");

  REQUIRE(dir.write("base/Data/blocks.ini", "base blocks, edited"));
  age(dir.at("base/Data/blocks.ini"));
  CHECK(files.rescan().changes.empty());
  CHECK(readText(files, "Data/blocks.ini") == "mod blocks, edited");

  // The mod's folder is deleted while it is mounted: reported, and the layer keeps what it had.
  fs::remove_all(dir.at("mod"));
  Report const lost = files.rescan();
  REQUIRE(lost.errors.size() == 1);
  CHECK(lost.errors[0].layer == "mod");
  CHECK(lost.errors[0].error.code == ErrorCode::NotFound);
  CHECK(lost.changes.empty());
  CHECK(files.exists("Data/extra.ini"));

  // Unmounting it puts the base game back and takes the mod's own files away.
  Report const gone = must(files.unmount("mod"));
  CHECK(describe(gone.changes) == Lines{"~Data/blocks.ini", "-Data/extra.ini", "-Textures/new.png"});
  CHECK(readText(files, "Data/blocks.ini") == "base blocks, edited");
  CHECK(files.layers() == Lines{"base"});
}

TEST_CASE("a_relative_folder_keeps_pointing_where_it_did_when_the_source_was_made") {
  support::TempDir dir;
  REQUIRE(dir.write("a.txt", "a"));

  // The program's working folder is global state: put it back whatever happens.
  struct Restore {
    fs::path before = fs::current_path();
    ~Restore() {
      std::error_code error;
      fs::current_path(before, error);
    }
  } const restore;

  Vfs files;
  fs::current_path(dir.path());
  must(files.mount("base", vfs::directorySource(".")));

  fs::current_path(restore.before); // the program moves on; the source must not follow it
  Report const report = files.rescan();
  CHECK(report.errors.empty());
  CHECK(report.changes.empty());
  CHECK(readText(files, "a.txt") == "a");
}

TEST_CASE("a_folder_that_is_itself_a_link_can_be_mounted") {
  // A developer links a mod's folder into the mods directory. The rule is about what is inside a layer, not the layer.
  support::TempDir dir;
  REQUIRE(dir.write("real/a.txt", "a"));
  REQUIRE(dir.write("real/sub/b.txt", "b"));
  if (!dir.linkDirectory("mods/mymod", dir.at("real"))) {
    MESSAGE("skipped: this system would not make a link to a folder");
    return;
  }

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.at("mods/mymod"))));
  CHECK(report.skipped.empty());
  CHECK(paths(must(files.walk())) == Lines{"a.txt", "sub/b.txt"});
  CHECK(readText(files, "a.txt") == "a");
  CHECK(readText(files, "sub/b.txt") == "b");
  CHECK(files.rescan().changes.empty());
}

TEST_CASE("a_link_back_to_the_folder_or_above_it_does_not_loop") {
  support::TempDir dir;
  REQUIRE(dir.write("layer/real.txt", "real"));
  REQUIRE(dir.write("layer/sub/ok.txt", "ok"));
  bool const toItself = dir.linkDirectory("layer/loop", dir.at("layer"));
  bool const toAbove = dir.linkDirectory("layer/sub/up", dir.path());
  if (!toItself || !toAbove) {
    MESSAGE("skipped: this system would not make a link to a folder");
    return;
  }

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.at("layer"))));

  // Followed, either of them would repeat the folder inside itself again and again.
  CHECK(paths(must(files.walk())) == Lines{"real.txt", "sub/ok.txt"});
  REQUIRE(report.skipped.size() == 2);
  CHECK(report.skipped[0].path == "loop");
  CHECK(report.skipped[0].reason == SkipReason::Link);
  CHECK(report.skipped[1].path == "sub/up");
  CHECK(report.skipped[1].reason == SkipReason::Link);
  CHECK(files.rescan().changes.empty());
}

TEST_CASE("a_file_of_several_gigabytes_is_left_out_of_a_mod_and_never_read") {
  support::TempDir dir;
  constexpr std::uint64_t size = std::uint64_t{5} << 30;
  REQUIRE(dir.write("small.txt", "small"));
  if (!dir.makeSparseFile("huge.bin", size)) {
    MESSAGE("skipped: this file system would not make a sparse file of 5 GiB");
    return;
  }

  // A mod's limits: the file is reported and does not exist, so no read can ever be asked to hold it.
  Vfs mod;
  Report const report = must(mod.mount("mod", vfs::directorySource(dir.path())));
  CHECK(paths(must(mod.walk())) == Lines{"small.txt"});
  REQUIRE(report.skipped.size() == 1);
  CHECK(report.skipped[0].path == "huge.bin");
  CHECK(report.skipped[0].reason == SkipReason::TooLarge);
  CHECK(failureOf(mod.read("huge.bin")) == ErrorCode::NotFound);

  // A layer that allows it lists the file with its whole size. (Nothing here reads it: that would be 5 GiB of memory.)
  Vfs trusted;
  must(trusted.mount("base", vfs::directorySource(dir.path()), Limits::trusted()));
  CHECK(must(trusted.stat("huge.bin")).info.size == size);
}

TEST_CASE("a_file_that_becomes_huge_after_the_scan_is_refused_before_any_memory_is_set_aside") {
  support::TempDir dir;
  REQUIRE(dir.write("grow.bin", "tiny"));
  Vfs files;
  must(files.mount("mod", vfs::directorySource(dir.path()), Limits{.maxFileSize = 1 << 20}));
  CHECK(readText(files, "grow.bin") == "tiny");

  fs::remove(dir.at("grow.bin"));
  if (!dir.makeSparseFile("grow.bin", std::uint64_t{5} << 30)) {
    MESSAGE("skipped: this file system would not make a sparse file of 5 GiB");
    return;
  }

  // The index still says 4 bytes. Without the check this would try to read 5 GiB.
  auto refused = files.read("grow.bin");
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  // And it is the size limit that said no, not an allocation that happened to fail.
  CHECK(refused.error().message.find("allowed") != std::string::npos);

  Report const report = files.rescan();
  CHECK(describe(report.changes) == Lines{"-grow.bin"});
  REQUIRE(report.skipped.size() == 1);
  CHECK(report.skipped[0].reason == SkipReason::TooLarge);
}

TEST_CASE("a_folder_with_too_many_entries_is_refused") {
  support::TempDir dir;
  for (int i = 0; i < 300; ++i) {
    REQUIRE(dir.write("flat/f" + std::to_string(i) + ".txt", "x"));
  }
  Vfs files;
  auto refused = files.mount("flat", vfs::directorySource(dir.at("flat")), Limits{.maxEntries = 100});
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  CHECK(files.layers().empty());

  // The count is for the whole layer, not for each folder in it: no folder has more than 40 entries, and the files
  // alone (120) are under the limit, so only the three folders, added to them, take it over.
  for (int folder = 0; folder < 3; ++folder) {
    for (int i = 0; i < 40; ++i) {
      REQUIRE(dir.write("nested/d" + std::to_string(folder) + "/f" + std::to_string(i) + ".txt", "x"));
    }
  }
  CHECK(failureOf(files.mount("nested", vfs::directorySource(dir.at("nested")), Limits{.maxEntries = 122})) ==
        ErrorCode::LimitExceeded); // 120 files and 3 folders
  must(files.mount("nested", vfs::directorySource(dir.at("nested")), Limits{.maxEntries = 123}));
  CHECK(files.fileCount() == 120);
}

TEST_CASE("folders_count_as_entries_and_the_limit_itself_is_allowed") {
  support::TempDir dir;
  for (int i = 0; i < 120; ++i) {
    REQUIRE(dir.makeDirectory("empty/e" + std::to_string(i)));
  }
  Vfs files;
  CHECK(failureOf(files.mount("empty", vfs::directorySource(dir.at("empty")), Limits{.maxEntries = 100})) ==
        ErrorCode::LimitExceeded);

  for (int i = 0; i < 100; ++i) {
    REQUIRE(dir.write("exact/f" + std::to_string(i) + ".txt", "x"));
  }
  must(files.mount("exact", vfs::directorySource(dir.at("exact")), Limits{.maxEntries = 100}));
  REQUIRE(dir.write("exact/one-more.txt", "x"));
  Report const report = files.rescan();
  REQUIRE(report.errors.size() == 1);
  CHECK(report.errors[0].error.code == ErrorCode::LimitExceeded);
  CHECK(files.fileCount() == 100);
}

TEST_CASE("a_folder_nested_too_deeply_is_not_entered") {
  support::TempDir dir;
  REQUIRE(dir.write("f1.txt", "1"));
  REQUIRE(dir.write("a/f2.txt", "2"));
  REQUIRE(dir.write("a/b/f3.txt", "3"));
  REQUIRE(dir.write("a/b/c/f4.txt", "4"));
  REQUIRE(dir.write("a/b/c/d/f5.txt", "5"));

  Vfs files;
  Report const report = must(files.mount("mod", vfs::directorySource(dir.path()), Limits{.maxDepth = 3}));
  CHECK(paths(must(files.walk())) == Lines{"a/b/f3.txt", "a/f2.txt", "f1.txt"});
  // The folder whose files would all be too deep is reported once, and what is below it is not even listed.
  REQUIRE(report.skipped.size() == 1);
  CHECK(report.skipped[0].path == "a/b/c");
  CHECK(report.skipped[0].reason == SkipReason::TooDeep);
}
