// A generator document's tile, kept up to date (Docs/adr/014-generation-graph.md, section E, and step 5 of its verification list): a change of a parameter in
// the document moves the revision and asks for a new tile, a refused edit keeps the last tile and says why, and the same document gives the same mesh at any
// number of workers. Headless: the document is an `edit::Document` and the pool has no workers where a test must stand between "asked for" and "finished".

#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "Edit/Document.hpp"
#include "Gen/Generator.hpp"
#include "Gen/Tile.hpp"
#include "Gen/TileMesh.hpp"
#include "Gen/TilePreview.hpp"
#include "Jobs/JobSystem.hpp"
#include "Serialization/Access.hpp"
#include "Support/GenFixtures.hpp"

namespace {

using serialization::Value;

serialization::Path path(std::string_view text) {
  auto parsed = serialization::parsePath(text);
  REQUIRE(parsed.has_value());
  return std::move(*parsed);
}

std::unique_ptr<edit::Document> s3Document() { return edit::Document::make<gen::GraphFile>("s3", gen_test::s3Document(), "generators/s3.generator.json", 1); }

gen::TileRequest tile(double originX, double originY, double spacing, std::uint32_t count) {
  gen::TileRequest request;
  request.originX = originX;
  request.originY = originY;
  request.spacing = spacing;
  request.count = count;
  request.seed = 1337;
  return request;
}

/** The tile of a document as the plain function makes it, for the service's answer to be held to. */
std::vector<float> directSamples(gen::GraphFile const &document, gen::TileRequest const &request) {
  auto compiled = gen::compileGenerator(document, gen_test::palette());
  REQUIRE_MESSAGE(compiled.has_value(), (compiled.has_value() ? std::string() : compiled.error().text()));
  return gen::sampleTile(*compiled, request).heights;
}

std::size_t differing(std::vector<float> const &a, std::vector<float> const &b) {
  REQUIRE(a.size() == b.size());
  std::size_t different = 0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    different += std::memcmp(&a[i], &b[i], sizeof(float)) == 0 ? 0 : 1;
  }
  return different;
}

/** What the tests make of a tile: the mesh, as a game does on its finishing job. */
gen::TileProduct meshOf(gen::Generator const &generator, gen::TileSamples const &samples, jobs::JobGroup const &) {
  return std::make_shared<gen::TileMeshData const>(gen::buildTileMesh(generator, samples));
}

} // namespace

TEST_CASE("the_first_update_asks_for_a_tile_and_the_same_revision_and_tile_ask_for_nothing_more") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  gen::TileRequest const wanted = tile(-256, -256, 4, 64);
  CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.problem().empty());
  CHECK(preview.generator() != nullptr);
  CHECK(preview.service().stats().requested == 1);
  for (int i = 0; i < 5; ++i) {
    CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Unchanged);
  }
  CHECK(preview.service().stats().requested == 1);
  pool.runQueued();
  auto const result = preview.collect();
  REQUIRE(result.has_value());
  CHECK(differing(result->samples->heights, directSamples(document->get<gen::GraphFile>(), wanted)) == 0);
}

TEST_CASE("the_first_update_is_a_request_even_when_the_tile_is_the_one_a_default_request_names") {
  // Nothing was seen before the first call: a fresh document and a request that is all defaults are not "the same as last time".
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  CHECK(preview.update(*document, gen::TileRequest{}) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.service().stats().requested == 1);
  CHECK(preview.update(*document, gen::TileRequest{}) == gen::TilePreview::Outcome::Unchanged);
}

TEST_CASE("a_change_of_a_parameter_moves_the_revision_and_gives_a_tile_of_the_edited_document_and_the_earlier_request_is_cancelled") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  gen::TileRequest const wanted = tile(0, 0, 8, 64);
  std::vector<float> const before = directSamples(document->get<gen::GraphFile>(), wanted);

  REQUIRE(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested); // nothing has run yet
  std::uint64_t const revision = document->revision();
  // "c80" is the 80 that the mountains are multiplied by: a flat land of lowlands without it.
  edit::SetOutcome const outcome = document->set(path("$.nodes[12].params[\"value\"]"), Value::real(0.0), "Set peaks");
  REQUIRE(outcome.applied);
  CHECK(document->revision() > revision);
  CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested);

  pool.runQueued();
  auto const result = preview.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 2);
  std::vector<float> const expected = directSamples(document->get<gen::GraphFile>(), wanted);
  CHECK(differing(result->samples->heights, expected) == 0);
  CHECK(differing(expected, before) > 0); // the parameter did something to the terrain
  gen::TileServiceStats const stats = preview.service().stats();
  CHECK(stats.cancelledRequests == 1);
  CHECK(stats.piecesSkipped == 16); // 64 rows at 4 to a piece: the first request's pieces never ran
  CHECK(stats.installed == 1);
}

