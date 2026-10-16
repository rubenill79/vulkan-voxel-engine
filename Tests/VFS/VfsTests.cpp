#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <doctest/doctest.h>
#include "VFS/Source.hpp"
#include "VFS/Vfs.hpp"

namespace {

using vfs::Change;
using vfs::ChangeKind;
using vfs::Error;
using vfs::ErrorCode;
using vfs::FileInfo;
using vfs::FileStat;
using vfs::Limits;
using vfs::ListEntry;
using vfs::MemorySource;
using vfs::Report;
using vfs::SkipReason;
using vfs::Source;
using vfs::Vfs;

// Unwraps a result that the test needs to have succeeded, and shows the error if it did not.
template <typename T> T must(std::expected<T, Error> result) {
  INFO((result ? std::string() : result.error().message));
  REQUIRE(result.has_value());
  return std::move(*result);
}

ErrorCode failureOf(auto const &result) {
  REQUIRE_FALSE(result.has_value());
  return result.error().code;
}

std::string text(std::vector<std::byte> const &bytes) {
  return std::string(reinterpret_cast<char const *>(bytes.data()), bytes.size());
}

// What a read gives, as text; a failed read shows as "<code>", so a wrong result reads clearly in a failure.
std::string readText(Vfs const &files, std::string_view path) {
  auto result = files.read(path);
  if (!result) {
    return "<error " + std::to_string(static_cast<int>(result.error().code)) + ": " + result.error().message + ">";
  }
  return text(*result);
}

std::shared_ptr<MemorySource> memory(std::initializer_list<std::pair<std::string_view, std::string_view>> files) {
  auto source = std::make_shared<MemorySource>();
  for (auto const &[path, content] : files) {
    source->setText(std::string(path), content);
  }
  return source;
}

// "+a" added, "~a" modified, "-a" removed: a report in one comparable line per path.
std::vector<std::string> describe(std::vector<Change> const &changes) {
  std::vector<std::string> lines;
  for (Change const &change : changes) {
    char const mark = change.kind == ChangeKind::Added ? '+' : change.kind == ChangeKind::Modified ? '~' : '-';
    lines.push_back(mark + change.path);
  }
  return lines;
}

using Lines = std::vector<std::string>;

Report mountOk(Vfs &files, std::string name, std::shared_ptr<Source> source) {
  return must(files.mount(std::move(name), std::move(source)));
}

std::vector<std::string> paths(std::vector<FileStat> const &stats) {
  std::vector<std::string> result;
  for (FileStat const &stat : stats) {
    result.push_back(stat.path);
  }
  return result;
}

std::vector<std::string> names(std::vector<ListEntry> const &entries) {
  std::vector<std::string> result;
  for (ListEntry const &entry : entries) {
    result.push_back(entry.directory ? entry.name + "/" : entry.name);
  }
  return result;
}

// A source that can be told to fail, for a folder that disappears or a disk that hiccups.
class FlakySource final : public Source {
public:
  std::shared_ptr<MemorySource> inner = std::make_shared<MemorySource>();
  std::atomic<bool> failing{false};

  std::expected<vfs::Scan, Error> scan(vfs::Limits const &limits) const override {
    if (failing) {
      return std::unexpected(Error{ErrorCode::Io, "the disk is gone"});
    }
    return inner->scan(limits);
  }

  std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const override {
    return inner->read(path, maxSize);
  }
};

// A source that lists its files, and what it skipped, backwards, as an operating system is free to.
class BackwardsSource final : public Source {
public:
  std::expected<vfs::Scan, Error> scan(vfs::Limits const &) const override {
    vfs::Scan scan;
    scan.files = {{"z.txt", FileInfo{1, 1}}, {"m/n.txt", FileInfo{2, 1}}, {"a.txt", FileInfo{3, 1}}};
    scan.skipped = {{"zz", SkipReason::Link}, {"mm", SkipReason::Unreadable}, {"aa", SkipReason::Link}};
    return scan;
  }

  std::expected<std::vector<std::byte>, Error> read(std::string_view, std::uint64_t) const override {
    return std::unexpected(Error{ErrorCode::NotFound, "nothing to read"});
  }
};

// A source that remembers what the file system asked of it, to see which limits are passed down.
class SpySource final : public Source {
public:
  std::shared_ptr<MemorySource> inner = std::make_shared<MemorySource>();
  mutable Limits scannedWith;
  mutable std::uint64_t readWith = 0;

  std::expected<vfs::Scan, Error> scan(Limits const &limits) const override {
    scannedWith = limits;
    return inner->scan(limits);
  }

  std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const override {
    readWith = maxSize;
    return inner->read(path, maxSize);
  }
};

} // namespace

TEST_CASE("a_report_and_a_listing_come_out_sorted_whatever_order_a_source_lists_in") {
  Vfs files;
  Report const report = mountOk(files, "odd", std::make_shared<BackwardsSource>());
  REQUIRE(report.skipped.size() == 3);
  CHECK(report.skipped[0].path == "aa");
  CHECK(report.skipped[1].path == "mm");
  CHECK(report.skipped[2].path == "zz");
  CHECK(report.skipped[1].reason == SkipReason::Unreadable);
  CHECK(describe(report.changes) == Lines{"+a.txt", "+m/n.txt", "+z.txt"});
  CHECK(paths(must(files.walk())) == Lines{"a.txt", "m/n.txt", "z.txt"});
}

TEST_CASE("a_layer_on_top_wins_and_can_add_files") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "base A"}, {"B.txt", "base B"}}));
  mountOk(files, "mod", memory({{"B.txt", "mod B"}, {"C.txt", "mod C"}}));

  CHECK(readText(files, "A.txt") == "base A");
  CHECK(readText(files, "B.txt") == "mod B");
  CHECK(readText(files, "C.txt") == "mod C");

  CHECK(must(files.stat("A.txt")).layer == "base");
  CHECK(must(files.stat("B.txt")).layer == "mod");
  CHECK(must(files.stat("C.txt")).layer == "mod");
  CHECK(must(files.stat("B.txt")).info.size == 5);

  CHECK(files.layers() == Lines{"base", "mod"});
  CHECK(files.fileCount() == 3);
  CHECK(files.exists("A.txt"));
  CHECK_FALSE(files.exists("D.txt"));
  CHECK(paths(must(files.walk())) == Lines{"A.txt", "B.txt", "C.txt"});
}

