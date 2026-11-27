#include <algorithm>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include <doctest/doctest.h>

#include "Jobs/JobSystem.hpp"
#include "Math/Hash.hpp"
#include "Math/Random.hpp"
#include "Planet/EditsFile.hpp"

// The save of an overlay (Docs/adr/018-edits-overlay-and-far-summary.md, section D): text and binary, one spelling, every refusal with its place, and what a file costs.

namespace {

using planet::Block;
using planet::Cell;
using planet::CellEdit;

constexpr double earthRadius = 6371000.0;

std::map<Cell, Block> contentsOf(planet::EditSnapshot const &snapshot) {
  std::map<Cell, Block> result;
  for (auto const &[key, edits] : snapshot.chunks()) {
    for (std::size_t n = 0; n < edits->size(); ++n) {
      result.emplace(planet::cellOfLocal(key, edits->cells[n]), edits->blocks[n]);
    }
  }
  return result;
}

/** A pit of 10 x 10 x 6 across a chunk border and a tower of 4 x 4 x 12 beside it, on face 0. */
std::vector<CellEdit> colony() {
  std::vector<CellEdit> edits;
  for (std::int32_t i = 0; i < 10; ++i) {
    for (std::int32_t j = 0; j < 10; ++j) {
      for (std::int32_t d = 0; d < 6; ++d) {
        edits.push_back({Cell{0, 2000 * 32 + 28 + i, 3000 * 32 + 27 + j, 40 - d}, planet::blocks::air});
      }
    }
  }
  for (std::int32_t i = 0; i < 4; ++i) {
    for (std::int32_t j = 0; j < 4; ++j) {
      for (std::int32_t h = 1; h <= 12; ++h) {
        edits.push_back({Cell{0, 2000 * 32 + 10 + i, 3000 * 32 + 8 + j, 40 + h}, planet::blocks::stone});
      }
    }
  }
  return edits;
}

/** Edits scattered over the whole cube: one in about each chunk, so that no chunk has two. */
std::vector<CellEdit> scattered(std::size_t count, std::uint64_t seed) {
  math::Stream stream(seed);
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  std::vector<CellEdit> edits;
  for (std::size_t n = 0; n < count; ++n) {
    edits.push_back({Cell{static_cast<std::uint8_t>(stream.below(6u)), static_cast<std::int32_t>(stream.below(lattice.cells)), static_cast<std::int32_t>(stream.below(lattice.cells)),
                          static_cast<std::int32_t>(stream.below(2000u)) - 1000},
                     static_cast<Block>(stream.below(7u))});
  }
  return edits;
}

std::uint64_t hashOf(std::span<std::uint8_t const> bytes) {
  math::Hasher64 hasher;
  hasher.add(static_cast<std::uint64_t>(bytes.size()));
  for (std::uint8_t const byte : bytes) {
    hasher.add(static_cast<std::uint64_t>(byte));
  }
  return hasher.digest();
}

std::uint64_t hashOf(std::string const &text) { return hashOf(std::span<std::uint8_t const>(reinterpret_cast<std::uint8_t const *>(text.data()), text.size())); }

planet::EditOverlay overlayOf(std::vector<CellEdit> const &edits) {
  planet::EditOverlay overlay(planet::makeLattice(earthRadius));
  REQUIRE(overlay.setMany(edits).has_value());
  return overlay;
}

std::string refusalOf(std::string_view text) {
  auto const edits = planet::loadEditsJson(planet::makeLattice(earthRadius), text, "save.edits.json");
  REQUIRE_MESSAGE(!edits.has_value(), "the text was accepted: ", std::string(text));
  return edits.error();
}

} // namespace

