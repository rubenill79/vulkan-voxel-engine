// A generator document in the editor (Docs/adr/014-generation-graph.md, section E, and the verification list's step 5): the inspector draws a `gen::GraphFile`
// like any described value, a change of a parameter made through it is one edit of the document, the revision moves and the tile that the preview makes of
// the new revision is the tile the plain functions make of the same document; an edit that does not compile is applied to the copy (the file is the person's
// to break), the preview refuses it, says why and keeps the last tile, and undo brings the first tile back, bit for bit. Where an item is on the screen
// comes from the inspector's own report of it, as in `InspectorTests.cpp`; the logic of the preview has its own tests in `Tests/Gen/TilePreviewTests.cpp`.

#include <cstring>
#include <format>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "EditorHarness.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"
#include "Gen/TilePreview.hpp"
#include "Jobs/JobSystem.hpp"
#include "Serialization/Access.hpp"
#include "Support/GenFixtures.hpp"

using namespace editortest;

namespace {

std::unique_ptr<edit::Document> generatorDocument() {
  return edit::Document::make<gen::GraphFile>("s3.generator.json", gen_test::s3Document(), "generators/s3.generator.json", 1);
}

std::size_t indexOf(gen::GraphFile const &graph, std::string_view name) {
  for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
    if (graph.nodes[i].name == name) {
      return i;
    }
  }
  FAIL("the document has no node called " << name);
  return 0;
}

gen::TileRequest wanted() {
  gen::TileRequest request;
  request.originX = -128.0;
  request.originY = 64.0;
  request.spacing = 8.0;
  request.count = 48;
  request.seed = 1337;
  return request;
}

std::vector<float> directSamples(gen::GraphFile const &graph) {
  auto compiled = gen::compileGenerator(graph, gen_test::palette());
  REQUIRE_MESSAGE(compiled.has_value(), (compiled.has_value() ? std::string() : compiled.error().text()));
  return gen::sampleTile(*compiled, wanted()).heights;
}

bool sameBits(std::vector<float> const &a, std::vector<float> const &b) {
  return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

/** The preview's one finished tile, once the pool has done its jobs. */
std::optional<gen::TileResult> settle(gen::TilePreview &preview) {
  preview.waitIdle();
  return preview.collect();
}

} // namespace

TEST_CASE("generator_document: a drag of a parameter through the inspector is one edit, the tile follows it and an undo brings the first tile back bit for bit") {
  jobs::JobSystem pool(2);
  gen::TilePreview preview(pool, gen_test::palette());
  auto document = generatorDocument();
  std::size_t const mountains = indexOf(document->get<gen::GraphFile>(), "c80");
  std::string const node = std::format("$.nodes[{}]", mountains);
  std::vector<float> const original = directSamples(document->get<gen::GraphFile>());

  REQUIRE(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Requested);
  std::optional<gen::TileResult> first = settle(preview);
  REQUIRE(first);
  CHECK(sameBits(first->samples->heights, original));

  InspectorScreen screen(*document);
  screen.frames(3);
  REQUIRE(screen.has(node)); // the nodes are rows of the document, each a group that starts closed
  CHECK_FALSE(screen.has(node + ".params"));
  screen.click(screen.item(node).center());
  screen.frames(2);
  REQUIRE(screen.has(node + ".name"));
  CHECK(screen.has(node + ".op"));
  REQUIRE(screen.has(node + ".params"));
  screen.click(screen.item(node + ".params").center());
  screen.frames(2);
  REQUIRE(screen.has(node + ".params.value"));
  CHECK(document->revision() == 0);

  Rect const value = screen.item(node + ".params.value");
  screen.drag(value.center(), ImVec2(6.0f, 0.0f), 8);
  double const dragged = document->get<gen::GraphFile>().nodes[mountains].params.at("value");
  CHECK(dragged > 80.0);
  CHECK(document->dirty());
  CHECK(document->history().undoCount() == 1); // eight steps of a drag are one entry
  CHECK(document->revision() > 0);

  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Requested);
  std::optional<gen::TileResult> second = settle(preview);
  REQUIRE(second);
  CHECK(sameBits(second->samples->heights, directSamples(document->get<gen::GraphFile>())));
  CHECK_FALSE(sameBits(second->samples->heights, original));
  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Unchanged);

  REQUIRE(document->undo());
  CHECK(document->get<gen::GraphFile>().nodes[mountains].params.at("value") == 80.0);
  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Requested);
  std::optional<gen::TileResult> third = settle(preview);
  REQUIRE(third);
  CHECK(sameBits(third->samples->heights, original));
  CHECK(preview.refusals() == 0);
  CHECK(preview.service().stats().requested == 3);
}

TEST_CASE("generator_document: a name typed into a node's operation that does not exist is kept in the copy, the preview refuses it with the compiler's words and keeps the last tile") {
  jobs::JobSystem pool(2);
  gen::TilePreview preview(pool, gen_test::palette());
  auto document = generatorDocument();
  std::size_t const mountains = indexOf(document->get<gen::GraphFile>(), "c80");
  std::string const node = std::format("$.nodes[{}]", mountains);
  std::vector<float> const original = directSamples(document->get<gen::GraphFile>());

  REQUIRE(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Requested);
  REQUIRE(settle(preview));

  InspectorScreen screen(*document);
  screen.frames(3);
  screen.click(screen.item(node).center());
  screen.frames(2);
  REQUIRE(screen.has(node + ".op"));
  screen.click(screen.item(node + ".op").left(120));
  screen.type("x");
  screen.frames(2);
  CHECK(document->get<gen::GraphFile>().nodes[mountains].op == "f32.const"); // not yet: the text box commits when it is left
  screen.tap(ImGuiKey_Enter);
  CHECK(document->get<gen::GraphFile>().nodes[mountains].op == "f32.constx");
  CHECK(document->history().undoCount() == 1);

  auto const generatorBefore = preview.generator();
  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Refused);
  CHECK(preview.problem().find(node) != std::string::npos);
  CHECK(preview.problem().find("f32.constx") != std::string::npos);
  CHECK(preview.refusals() == 1);
  CHECK(preview.generator() == generatorBefore); // the generator that made the last tile is still the preview's
  CHECK_FALSE(settle(preview).has_value()); // nothing was asked for, so nothing comes
  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Unchanged); // and it is not compiled again every frame
  CHECK(preview.refusals() == 1);

  REQUIRE(document->undo());
  CHECK(preview.update(*document, wanted()) == gen::TilePreview::Outcome::Requested);
  std::optional<gen::TileResult> back = settle(preview);
  REQUIRE(back);
  CHECK(sameBits(back->samples->heights, original));
  CHECK(preview.problem().empty());
}