TEST_CASE("layersof_gives_every_version_of_a_file_top_first") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "1"}, {"B.txt", "base"}}));
  mountOk(files, "modOne", memory({{"B.txt", "one"}}));
  mountOk(files, "modTwo", memory({{"B.txt", "two!"}, {"C.txt", "c"}}));

  std::vector<FileStat> const b = files.layersOf("B.txt");
  REQUIRE(b.size() == 3);
  CHECK(b[0].layer == "modTwo");
  CHECK(b[0].info.size == 4);
  CHECK(b[1].layer == "modOne");
  CHECK(b[2].layer == "base");
  CHECK(b[0].path == "B.txt");

  CHECK(files.layersOf("A.txt").size() == 1);
  CHECK(files.layersOf("C.txt").size() == 1);
  CHECK(files.layersOf("nope").empty());
  CHECK(files.layersOf("../B.txt").empty());
}

TEST_CASE("the_layer_mounted_last_is_on_top_and_remounting_changes_the_order") {
  Vfs files;
  mountOk(files, "first", memory({{"F.txt", "first"}}));
  mountOk(files, "second", memory({{"F.txt", "second"}}));
  mountOk(files, "third", memory({{"F.txt", "third"}}));
  CHECK(readText(files, "F.txt") == "third");

  // To put "second" on top, take it out and mount it again.
  auto second = memory({{"F.txt", "second"}});
  must(files.unmount("second"));
  CHECK(readText(files, "F.txt") == "third");
  mountOk(files, "second", second);
  CHECK(readText(files, "F.txt") == "second");
  CHECK(files.layers() == Lines{"first", "third", "second"});
}

TEST_CASE("mounting_reports_the_files_it_adds_and_the_ones_it_hides") {
  Vfs files;
  Report const base = mountOk(files, "base", memory({{"A.txt", "a"}, {"Data/b.ini", "b"}, {"Data/c.ini", "c"}}));
  CHECK(describe(base.changes) == Lines{"+A.txt", "+Data/b.ini", "+Data/c.ini"});

  Report const mod = mountOk(files, "mod", memory({{"Data/b.ini", "B"}, {"Data/new.ini", "n"}, {"Zed.txt", "z"}}));
  CHECK(describe(mod.changes) == Lines{"~Data/b.ini", "+Data/new.ini", "+Zed.txt"});
  CHECK(mod.skipped.empty());
  CHECK(mod.errors.empty());
}

TEST_CASE("unmounting_restores_what_the_layer_hid_and_removes_what_it_added") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "base A"}, {"B.txt", "base B"}}));
  mountOk(files, "mod", memory({{"B.txt", "mod B"}, {"C.txt", "mod C"}}));

  Report const report = must(files.unmount("mod"));
  CHECK(describe(report.changes) == Lines{"~B.txt", "-C.txt"});
  CHECK(readText(files, "B.txt") == "base B");
  CHECK(files.exists("C.txt") == false);
  CHECK(files.layers() == Lines{"base"});
  CHECK(files.fileCount() == 2);

  Report const last = must(files.unmount("base"));
  CHECK(describe(last.changes) == Lines{"-A.txt", "-B.txt"});
  CHECK(files.fileCount() == 0);
  CHECK(files.layers().empty());
}

TEST_CASE("a_layer_that_hides_nothing_new_changes_nothing_when_it_goes") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "a"}}));
  mountOk(files, "empty", memory({}));
  CHECK(must(files.unmount("empty")).changes.empty());
}

TEST_CASE("mount_refuses_what_it_cannot_take") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "a"}}));

  CHECK(failureOf(files.mount("", memory({}))) == ErrorCode::InvalidArgument);
  CHECK(failureOf(files.mount("nosource", nullptr)) == ErrorCode::InvalidArgument);
  CHECK(failureOf(files.mount("base", memory({{"B.txt", "b"}}))) == ErrorCode::LayerExists);

  // None of that changed anything.
  CHECK(files.layers() == Lines{"base"});
  CHECK(files.fileCount() == 1);
  CHECK(failureOf(files.unmount("nope")) == ErrorCode::NoSuchLayer);
}

TEST_CASE("a_source_that_cannot_be_scanned_is_not_mounted") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "a"}}));

  auto flaky = std::make_shared<FlakySource>();
  flaky->inner->setText("X.txt", "x");
  flaky->failing = true;
  auto result = files.mount("flaky", flaky);
  CHECK(failureOf(result) == ErrorCode::Io);
  CHECK(result.error().message.find("flaky") != std::string::npos);
  CHECK(result.error().message.find("the disk is gone") != std::string::npos);

  CHECK(files.layers() == Lines{"base"});
  CHECK_FALSE(files.exists("X.txt"));

  // The name is free again, so mounting works once the source does.
  flaky->failing = false;
  mountOk(files, "flaky", flaky);
  CHECK(files.exists("X.txt"));
}

TEST_CASE("paths_are_matched_exactly_including_case") {
  Vfs files;
  mountOk(files, "base", memory({{"Textures/Grass.png", "g"}}));

  CHECK(files.exists("Textures/Grass.png"));
  CHECK_FALSE(files.exists("Textures/grass.png"));
  CHECK_FALSE(files.exists("textures/Grass.png"));
  CHECK(failureOf(files.read("Textures/grass.png")) == ErrorCode::NotFound);
  CHECK(failureOf(files.stat("textures/Grass.png")) == ErrorCode::NotFound);
  CHECK_FALSE(files.isDirectory("textures"));
  CHECK(files.isDirectory("Textures"));
}