TEST_CASE("planet_edits_file_a_snapshot_saves_and_loads_as_text_and_as_binary_and_saves_again_to_the_same_bytes") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  std::vector<CellEdit> all = colony();
  std::vector<CellEdit> const more = scattered(500, 91);
  all.insert(all.end(), more.begin(), more.end());
  // A whole chunk, from its first index to its last, and the extreme cells of another.
  for (std::uint32_t local = 0; local < planet::cellsInChunk; ++local) {
    all.push_back({planet::cellOfLocal(planet::ChunkKey{3, 7, 8, -2}, local), static_cast<Block>(local % 7)});
  }
  all.push_back({Cell{5, static_cast<std::int32_t>(lattice.cells) - 1, static_cast<std::int32_t>(lattice.cells) - 1, (1 << 30) - 1}, planet::blocks::water});
  all.push_back({Cell{0, 0, 0, -(1 << 30)}, planet::blocks::air});
  planet::EditOverlay overlay = overlayOf(all);
  auto const snapshot = overlay.snapshot();

  auto const text = planet::saveEditsJson(*snapshot);
  auto const bytes = planet::saveEditsBinary(*snapshot);
  REQUIRE(text.has_value());
  REQUIRE(bytes.has_value());
  CHECK(text->back() == '\n');

  for (int form = 0; form < 2; ++form) {
    auto const edits = form == 0 ? planet::loadEditsJson(lattice, *text) : planet::loadEditsBinary(lattice, *bytes);
    REQUIRE(edits.has_value());
    CHECK(edits->size() == snapshot->editCount());
    planet::EditOverlay loaded(lattice);
    REQUIRE(loaded.replace(*edits).has_value());
    CHECK(loaded.editCount() == snapshot->editCount());
    CHECK(loaded.revision() == 1u); // a load is one change
    auto const again = loaded.snapshot();
    CHECK(contentsOf(*again) == contentsOf(*snapshot));
    // Save, load, save: the same bytes.
    CHECK(*planet::saveEditsJson(*again) == *text);
    CHECK(*planet::saveEditsBinary(*again) == *bytes);
  }

  // The same bytes from threads that save the one snapshot at once.
  jobs::JobSystem pool(4);
  std::vector<std::uint64_t> hashes(8);
  pool.parallelFor(hashes.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
    for (std::size_t n = first; n < last; ++n) {
      hashes[n] = hashOf(*planet::saveEditsBinary(*snapshot)) ^ hashOf(*planet::saveEditsJson(*snapshot));
    }
  });
  for (std::uint64_t const hash : hashes) {
    CHECK(hash == hashes[0]);
  }
}

TEST_CASE("planet_edits_file_the_indices_are_deltas_a_run_of_cells_side_by_side_is_a_run_of_zeros") {
  planet::EditOverlay overlay = overlayOf({{Cell{0, 5, 0, 0}, planet::blocks::stone}, {Cell{0, 6, 0, 0}, planet::blocks::stone}, {Cell{0, 7, 0, 0}, planet::blocks::soil},
                                           {Cell{0, 10, 0, 0}, planet::blocks::air}, {Cell{0, 3, 1, 0}, planet::blocks::sand}});
  planet::EditsFile const file = planet::makeEditsFile(*overlay.snapshot());
  REQUIRE(file.chunks.size() == 1u);
  planet::ChunkEditsFile const &chunk = file.chunks[0];
  CHECK(chunk.face == 0);
  CHECK(chunk.ci == 0);
  CHECK(chunk.cj == 0);
  CHECK(chunk.ck == 0);
  // The indices are 5, 6, 7, 10 and 35 (row 1, column 3): the first, then each next less the one before less one.
  CHECK(chunk.cells == std::vector<std::uint32_t>{5, 0, 0, 2, 24});
  CHECK(chunk.blocks == std::vector<std::uint8_t>{planet::blocks::stone, planet::blocks::stone, planet::blocks::soil, planet::blocks::air, planet::blocks::sand});
  // An empty overlay is a file with no chunks.
  planet::EditOverlay empty(planet::makeLattice(earthRadius));
  CHECK(planet::makeEditsFile(*empty.snapshot()).chunks.empty());
  auto const text = planet::saveEditsJson(*empty.snapshot());
  REQUIRE(text.has_value());
  auto const loaded = planet::loadEditsJson(planet::makeLattice(earthRadius), *text);
  REQUIRE(loaded.has_value());
  CHECK(loaded->empty());
}

TEST_CASE("planet_edits_file_a_hand_written_file_with_comments_and_trailing_commas_loads_and_an_unknown_key_is_only_a_warning") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  std::string const text = R"({
  // the first pit of the colony
  "$version": 1,
  "chunks": [
    { "$version": 1, "face": 0, "ci": 1, "cj": 2, "ck": 0, "cells": [5, 0, 0], "blocks": "AAEC", "note": "kept by nobody", },
  ],
})";
  auto const edits = planet::loadEditsJson(lattice, text, "colony.edits.json");
  REQUIRE(edits.has_value());
  REQUIRE(edits->size() == 3u);
  CHECK((*edits)[0] == CellEdit{Cell{0, 32 + 5, 64, 0}, planet::blocks::air});
  CHECK((*edits)[1] == CellEdit{Cell{0, 32 + 6, 64, 0}, planet::blocks::stone});
  CHECK((*edits)[2] == CellEdit{Cell{0, 32 + 7, 64, 0}, planet::blocks::soil});
}