TEST_CASE("a_refused_edit_keeps_the_last_tile_says_why_asks_for_nothing_and_is_compiled_once") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  gen::TileRequest const wanted = tile(0, 0, 4, 32);
  std::vector<float> const good = directSamples(document->get<gen::GraphFile>(), wanted);
  REQUIRE(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested);
  pool.runQueued();
  auto const first = preview.collect();
  REQUIRE(first.has_value());
  CHECK(first->stamp == 1);

  // The edit that no graph can take: an operation that does not exist.
  REQUIRE(document->set(path("$.nodes[12].op"), Value::string("f32.nonesuch"), "Break").applied);
  CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Refused);
  CHECK(preview.problem().find("f32.nonesuch") != std::string::npos);
  CHECK(preview.refusals() == 1);
  // The same broken revision is not compiled again each frame, and the problem stays.
  for (int i = 0; i < 4; ++i) {
    CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Unchanged);
  }
  CHECK(preview.refusals() == 1);
  CHECK(!preview.problem().empty());
  // Nothing was requested or cancelled; the tile that was installed is the one that stands.
  CHECK(preview.service().stats().requested == 1);
  CHECK(preview.service().latestStamp() == 1);
  CHECK(differing(first->samples->heights, good) == 0);
  CHECK_FALSE(preview.collect().has_value());

  // Undo is a change of revision like any other: the graph compiles again, the problem goes and a new tile is asked for.
  REQUIRE(document->undo());
  CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.problem().empty());
  CHECK(preview.service().latestStamp() == 2);
  pool.runQueued();
  auto const second = preview.collect();
  REQUIRE(second.has_value());
  CHECK(second->stamp == 2);
  CHECK(differing(second->samples->heights, good) == 0);
}

TEST_CASE("a_refused_edit_does_not_cancel_a_request_that_is_still_running") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  gen::TileRequest const wanted = tile(0, 0, 4, 32);
  REQUIRE(preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested);
  REQUIRE(document->set(path("$.nodes[12].op"), Value::string("f32.nonesuch")).applied);
  CHECK(preview.update(*document, wanted) == gen::TilePreview::Outcome::Refused);
  CHECK(pool.runQueued() == 8); // the first request's pieces all run: the refusal did not cancel them
  auto const result = preview.collect();
  REQUIRE(result.has_value());
  CHECK(result->stamp == 1);
  CHECK(preview.service().stats().cancelledRequests == 0);
}

TEST_CASE("a_tile_that_is_not_one_is_refused_with_the_reason_and_leaves_the_last_tile") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  REQUIRE(preview.update(*document, tile(0, 0, 4, 16)) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.update(*document, tile(0, 0, 4, 1)) == gen::TilePreview::Outcome::Refused);
  CHECK(preview.problem().find("1 samples along a side") != std::string::npos);
  CHECK(preview.update(*document, tile(0, 0, 0.0, 16)) == gen::TilePreview::Outcome::Refused);
  CHECK(preview.problem().find("spacing") != std::string::npos);
  CHECK(preview.service().stats().requested == 1);
  CHECK(preview.service().latestStamp() == 1);
  CHECK(pool.runQueued() == 4);
  CHECK(preview.collect().has_value());
}

TEST_CASE("a_new_tile_of_the_same_document_is_a_new_request_and_a_document_replaced_by_another_is_read_after_forget") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  CHECK(preview.update(*document, tile(0, 0, 4, 16)) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.update(*document, tile(64, 0, 4, 16)) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.update(*document, tile(64, 0, 8, 16)) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.update(*document, tile(64, 0, 8, 17)) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.update(*document, tile(64, 0, 8, 17)) == gen::TilePreview::Outcome::Unchanged);
  gen::TileRequest seeded = tile(64, 0, 8, 17);
  seeded.seed = 5;
  CHECK(preview.update(*document, seeded) == gen::TilePreview::Outcome::Requested);
  // Another document may well have the same revision: the owner says it was replaced.
  auto const other = s3Document();
  CHECK(other->revision() == document->revision());
  CHECK(preview.update(*other, seeded) == gen::TilePreview::Outcome::Unchanged);
  preview.forget();
  CHECK(preview.update(*other, seeded) == gen::TilePreview::Outcome::Requested);
  CHECK(preview.service().stats().requested == 6);
}

TEST_CASE("a_document_the_palette_cannot_name_is_refused_with_the_compilers_words") {
  jobs::JobSystem pool(0);
  gen::Palette bare;
  bare.add("air", 1);
  gen::TilePreview preview(pool, bare); // knows no "stone"
  auto const document = s3Document();
  CHECK(preview.update(*document, tile(0, 0, 4, 16)) == gen::TilePreview::Outcome::Refused);
  CHECK(preview.problem().find("is not a block of the palette") != std::string::npos);
  CHECK(preview.generator() == nullptr);
  CHECK(preview.service().stats().requested == 0);
}