TEST_CASE("paths_that_differ_only_by_case_are_found_as_collisions") {
  Vfs files;
  mountOk(files, "base", memory({{"Textures/grass.png", "1"}, {"a.txt", "1"}, {"Data/x.ini", "1"}}));
  mountOk(files, "mod", memory({{"Textures/Grass.png", "2"}, {"A.txt", "2"}, {"Textures/GRASS.png", "3"}}));

  std::vector<std::vector<std::string>> const collisions = files.caseCollisions();
  REQUIRE(collisions.size() == 2);
  CHECK(collisions[0] == Lines{"A.txt", "a.txt"});
  CHECK(collisions[1] == Lines{"Textures/GRASS.png", "Textures/Grass.png", "Textures/grass.png"});

  CHECK(Vfs().caseCollisions().empty());
}

TEST_CASE("names_that_break_the_path_rules_are_skipped_and_reported") {
  Vfs files;
  auto source = memory({{"ok.txt", "fine"},
                        {"../escape.txt", "x"},
                        {"a\\b.txt", "x"},
                        {"con.txt", "x"},
                        {"dir/", "x"},
                        {"/absolute.txt", "x"},
                        {"sub/ok2.txt", "fine"}});
  Report const report = mountOk(files, "mod", source);

  CHECK(paths(must(files.walk())) == Lines{"ok.txt", "sub/ok2.txt"});
  CHECK(describe(report.changes) == Lines{"+ok.txt", "+sub/ok2.txt"});

  REQUIRE(report.skipped.size() == 5);
  for (vfs::Skipped const &skipped : report.skipped) {
    CHECK(skipped.layer == "mod");
    CHECK(skipped.reason == SkipReason::InvalidPath);
  }
  // Sorted by path, so that the report reads the same on every system.
  CHECK(report.skipped[0].path == "../escape.txt");
  CHECK(report.skipped[1].path == "/absolute.txt");
  CHECK(report.skipped[2].path == "a\\b.txt");
  CHECK(report.skipped[3].path == "con.txt");
  CHECK(report.skipped[4].path == "dir/");

  // A rescan describes the same state of the scan again.
  Report const again = files.rescan();
  CHECK(again.changes.empty());
  CHECK(again.skipped.size() == 5);
}

TEST_CASE("every_call_refuses_a_path_that_breaks_the_rules") {
  Vfs files;
  mountOk(files, "base", memory({{"a/b.txt", "x"}}));

  for (std::string_view const path : {"", "../x", "a//b", "/a", "a/", "a\\b", "con"}) {
    CAPTURE(path);
    CHECK_FALSE(files.exists(path));
    CHECK(failureOf(files.read(path)) == ErrorCode::InvalidPath);
    CHECK(failureOf(files.stat(path)) == ErrorCode::InvalidPath);
    CHECK(files.layersOf(path).empty());
  }
  // The empty path is the root for a directory call, and only there.
  CHECK(files.list("").has_value());
  CHECK(files.walk("").has_value());
  CHECK(files.isDirectory(""));
  for (std::string_view const directory : {"../x", "a//b", "/a", "a/", "a\\b"}) {
    CAPTURE(directory);
    CHECK(failureOf(files.list(directory)) == ErrorCode::InvalidPath);
    CHECK(failureOf(files.walk(directory)) == ErrorCode::InvalidPath);
    CHECK_FALSE(files.isDirectory(directory));
  }
}

TEST_CASE("a_missing_file_a_directory_and_a_file_gone_since_the_scan_are_told_apart") {
  Vfs files;
  auto source = memory({{"Data/a.ini", "a"}, {"top.txt", "t"}});
  mountOk(files, "base", source);

  CHECK(failureOf(files.read("nope.txt")) == ErrorCode::NotFound);
  CHECK(failureOf(files.read("Data")) == ErrorCode::NotAFile);
  CHECK(failureOf(files.stat("Data")) == ErrorCode::NotAFile);
  CHECK(failureOf(files.stat("nope.txt")) == ErrorCode::NotFound);
  CHECK_FALSE(files.exists("Data")); // a directory is not a file

  // Removed from the source after the scan: the index still says it exists, the read finds out.
  source->remove("top.txt");
  CHECK(files.exists("top.txt"));
  CHECK(failureOf(files.read("top.txt")) == ErrorCode::NotFound);
  CHECK(describe(files.rescan().changes) == Lines{"-top.txt"});
  CHECK(failureOf(files.read("top.txt")) == ErrorCode::NotFound);
  CHECK_FALSE(files.exists("top.txt"));
}

TEST_CASE("a_listing_is_sorted_by_byte_and_merges_the_layers") {
  Vfs files;
  // Names chosen around the separator: '-' and '.' sort before '/', '0' right after it, and upper case before lower.
  mountOk(files, "base",
          memory({{"a/x/1.txt", "1"}, {"a/x/2.txt", "2"}, {"a-b", "-"}, {"a.txt", "."}, {"a0", "0"}, {"A", "A"},
                  {"b", "b"}, {"a/y.txt", "y"}}));
  mountOk(files, "mod", memory({{"a.txt", "mod"}, {"c/new.txt", "n"}, {"a/z.txt", "z"}}));

  std::vector<ListEntry> const root = must(files.list(""));
  CHECK(names(root) == Lines{"A", "a/", "a-b", "a.txt", "a0", "b", "c/"});
  for (ListEntry const &entry : root) {
    if (entry.name == "a.txt") {
      CHECK(entry.layer == "mod");
      CHECK(entry.info.size == 3);
    }
    if (entry.name == "a-b") {
      CHECK(entry.layer == "base");
    }
    if (entry.directory) {
      CHECK(entry.layer.empty());
      CHECK(entry.info == FileInfo{});
    }
  }

  CHECK(names(must(files.list("a"))) == Lines{"x/", "y.txt", "z.txt"});
  CHECK(names(must(files.list("a/x"))) == Lines{"1.txt", "2.txt"});
  CHECK(names(must(files.list("c"))) == Lines{"new.txt"});
}