TEST_CASE("planet_edits_file_every_refusal_names_the_file_the_place_and_what_is_wrong_and_changes_nothing") {
  auto const chunk = [](std::string const &fields) { return std::string(R"({"chunks": [)") + "{" + fields + "}" + "]}"; };
  std::string const good = R"("face": 0, "ci": 0, "cj": 0, "ck": 0, "cells": [1], "blocks": "AQ==")";
  auto const with = [&](std::string const &key, std::string const &replacement) {
    // The good chunk with one field's text replaced.
    std::string fields = good;
    std::size_t const at = fields.find("\"" + key + "\"");
    REQUIRE(at != std::string::npos);
    std::size_t end = fields.find(", \"", at + 1);
    if (end == std::string::npos) {
      end = fields.size();
    }
    fields.replace(at, end - at, "\"" + key + "\": " + replacement);
    return chunk(fields);
  };
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), chunk(good)).has_value());

  CHECK(refusalOf(with("face", "6")).find("$.chunks[0].face: 6 is not a face of the cube") != std::string::npos);
  CHECK(refusalOf(with("face", "-1")).find("$.chunks[0].face: -1 is not a face of the cube") != std::string::npos);
  CHECK(refusalOf(with("ci", "-1")).find("not one of the lattice's") != std::string::npos);
  CHECK(refusalOf(with("cj", "-1")).find("not one of the lattice's") != std::string::npos);
  auto const chunksAcross = planet::makeLattice(earthRadius).cells / planet::chunkCells;
  CHECK(refusalOf(with("ci", std::to_string(chunksAcross))).find("$.chunks[0]: the chunk column (" + std::to_string(chunksAcross) + ", 0) is not one of the lattice's (" + std::to_string(chunksAcross) +
                                                                  " chunks a side)") != std::string::npos);
  CHECK(refusalOf(with("cj", std::to_string(chunksAcross))).find("$.chunks[0]: the chunk column (0, " + std::to_string(chunksAcross) + ") is not one of the lattice's (" + std::to_string(chunksAcross) +
                                                                  " chunks a side)") != std::string::npos);
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), with("ci", std::to_string(chunksAcross - 1))).has_value());
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), with("cj", std::to_string(chunksAcross - 1))).has_value());
  CHECK(refusalOf(with("ck", "33554432")).find("$.chunks[0].ck: the chunk layer 33554432 is beyond") != std::string::npos);
  CHECK(refusalOf(with("ck", "-33554433")).find("$.chunks[0].ck: the chunk layer -33554433 is beyond") != std::string::npos);
  CHECK(!refusalOf(with("ck", "33554432")).empty());
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), with("ck", "33554431")).has_value());
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), with("ck", "-33554432")).has_value());
  CHECK(refusalOf(with("cells", "[]")).find("a chunk with no edits is not written") != std::string::npos);
  CHECK(refusalOf(with("cells", "[1, 2]")).find("2 cells but 1 blocks") != std::string::npos);
  CHECK(refusalOf(with("cells", "[32768]")).find("$.chunks[0].cells[0]: the index runs to 32768, past the 32768 cells") != std::string::npos);
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), with("cells", "[32767]")).has_value());
  CHECK(refusalOf(chunk(R"("face": 0, "ci": 0, "cj": 0, "ck": 0, "cells": [32767, 0], "blocks": "AQE=")")).find("$.chunks[0].cells[1]: the index runs to 32768") != std::string::npos);
  CHECK(refusalOf(with("blocks", "\"Bw==\"")).find("$.chunks[0].blocks[0]: the block 7 is not one this piece knows") != std::string::npos);
  CHECK(refusalOf(with("blocks", "\"/w==\"")).find("the block 255 is not one this piece knows") != std::string::npos);

  // The order of the chunks: strictly increasing, so a file has one spelling.
  std::string const a = R"({"face": 0, "ci": 0, "cj": 1, "ck": 0, "cells": [1], "blocks": "AQ=="})";
  std::string const b = R"({"face": 0, "ci": 1, "cj": 0, "ck": 0, "cells": [1], "blocks": "AQ=="})";
  CHECK(planet::loadEditsJson(planet::makeLattice(earthRadius), "{\"chunks\": [" + a + "," + b + "]}").has_value());
  CHECK(refusalOf("{\"chunks\": [" + b + "," + a + "]}").find("$.chunks[1]: the chunks must be in strictly increasing order") != std::string::npos);
  CHECK(refusalOf("{\"chunks\": [" + a + "," + a + "]}").find("$.chunks[1]: the chunks must be in strictly increasing order") != std::string::npos);
  std::string const c = R"({"face": 1, "ci": 0, "cj": 0, "ck": -3, "cells": [1], "blocks": "AQ=="})";
  CHECK(refusalOf("{\"chunks\": [" + c + "," + a + "]}").find("$.chunks[1]") != std::string::npos);

  // The text's own problems: a field of the wrong kind has its line and column, a syntax error too.
  std::string const wrongKind = refusalOf("{\n  \"chunks\": [\n    {\"face\": \"zero\", \"ci\": 0, \"cj\": 0, \"ck\": 0, \"cells\": [1], \"blocks\": \"AQ==\"}\n  ]\n}");
  CHECK(wrongKind.find("save.edits.json:3:") == 0);
  CHECK(wrongKind.find("$.chunks[0].face") != std::string::npos);
  // One error says no more; two say that one more was left out, three that two were (the count is of the errors after the first).
  CHECK(wrongKind.find("more") == std::string::npos);
  std::string const twoWrong = refusalOf(R"({"chunks": [{"face": "zero", "ci": "one", "cj": 0, "ck": 0, "cells": [1], "blocks": "AQ=="}]})");
  CHECK(twoWrong.ends_with(" (and 1 more)"));
  std::string const threeWrong = refusalOf(R"({"chunks": [{"face": "zero", "ci": "one", "cj": "two", "ck": 0, "cells": [1], "blocks": "AQ=="}]})");
  CHECK(threeWrong.ends_with(" (and 2 more)"));
  std::string const syntax = refusalOf("{\"chunks\": [");
  CHECK(syntax.find("save.edits.json:") == 0);
  CHECK(!refusalOf("").empty());
  CHECK(!refusalOf("[]").empty());
  CHECK(refusalOf(chunk(R"("face": 0, "ci": 0, "cj": 0, "ck": 0, "cells": [1], "blocks": "AQ")")).find("blocks") != std::string::npos); // base64 without its padding

  // A refused file leaves an overlay that has been loaded before as it was (the caller replaces only on success).
  planet::EditOverlay overlay = overlayOf(colony());
  std::uint64_t const revision = overlay.revision();
  std::size_t const count = overlay.editCount();
  auto const refused = planet::loadEditsJson(overlay.lattice(), with("face", "6"));
  CHECK(!refused.has_value());
  CHECK(overlay.revision() == revision);
  CHECK(overlay.editCount() == count);
}

