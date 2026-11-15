// Where a save goes (`Edit/LayerFile.hpp`, Docs/adr/013-inspector-and-undo.md, section F): a virtual path under the editor layer's folder, nowhere else,
// written through a temporary file renamed over the old one.

#include <fstream>
#include <iterator>
#include <string>

#include <doctest/doctest.h>
#include "Edit/LayerFile.hpp"
#include "Support/TempDir.hpp"

using namespace edit;
using namespace std::string_literals;

namespace {

std::string slurp(std::filesystem::path const &file) {
  std::ifstream in(file, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace

TEST_CASE("layer file: the editor layer is a folder of the state directory") {
  CHECK(editorLayerDirectory("state") == std::filesystem::path("state") / "editor");
}

TEST_CASE("layer file: a virtual path becomes a file inside the layer, one name at a time") {
  support::TempDir const dir;
  auto const file = layerFilePath(dir.path(), "scenes/deep/demo.scene.json");
  REQUIRE(file.has_value());
  CHECK(*file == dir.path() / "scenes" / "deep" / "demo.scene.json");
  auto const top = layerFilePath(dir.path(), "demo.json");
  REQUIRE(top.has_value());
  CHECK(*top == dir.path() / "demo.json");
}

TEST_CASE("layer file: a path that could leave the folder or that the other system could not store is refused with a reason") {
  support::TempDir const dir;
  for (std::string_view bad : {"", "../outside.json", "a/../../outside.json", "/absolute.json", "a\\b.json", "C:/x.json", "a//b.json", "a/", "con.json",
                               "trailing.", "a/b /c.json"}) {
    INFO("path: ", bad);
    auto const file = layerFilePath(dir.path(), bad);
    CHECK_FALSE(file.has_value());
    if (!file) {
      CHECK_FALSE(file.error().empty());
    }
  }
}

TEST_CASE("layer file: names in UTF-8 are kept") {
  support::TempDir const dir;
  auto const file = layerFilePath(dir.path(), "escenas/ni\xC3\xB1o.json");
  REQUIRE(file.has_value());
  auto const written = saveToLayer(dir.path(), "escenas/ni\xC3\xB1o.json", "{}");
  REQUIRE(written.has_value());
  CHECK(std::filesystem::exists(*file));
  CHECK(slurp(*file) == "{}");
}

TEST_CASE("layer file: a save makes the folders, writes the text exactly and leaves no temporary file") {
  support::TempDir const dir;
  std::string const text = "{\n  \"a\": 1\n}\n\0with a zero and \r\n"s;
  auto const written = saveToLayer(dir.path(), "scenes/demo.scene.json", text);
  REQUIRE(written.has_value());
  CHECK(slurp(*written) == text);
  CHECK(std::filesystem::exists(dir.path() / "scenes" / "demo.scene.json"));
  CHECK_FALSE(std::filesystem::exists(dir.path() / "scenes" / "demo.scene.json.tmp"));
  std::size_t files = 0;
  for (auto const &entry : std::filesystem::recursive_directory_iterator(dir.path())) {
    files += entry.is_regular_file() ? 1 : 0;
  }
  CHECK(files == 1);
}

TEST_CASE("layer file: a second save replaces the first whole, even with a shorter text") {
  support::TempDir const dir;
  REQUIRE(saveToLayer(dir.path(), "a.json", std::string(10000, 'x')).has_value());
  REQUIRE(saveToLayer(dir.path(), "a.json", "short").has_value());
  CHECK(slurp(dir.path() / "a.json") == "short");
}

TEST_CASE("layer file: a save that cannot be made says why and leaves what was there") {
  support::TempDir const dir;
  REQUIRE(saveToLayer(dir.path(), "a.json", "kept").has_value());
  // A file where a folder is needed.
  auto const blocked = saveToLayer(dir.path(), "a.json/inside.json", "x");
  CHECK_FALSE(blocked.has_value());
  if (!blocked) {
    CHECK_FALSE(blocked.error().empty());
  }
  CHECK(slurp(dir.path() / "a.json") == "kept");
  // A folder where the file should be.
  REQUIRE(dir.makeDirectory("b.json"));
  auto const folder = saveToLayer(dir.path(), "b.json", "x");
  CHECK_FALSE(folder.has_value());
  CHECK_FALSE(std::filesystem::exists(dir.path() / "b.json.tmp")); // the temporary file does not stay behind
}

TEST_CASE("layer file: a document with no path says that it has none, and does not call the empty path wrong") {
  support::TempDir const dir;
  auto const file = layerFilePath(dir.path(), "");
  REQUIRE_FALSE(file.has_value());
  CHECK(file.error().find("no path") != std::string::npos);
  auto const saved = saveToLayer(dir.path(), "", "{}");
  REQUIRE_FALSE(saved.has_value());
  CHECK(saved.error().find("no path") != std::string::npos);
}