TEST_CASE("a_listing_skips_a_deep_directory_without_losing_what_follows_it") {
  // The listing jumps over a directory's whole subtree in one step. Many files below it, and neighbours on both
  // sides, check that the jump lands exactly after it.
  Vfs files;
  auto source = std::make_shared<MemorySource>();
  for (int i = 0; i < 60; ++i) {
    source->setText("d/deep/" + std::to_string(i) + ".txt", "x");
    source->setText("d/deep/more/" + std::to_string(i) + ".txt", "x");
  }
  for (std::string_view const path : {"d-before.txt", "d.txt", "d/a.txt", "d/zzz.txt", "d0", "d00", "d1/x", "e"}) {
    source->setText(std::string(path), "x");
  }
  mountOk(files, "base", source);

  CHECK(names(must(files.list(""))) == Lines{"d/", "d-before.txt", "d.txt", "d0", "d00", "d1/", "e"});
  CHECK(names(must(files.list("d"))) == Lines{"a.txt", "deep/", "zzz.txt"});
  CHECK(names(must(files.list("d/deep"))).size() == 61);
}

TEST_CASE("listing_a_missing_directory_or_a_file_is_an_error") {
  Vfs files;
  CHECK(must(files.list("")).empty()); // the root of nothing is an empty directory
  CHECK(must(files.walk("")).empty());

  mountOk(files, "base", memory({{"Data/a.ini", "a"}}));
  CHECK(failureOf(files.list("nope")) == ErrorCode::NotFound);
  CHECK(failureOf(files.list("Data/nope")) == ErrorCode::NotFound);
  CHECK(failureOf(files.list("Data/a.ini")) == ErrorCode::NotAFile);
  CHECK(failureOf(files.walk("nope")) == ErrorCode::NotFound);
  CHECK(failureOf(files.walk("Data/a.ini")) == ErrorCode::NotAFile);
  CHECK(files.isDirectory("Data"));
  CHECK_FALSE(files.isDirectory("Data/a.ini"));
  CHECK_FALSE(files.isDirectory("nope"));
}

TEST_CASE("a_file_and_a_directory_can_share_a_name_when_two_layers_say_so") {
  Vfs files;
  mountOk(files, "base", memory({{"x", "a file"}, {"y.txt", "y"}}));
  mountOk(files, "mod", memory({{"x/inner.txt", "inside"}}));

  CHECK(readText(files, "x") == "a file");
  CHECK(readText(files, "x/inner.txt") == "inside");
  CHECK(files.exists("x"));
  CHECK(files.isDirectory("x"));

  std::vector<ListEntry> const root = must(files.list(""));
  REQUIRE(root.size() == 3);
  CHECK(names(root) == Lines{"x", "x/", "y.txt"}); // the file first
  CHECK(names(must(files.list("x"))) == Lines{"inner.txt"});
  CHECK(paths(must(files.walk())) == Lines{"x", "x/inner.txt", "y.txt"});
}

TEST_CASE("a_walk_gives_every_file_below_a_directory_in_path_order") {
  Vfs files;
  mountOk(files, "base", memory({{"a.txt", "1"}, {"a/b.txt", "2"}, {"a/c/d.txt", "3"}, {"a0", "4"}, {"a-b", "5"}}));
  mountOk(files, "mod", memory({{"a/c/e.txt", "6"}, {"a/b.txt", "7"}}));

  CHECK(paths(must(files.walk())) == Lines{"a-b", "a.txt", "a/b.txt", "a/c/d.txt", "a/c/e.txt", "a0"});
  CHECK(paths(must(files.walk("a"))) == Lines{"a/b.txt", "a/c/d.txt", "a/c/e.txt"});
  CHECK(paths(must(files.walk("a/c"))) == Lines{"a/c/d.txt", "a/c/e.txt"});

  std::vector<FileStat> const below = must(files.walk("a"));
  CHECK(below[0].layer == "mod");
  CHECK(below[1].layer == "base");
  CHECK(below[2].layer == "mod");
}

TEST_CASE("a_rescan_with_nothing_changed_reports_nothing") {
  Vfs files;
  mountOk(files, "base", memory({{"a.txt", "a"}}));
  mountOk(files, "mod", memory({{"b.txt", "b"}}));
  Report const report = files.rescan();
  CHECK(report.changes.empty());
  CHECK(report.errors.empty());
  CHECK(Vfs().rescan().changes.empty());
}

TEST_CASE("a_rescan_reports_files_added_modified_and_removed") {
  Vfs files;
  auto source = memory({{"keep.txt", "k"}, {"edit.txt", "e"}, {"touch.txt", "t"}, {"gone.txt", "g"}});
  mountOk(files, "base", source);

  source->setText("new.txt", "n");
  source->setText("edit.txt", "edited");
  source->setText("touch.txt", "t"); // the same bytes written again still counts: it is a different write
  source->remove("gone.txt");

  Report const report = files.rescan();
  CHECK(describe(report.changes) == Lines{"~edit.txt", "-gone.txt", "+new.txt", "~touch.txt"});
  CHECK(readText(files, "edit.txt") == "edited");
  CHECK(files.rescan().changes.empty()); // and once seen, it is not reported again
}

TEST_CASE("a_change_under_a_higher_layer_is_not_a_change") {
  Vfs files;
  auto base = memory({{"A.txt", "base"}, {"B.txt", "base"}});
  mountOk(files, "base", base);
  mountOk(files, "mod", memory({{"A.txt", "mod"}}));

  base->setText("A.txt", "base, edited"); // hidden by the mod's A.txt
  base->setText("B.txt", "base, edited"); // not hidden
  Report const report = files.rescan();
  CHECK(describe(report.changes) == Lines{"~B.txt"});

  // The index followed all the same: the file below shows its new size, the one that wins is untouched.
  CHECK(readText(files, "A.txt") == "mod");
  std::vector<FileStat> const versions = files.layersOf("A.txt");
  REQUIRE(versions.size() == 2);
  CHECK(versions[1].layer == "base");
  CHECK(versions[1].info.size == 12);
}