TEST_CASE("planet_edits_file_a_damaged_binary_file_is_refused_or_loads_edits_that_all_pass_the_checks_and_never_crashes") {
  planet::Lattice const lattice = planet::makeLattice(earthRadius);
  planet::EditOverlay source = overlayOf(colony());
  auto const bytes = planet::saveEditsBinary(*source.snapshot());
  REQUIRE(bytes.has_value());
  math::Stream stream(97);
  std::size_t refused = 0;
  std::size_t loaded = 0;
  for (int trial = 0; trial < 600; ++trial) {
    std::vector<std::uint8_t> damaged = *bytes;
    switch (stream.below(3u)) {
    case 0: // a flipped bit
      damaged[stream.below(damaged.size())] ^= static_cast<std::uint8_t>(1u << stream.below(8u));
      break;
    case 1: // a cut
      damaged.resize(stream.below(damaged.size()));
      break;
    default: // a random byte
      damaged[stream.below(damaged.size())] = static_cast<std::uint8_t>(stream.below(256u));
      break;
    }
    auto const edits = planet::loadEditsBinary(lattice, damaged, "damaged.edits");
    if (!edits) {
      ++refused;
      CHECK(!edits.error().empty());
      continue;
    }
    ++loaded;
    planet::EditOverlay overlay(lattice);
    CHECK(overlay.replace(*edits).has_value()); // every edit passed `checkEdit`
  }
  CHECK(refused > 0);
  CHECK(refused + loaded == 600u);
  // Text too: random edits of the characters.
  auto const text = planet::saveEditsJson(*source.snapshot());
  REQUIRE(text.has_value());
  for (int trial = 0; trial < 400; ++trial) {
    std::string damaged = *text;
    damaged[stream.below(damaged.size())] = static_cast<char>(stream.below(128u));
    if (stream.below(4u) == 0) {
      damaged.resize(stream.below(damaged.size()));
    }
    auto const edits = planet::loadEditsJson(lattice, damaged, "damaged.edits.json");
    if (edits) {
      planet::EditOverlay overlay(lattice);
      CHECK(overlay.replace(*edits).has_value());
    } else {
      CHECK(!edits.error().empty());
    }
  }
}