TEST_CASE("the_finish_function_is_given_the_generator_the_tile_was_made_with_once_and_the_whole_tile") {
  jobs::JobSystem pool(0);
  gen::TilePreview preview(pool, gen_test::palette());
  auto const document = s3Document();
  int calls = 0;
  std::int64_t highest = 0;
  bool whole = false;
  gen::TileRequest const wanted = tile(100, 100, 4, 48);
  REQUIRE(preview.update(*document, wanted, [&](gen::Generator const &generator, gen::TileSamples const &samples, jobs::JobGroup const &) -> gen::TileProduct {
            ++calls;
            highest = generator.surfaceHighest;
            whole = differing(samples.heights, directSamples(gen_test::s3Document(), wanted)) == 0;
            return std::make_shared<int const>(7);
          }) == gen::TilePreview::Outcome::Requested);
  pool.runQueued();
  CHECK(calls == 1);
  CHECK(highest == 124);
  CHECK(whole);
  auto const result = preview.collect();
  REQUIRE(result.has_value());
  CHECK(*std::static_pointer_cast<int const>(result->product) == 7);
}

TEST_CASE("the_mesh_a_document_gives_is_the_same_at_any_number_of_workers_and_is_the_mesh_of_the_plain_function") {
  gen::GraphFile const document = gen_test::s3Document();
  gen::TileRequest const wanted = tile(-300, 200, 4, 96);
  auto compiled = gen::compileGenerator(document, gen_test::palette());
  REQUIRE(compiled.has_value());
  gen::TileMeshData const expected = gen::buildTileMesh(*compiled, gen::sampleTile(*compiled, wanted));
  for (unsigned const workers : {0u, 1u, 4u, 16u}) {
    CAPTURE(workers);
    jobs::JobSystem pool(workers);
    gen::TilePreviewOptions options;
    options.service.rowsPerPiece = 3;
    gen::TilePreview preview(pool, gen_test::palette(), options);
    auto const editable = edit::Document::make<gen::GraphFile>("s3", document, "generators/s3.generator.json", 1);
    REQUIRE(preview.update(*editable, wanted, meshOf) == gen::TilePreview::Outcome::Requested);
    preview.waitIdle();
    auto const result = preview.collect();
    REQUIRE(result.has_value());
    auto const mesh = std::static_pointer_cast<gen::TileMeshData const>(result->product);
    REQUIRE(mesh != nullptr);
    REQUIRE(mesh->vertices.size() == expected.vertices.size());
    CHECK(std::memcmp(mesh->vertices.data(), expected.vertices.data(), expected.vertices.size() * sizeof(gen::TileVertex)) == 0);
    CHECK(mesh->indices == expected.indices);
  }
}

TEST_CASE("a_drag_of_a_parameter_that_asks_every_frame_installs_the_last_value_and_nothing_stale") {
  // Forty edits a "frame", each frame's tile asked for and then cancelled by the next, on real workers: what is installed is the last one, and every
  // request is accounted for.
  jobs::JobSystem pool(4);
  gen::TilePreviewOptions options;
  options.service.rowsPerPiece = 2;
  gen::TilePreview preview(pool, gen_test::palette(), options);
  auto const document = s3Document();
  gen::TileRequest const wanted = tile(0, 0, 4, 64);
  document->beginGesture("Drag");
  std::uint64_t requests = 0;
  std::uint64_t lastInstalled = 0;
  for (int i = 0; i < 40; ++i) {
    REQUIRE(document->set(path("$.nodes[12].params[\"value\"]"), Value::real(10.0 + i), "Drag").applied);
    if (preview.update(*document, wanted) == gen::TilePreview::Outcome::Requested) {
      ++requests;
    }
    if (auto const result = preview.collect()) {
      lastInstalled = result->stamp;
    }
  }
  document->endGesture();
  CHECK(requests == 40);
  preview.waitIdle();
  if (auto const result = preview.collect()) {
    lastInstalled = result->stamp;
  }
  // Whatever was installed on the way, the newest request is never cancelled, so the last install is the last value's, and every request is accounted for.
  CHECK(lastInstalled == 40);
  gen::TileServiceStats const stats = preview.service().stats();
  CHECK(stats.requested == 40);
  CHECK(stats.inFlight == 0);
  CHECK(stats.installed + stats.staleResults + stats.cancelledRequests == 40);
  CHECK(stats.installed >= 1);
  CHECK(preview.service().latestStamp() == 40);
}