TEST_CASE("removing_the_file_that_wins_reveals_the_one_below") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "base"}}));
  auto mod = memory({{"A.txt", "mod"}});
  mountOk(files, "mod", mod);

  mod->remove("A.txt");
  CHECK(describe(files.rescan().changes) == Lines{"~A.txt"});
  CHECK(readText(files, "A.txt") == "base");
  CHECK(must(files.stat("A.txt")).layer == "base");

  mod->setText("A.txt", "mod again");
  CHECK(describe(files.rescan().changes) == Lines{"~A.txt"});
  CHECK(readText(files, "A.txt") == "mod again");
}

TEST_CASE("a_layer_that_fails_to_rescan_keeps_what_it_had_and_catches_up_later") {
  Vfs files;
  mountOk(files, "base", memory({{"A.txt", "base"}}));
  auto flaky = std::make_shared<FlakySource>();
  flaky->inner->setText("F.txt", "flaky");
  mountOk(files, "flaky", flaky);

  flaky->failing = true;
  flaky->inner->setText("G.txt", "new while away");
  Report const failed = files.rescan();
  REQUIRE(failed.errors.size() == 1);
  CHECK(failed.errors[0].layer == "flaky");
  CHECK(failed.errors[0].error.code == ErrorCode::Io);
  CHECK(failed.changes.empty());
  CHECK(readText(files, "F.txt") == "flaky"); // still there
  CHECK_FALSE(files.exists("G.txt"));

  flaky->failing = false;
  Report const recovered = files.rescan();
  CHECK(recovered.errors.empty());
  CHECK(describe(recovered.changes) == Lines{"+G.txt"});
}

TEST_CASE("one_layer_failing_does_not_stop_the_others_from_being_rescanned") {
  Vfs files;
  auto flaky = std::make_shared<FlakySource>();
  mountOk(files, "flaky", flaky);
  auto healthy = memory({});
  mountOk(files, "healthy", healthy);

  flaky->failing = true;
  healthy->setText("H.txt", "h");
  Report const report = files.rescan();
  CHECK(report.errors.size() == 1);
  CHECK(describe(report.changes) == Lines{"+H.txt"});
}

TEST_CASE("readers_see_a_change_as_a_whole_while_layers_come_and_go") {
  // Two files that always have the same size, in every layer. A reader that took a listing in the middle of a rescan,
  // mount or unmount would see one of them change and the other not.
  Vfs files;
  auto base = std::make_shared<MemorySource>();
  base->setText("x", "q");
  base->setText("y", "q");
  base->setText("fixed", "fixed");
  mountOk(files, "base", base);

  std::atomic<bool> stop{false};
  std::atomic<int> reads{0};
  auto reader = [&] {
    while (!stop) {
      auto walk = files.walk();
      CHECK(walk.has_value());
      if (walk) {
        std::uint64_t sizeX = 0;
        std::uint64_t sizeY = 0;
        for (FileStat const &stat : *walk) {
          if (stat.path == "x") {
            sizeX = stat.info.size;
          }
          if (stat.path == "y") {
            sizeY = stat.info.size;
          }
        }
        CHECK(sizeX != 0);
        CHECK(sizeX == sizeY);
      }
      auto bytes = files.read("x");
      CHECK(bytes.has_value());
      if (bytes) {
        CHECK(std::ranges::all_of(*bytes, [](std::byte b) { return b == std::byte{'q'}; }));
      }
      CHECK(files.list("").has_value());
      CHECK(files.exists("fixed"));
      ++reads;
    }
  };

  std::vector<std::thread> readers;
  for (int i = 0; i < 4; ++i) {
    readers.emplace_back(reader);
  }

  // Keep changing things until the readers have really been reading meanwhile: on a busy machine they may not even have
  // started when a fixed number of rounds is over, and then nothing would have been checked.
  auto const deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  for (int round = 1; (round <= 150 || reads < 400) && std::chrono::steady_clock::now() < deadline; ++round) {
    std::string const content(static_cast<std::size_t>(round % 40 + 1), 'q');
    base->setText("x", content);
    base->setText("y", content);
    files.rescan();

    auto extra = std::make_shared<MemorySource>();
    std::string const other(static_cast<std::size_t>(round % 17 + 1), 'q');
    extra->setText("x", other);
    extra->setText("y", other);
    must(files.mount("extra", extra));
    files.rescan();
    must(files.unmount("extra"));
  }

  stop = true;
  for (std::thread &thread : readers) {
    thread.join();
  }
  CHECK(reads >= 400);
}

namespace {

// A plain model of the whole thing (REQUIRE below: the first divergence ends the test, since every later
// step would only add noise to it), written the slow obvious way, that the real one is compared against.
struct ModelFile {
  std::string content;
  std::uint64_t version = 0;
};

struct ModelLayer {
  std::string name;
  std::shared_ptr<MemorySource> source;
  std::map<std::string, ModelFile> live;    // what the source holds now
  std::map<std::string, ModelFile> indexed; // what the file system saw when it last scanned the layer
};

struct Winner {
  std::string layer;
  std::uint64_t version = 0;
  std::size_t size = 0;