namespace {

// The first values (2026-11-27): the colony above, as the save writes it. A change needs a stated reason.
constexpr std::uint64_t goldenColonyJson = 7332215256566958086ull;
constexpr std::uint64_t goldenColonyBinary = 4594005217092177709ull;

} // namespace

TEST_CASE("planet_edits_file_the_colony_saves_to_pinned_bytes_and_the_cost_of_a_scattered_and_a_dense_save_is_measured") {
  planet::EditOverlay colonyOverlay = overlayOf(colony());
  auto const text = planet::saveEditsJson(*colonyOverlay.snapshot());
  auto const bytes = planet::saveEditsBinary(*colonyOverlay.snapshot());
  REQUIRE(text.has_value());
  REQUIRE(bytes.has_value());
  MESSAGE("colony: ", colonyOverlay.editCount(), " edits in ", colonyOverlay.snapshot()->chunks().size(), " chunks: json ", text->size(), " bytes (", static_cast<double>(text->size()) / static_cast<double>(colonyOverlay.editCount()),
          " an edit), binary ", bytes->size(), " (", static_cast<double>(bytes->size()) / static_cast<double>(colonyOverlay.editCount()), " an edit); hashes ", hashOf(*text), " and ", hashOf(*bytes));
  CHECK(hashOf(*text) == goldenColonyJson);
  CHECK(hashOf(*bytes) == goldenColonyBinary);

  // Scattered: 1,000 edits in about 1,000 chunks, the worst case for a list per chunk.
  planet::EditOverlay spread = overlayOf(scattered(1000, 93));
  auto const spreadText = planet::saveEditsJson(*spread.snapshot());
  auto const spreadBytes = planet::saveEditsBinary(*spread.snapshot());
  REQUIRE(spreadText.has_value());
  REQUIRE(spreadBytes.has_value());
  MESSAGE("scattered: ", spread.editCount(), " edits in ", spread.snapshot()->chunks().size(), " chunks: json ", spreadText->size(), " bytes (", static_cast<double>(spreadText->size()) / static_cast<double>(spread.editCount()),
          " an edit), binary ", spreadBytes->size(), " (", static_cast<double>(spreadBytes->size()) / static_cast<double>(spread.editCount()), " an edit)");

  // Dense: a whole chunk of one block with a few others (what a levelled platform is).
  std::vector<CellEdit> dense;
  for (std::uint32_t local = 0; local < planet::cellsInChunk; ++local) {
    dense.push_back({planet::cellOfLocal(planet::ChunkKey{2, 40, 40, 3}, local), local % 97 == 0 ? planet::blocks::air : planet::blocks::stone});
  }
  planet::EditOverlay platform = overlayOf(dense);
  auto const denseText = planet::saveEditsJson(*platform.snapshot());
  auto const denseBytes = planet::saveEditsBinary(*platform.snapshot());
  REQUIRE(denseText.has_value());
  REQUIRE(denseBytes.has_value());
  MESSAGE("dense: ", platform.editCount(), " edits in one chunk: json ", denseText->size(), " bytes (", static_cast<double>(denseText->size()) / static_cast<double>(platform.editCount()), " an edit), binary ", denseBytes->size(),
          " (", static_cast<double>(denseBytes->size()) / static_cast<double>(platform.editCount()), " an edit)");
  // The binary form of a dense chunk is the blocks (one byte) and the deltas (one byte each, all zeros): two bytes an edit and a little more.
  CHECK(denseBytes->size() < platform.editCount() * 3);
  CHECK(denseBytes->size() < denseText->size());
}