  friend bool operator==(Winner const &, Winner const &) = default;
};

using Effective = std::map<std::string, Winner>;

Effective effectiveOf(std::vector<ModelLayer> const &layers) {
  Effective result;
  for (ModelLayer const &layer : layers) {
    for (auto const &[path, file] : layer.indexed) {
      result[path] = Winner{layer.name, file.version, file.content.size()};
    }
  }
  return result;
}

Lines expectedChanges(Effective const &before, Effective const &after) {
  std::set<std::string> all;
  for (auto const &[path, winner] : before) {
    all.insert(path);
  }
  for (auto const &[path, winner] : after) {
    all.insert(path);
  }
  Lines lines;
  for (std::string const &path : all) {
    bool const was = before.contains(path);
    bool const is = after.contains(path);
    if (!was) {
      lines.push_back("+" + path);
    } else if (!is) {
      lines.push_back("-" + path);
    } else if (before.at(path) != after.at(path)) {
      lines.push_back("~" + path);
    }
  }
  return lines;
}

std::string foldAscii(std::string text) {
  for (char &c : text) {
    if (c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
  }
  return text;
}

std::vector<std::string> const &pool() {
  static std::vector<std::string> const paths = {
      "a",
      "A",
      "a.txt",
      "a-b",
      "a0",
      "b/c.txt",
      "b/d/e.txt",
      "b/d/f.txt",
      "b.txt",
      "c/d.txt",
      "Data/x.ini",
      "Data/y.ini",
      "Data/sub/z.ini",
      "x",
      "x/y",
      "x/z/w",
  };
  return paths;
}

void verify(Vfs const &files, std::vector<ModelLayer> const &layers) {
  Effective const effective = effectiveOf(layers);

  Lines layerNames;
  for (ModelLayer const &layer : layers) {
    layerNames.push_back(layer.name);
  }
  REQUIRE(files.layers() == layerNames);
  REQUIRE(files.fileCount() == effective.size());

  // walk: every file, in order, with the layer that wins and the size at the last scan
  std::vector<FileStat> const walk = must(files.walk());
  REQUIRE(walk.size() == effective.size());
  std::size_t index = 0;
  for (auto const &[path, winner] : effective) {
    REQUIRE(walk[index].path == path);
    REQUIRE(walk[index].layer == winner.layer);
    REQUIRE(walk[index].info.size == winner.size);
    ++index;
  }

  for (std::string const &path : pool()) {
    CAPTURE(path);
    auto const winner = effective.find(path);

    // read: the winner's file as it is now, which can differ from the index if the source changed since the scan
    auto const read = files.read(path);
    if (winner == effective.end()) {
      REQUIRE_FALSE(files.exists(path));
      REQUIRE_FALSE(read.has_value());
    } else {
      REQUIRE(files.exists(path));
      ModelLayer const &layer = *std::ranges::find(layers, winner->second.layer, &ModelLayer::name);
      auto const live = layer.live.find(path);
      if (live == layer.live.end()) {
        REQUIRE_FALSE(read.has_value());
      } else {
        REQUIRE(read.has_value());
        REQUIRE(text(*read) == live->second.content);
      }
    }

    // layersOf: every layer whose index has it, top first
    std::vector<FileStat> const versions = files.layersOf(path);
    std::size_t found = 0;
    for (auto layer = layers.rbegin(); layer != layers.rend(); ++layer) {
      if (layer->indexed.contains(path)) {
        REQUIRE(found < versions.size());
        REQUIRE(versions[found].layer == layer->name);
        REQUIRE(versions[found].info.size == layer->indexed.at(path).content.size());
        ++found;
      }
    }
    REQUIRE(versions.size() == found);
  }

  // list and isDirectory, for the root and every directory the pool makes
  for (std::string const directory : {"", "a", "b", "b/d", "c", "Data", "Data/sub", "x", "x/z", "nope"}) {
    CAPTURE(directory);
    std::string const prefix = directory.empty() ? std::string() : directory + "/";
    std::map<std::string, Winner const *> fileEntries;
    std::set<std::string> directoryEntries;
    for (auto const &[path, winner] : effective) {
      if (!path.starts_with(prefix)) {
        continue;
      }
      std::string const rest = path.substr(prefix.size());
      std::size_t const slash = rest.find('/');
      if (slash == std::string::npos) {
        fileEntries[rest] = &winner;
      } else {
        directoryEntries.insert(rest.substr(0, slash));
      }
    }
    bool const exists = directory.empty() || !fileEntries.empty() || !directoryEntries.empty();
    REQUIRE(files.isDirectory(directory) == exists);

    auto const listing = files.list(directory);
    if (!exists) {
      REQUIRE_FALSE(listing.has_value());
      REQUIRE(listing.error().code == (effective.contains(directory) ? ErrorCode::NotAFile : ErrorCode::NotFound));
      continue;
    }
    std::vector<std::tuple<std::string, bool, std::string, std::size_t>> expected;
    for (auto const &[name, winner] : fileEntries) {
      expected.emplace_back(name, false, winner->layer, winner->size);
    }
    for (std::string const &name : directoryEntries) {
      expected.emplace_back(name, true, std::string(), std::size_t{0});
    }
    std::ranges::sort(expected, [](auto const &a, auto const &b) {
      return std::get<0>(a) != std::get<0>(b) ? std::get<0>(a) < std::get<0>(b) : (!std::get<1>(a) && std::get<1>(b));
    });
    REQUIRE(listing.has_value());
    REQUIRE(listing->size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
      REQUIRE((*listing)[i].name == std::get<0>(expected[i]));
      REQUIRE((*listing)[i].directory == std::get<1>(expected[i]));
      REQUIRE((*listing)[i].layer == std::get<2>(expected[i]));
      REQUIRE((*listing)[i].info.size == std::get<3>(expected[i]));
    }
  }

  // case collisions
  std::map<std::string, std::vector<std::string>> groups;
  for (auto const &[path, winner] : effective) {
    groups[foldAscii(path)].push_back(path);
  }
  std::vector<std::vector<std::string>> expectedCollisions;
  for (auto &[folded, group] : groups) {
    if (group.size() > 1) {
      expectedCollisions.push_back(group);
    }
  }
  std::ranges::sort(expectedCollisions);
  REQUIRE(files.caseCollisions() == expectedCollisions);
}

} // namespace

TEST_CASE("randomized_vfs_operations_match_a_plain_model") {
  for (std::uint32_t seed = 1; seed <= 25; ++seed) {
    CAPTURE(seed);
    std::mt19937 random(seed);
    auto pick = [&](std::size_t count) { return static_cast<std::size_t>(random() % count); };

    Vfs files;
    std::vector<ModelLayer> layers;
    std::uint64_t clock = 0;
    int nextLayer = 0;

    auto makeContent = [&](std::uint64_t version) {
      return "v" + std::to_string(version) + ":" + std::string(pick(12), static_cast<char>('a' + pick(26)));
    };
    auto setFile = [&](ModelLayer &layer, std::string const &path) {
      ModelFile file{std::string(), ++clock};
      file.content = makeContent(file.version);
      layer.source->setText(path, file.content);
      layer.live[path] = file;
    };

    for (int step = 0; step < 220; ++step) {
      CAPTURE(step);
      Effective const before = effectiveOf(layers);
      std::size_t const action = pick(100);

      if (action < 12 || layers.empty()) {
        ModelLayer layer;
        layer.name = "L" + std::to_string(nextLayer++);
        layer.source = std::make_shared<MemorySource>();
        for (std::string const &path : pool()) {
          if (pick(3) == 0) {
            setFile(layer, path);
          }
        }
        layer.indexed = layer.live;
        Report const report = must(files.mount(layer.name, layer.source));
        layers.push_back(std::move(layer));
        REQUIRE(describe(report.changes) == expectedChanges(before, effectiveOf(layers)));
      } else if (action < 20) {
        std::size_t const which = pick(layers.size());
        Report const report = must(files.unmount(layers[which].name));
        layers.erase(layers.begin() + static_cast<std::ptrdiff_t>(which));
        REQUIRE(describe(report.changes) == expectedChanges(before, effectiveOf(layers)));
      } else if (action < 55) {
        setFile(layers[pick(layers.size())], pool()[pick(pool().size())]);
      } else if (action < 70) {
        ModelLayer &layer = layers[pick(layers.size())];
        std::string const &path = pool()[pick(pool().size())];
        if (layer.source->remove(path)) {
          layer.live.erase(path);
        }
      } else {
        for (ModelLayer &layer : layers) {
          layer.indexed = layer.live;
        }
        Report const report = files.rescan();
        REQUIRE(report.errors.empty());
        REQUIRE(describe(report.changes) == expectedChanges(before, effectiveOf(layers)));
      }
      verify(files, layers);
    }
  }
}

TEST_CASE("a_layer_is_untrusted_unless_it_is_told_otherwise") {
  Vfs files;

  auto plain = std::make_shared<SpySource>();
  plain->inner->setText("a.txt", "a");
  mountOk(files, "plain", plain);
  CHECK(plain->scannedWith == Limits::untrusted());
  CHECK(readText(files, "a.txt") == "a");
  CHECK(plain->readWith == Limits::untrusted().maxFileSize);

  auto custom = std::make_shared<SpySource>();
  custom->inner->setText("b.txt", "b");
  must(files.mount("custom", custom, Limits{.maxFileSize = 1000, .maxEntries = 20, .maxDepth = 5}));
  CHECK(custom->scannedWith == Limits{.maxFileSize = 1000, .maxEntries = 20, .maxDepth = 5});
  CHECK(readText(files, "b.txt") == "b");
  CHECK(custom->readWith == 1000);

  auto trusted = std::make_shared<SpySource>();
  trusted->inner->setText("c.txt", "c");
  must(files.mount("trusted", trusted, Limits::trusted()));
  CHECK(trusted->scannedWith == Limits::trusted());
  CHECK(readText(files, "c.txt") == "c");
  CHECK(trusted->readWith == Limits::trusted().maxFileSize);

  // The presets say what they are for.
  CHECK(Limits::untrusted().maxFileSize < Limits::trusted().maxFileSize);
  CHECK(Limits::untrusted().maxEntries < Limits::trusted().maxEntries);
  CHECK(Limits::untrusted().maxDepth < Limits::trusted().maxDepth);
}

TEST_CASE("a_file_over_the_size_limit_is_left_out_and_reported") {
  Vfs files;
  mountOk(files, "base", memory({{"big.bin", "base: this one is long"}, {"keep.bin", "base: keep"}}));

  // Ten bytes are allowed: "0123456789" is exactly that, "0123456789a" is one over.
  auto mod = memory({{"big.bin", "0123456789a"}, {"keep.bin", "0123456789"}, {"small.txt", "x"}});
  Report const report = must(files.mount("mod", mod, Limits{.maxFileSize = 10}));

  REQUIRE(report.skipped.size() == 1);
  CHECK(report.skipped[0].layer == "mod");
  CHECK(report.skipped[0].path == "big.bin");
  CHECK(report.skipped[0].reason == SkipReason::TooLarge);

  // The file that is too big does not exist in the mod, so the base game's shows through.
  CHECK(readText(files, "big.bin") == "base: this one is long");
  CHECK(readText(files, "keep.bin") == "0123456789");
  CHECK(readText(files, "small.txt") == "x");
  CHECK(describe(report.changes) == Lines{"~keep.bin", "+small.txt"});
  CHECK(files.layersOf("big.bin").size() == 1);
}

TEST_CASE("a_file_that_grows_past_the_limit_is_refused_when_it_is_read_and_left_out_by_the_next_scan") {
  auto source = memory({{"grow.bin", "tiny"}, {"stay.txt", "stay"}});
  Vfs files;
  must(files.mount("mod", source, Limits{.maxFileSize = 10}));

  source->setText("grow.bin", "now much longer than ten bytes");
  CHECK(files.exists("grow.bin")); // the index has not been told yet
  auto refused = files.read("grow.bin");
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  CHECK(readText(files, "stay.txt") == "stay"); // the other files are not affected

  Report const grown = files.rescan();
  CHECK(describe(grown.changes) == Lines{"-grow.bin"});
  REQUIRE(grown.skipped.size() == 1);
  CHECK(grown.skipped[0].reason == SkipReason::TooLarge);

  source->setText("grow.bin", "small");
  CHECK(describe(files.rescan().changes) == Lines{"+grow.bin"});
  CHECK(readText(files, "grow.bin") == "small");
}

TEST_CASE("each_layer_is_held_to_its_own_limits") {
  auto base = memory({{"a.bin", "0123456789012345678901234567890123456789"}});
  auto mod = memory({{"b.bin", "tiny"}});
  Vfs files;
  must(files.mount("base", base, Limits::trusted()));
  must(files.mount("mod", mod, Limits{.maxFileSize = 10}));

  mod->setText("b.bin", "0123456789012345678901234567890123456789"); // 40 bytes, over the mod's limit
  CHECK(failureOf(files.read("b.bin")) == ErrorCode::LimitExceeded);
  CHECK(readText(files, "a.bin").size() == 40); // the same size, in the layer that has no limit
}

TEST_CASE("a_layer_with_too_many_entries_is_refused") {
  Limits const ten{.maxEntries = 10};
  auto numbered = [](int count) {
    auto source = std::make_shared<MemorySource>();
    for (int i = 0; i < count; ++i) {
      source->setText("file" + std::to_string(i) + ".txt", "x");
    }
    return source;
  };

  Vfs files;
  auto refused = files.mount("big", numbered(11), ten);
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);
  CHECK(refused.error().message.find("big") != std::string::npos);
  CHECK(files.layers().empty()); // nothing was mounted, not even part of it

  must(files.mount("exact", numbered(10), ten)); // the limit itself is allowed
  CHECK(files.fileCount() == 10);
}

TEST_CASE("what_a_layer_skips_counts_as_entries_too") {
  // Names that break the rules are not files, but they cost a scan and a report, so they count against the layer.
  auto source = std::make_shared<MemorySource>();
  for (int i = 0; i < 5; ++i) {
    source->setText("ok" + std::to_string(i) + ".txt", "x");
    source->setText("bad:" + std::to_string(i), "x");
  }
  Vfs files;
  Report const report = must(files.mount("ten", source, Limits{.maxEntries = 10}));
  CHECK(report.skipped.size() == 5);

  source->setText("one more.txt", "x");
  auto refused = files.mount("eleven", source, Limits{.maxEntries = 10});
  REQUIRE_FALSE(refused.has_value());
  CHECK(refused.error().code == ErrorCode::LimitExceeded);

  // A source can also hand over what it skipped itself (a folder source does, for links and unreadable things): three
  // files and three skipped make six entries.
  CHECK(failureOf(files.mount("six", std::make_shared<BackwardsSource>(), Limits{.maxEntries = 5})) ==
        ErrorCode::LimitExceeded);
  must(files.mount("six", std::make_shared<BackwardsSource>(), Limits{.maxEntries = 6}));
}

TEST_CASE("a_layer_that_grows_past_its_entries_keeps_what_it_had_and_catches_up_when_it_shrinks") {
  auto source = std::make_shared<MemorySource>();
  for (int i = 0; i < 5; ++i) {
    source->setText("file" + std::to_string(i) + ".txt", "x");
  }
  Vfs files;
  must(files.mount("mod", source, Limits{.maxEntries = 8}));

  for (int i = 5; i < 12; ++i) {
    source->setText("file" + std::to_string(i) + ".txt", "x");
  }
  Report const grown = files.rescan();
  REQUIRE(grown.errors.size() == 1);
  CHECK(grown.errors[0].layer == "mod");
  CHECK(grown.errors[0].error.code == ErrorCode::LimitExceeded);
  CHECK(grown.changes.empty());
  CHECK(files.fileCount() == 5); // the layer is as it was at its last good scan

  for (int i = 3; i < 12; ++i) {
    source->remove("file" + std::to_string(i) + ".txt");
  }
  Report const shrunk = files.rescan();
  CHECK(shrunk.errors.empty());
  CHECK(describe(shrunk.changes) == Lines{"-file3.txt", "-file4.txt"});
}

TEST_CASE("a_path_nested_too_deeply_is_left_out_and_reported") {
  auto mod = memory(
      {{"a.txt", "1"}, {"a/b.txt", "2"}, {"a/b/c.txt", "3"}, {"a/b/c/d.txt", "4"}, {"w/x/y/z/v.txt", "5"}});
  Vfs files;
  Report const report = must(files.mount("mod", mod, Limits{.maxDepth = 3}));

  CHECK(paths(must(files.walk())) == Lines{"a.txt", "a/b.txt", "a/b/c.txt"});
  REQUIRE(report.skipped.size() == 2);
  CHECK(report.skipped[0].path == "a/b/c/d.txt");
  CHECK(report.skipped[0].reason == SkipReason::TooDeep);
  CHECK(report.skipped[1].path == "w/x/y/z/v.txt");
  CHECK(report.skipped[1].reason == SkipReason::TooDeep);
}

TEST_CASE("a_trusted_layer_has_no_limits") {
  std::string deep = "d0";
  for (int i = 1; i < 50; ++i) {
    deep += "/d" + std::to_string(i);
  }
  deep += "/file.txt";

  auto source = std::make_shared<MemorySource>();
  source->setText(deep, "deep");
  for (int i = 0; i < 300; ++i) {
    source->setText("many" + std::to_string(i) + ".txt", "x");
  }

  Vfs files;
  Report const untrusted = must(files.mount("mod", source));
  CHECK(untrusted.skipped.size() == 1); // too deep for a mod
  CHECK_FALSE(files.exists(deep));
  must(files.unmount("mod"));

  Report const trusted = must(files.mount("base", source, Limits::trusted()));
  CHECK(trusted.skipped.empty());
  CHECK(readText(files, deep) == "deep");
  CHECK(files.fileCount() == 301);
}
