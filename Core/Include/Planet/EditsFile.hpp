#pragma once

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "Planet/Edits.hpp"
#include "Serialization/Binary.hpp"
#include "Serialization/Convert.hpp"
#include "Serialization/Json.hpp"
#include "Serialization/Type.hpp"

/**
 * @file
 * The save of an overlay (Docs/adr/018-edits-overlay-and-far-summary.md, section D): **the edits alone, never the planet**, as a described value (ADR 003) so that it is text (JSON with comments, for
 * a mod's data and for reading a diff) and binary with the same schema.
 *
 * - For each chunk with edits, in key order: `{face, ci, cj, ck, cells, blocks}`. `cells` is the sorted local indices as **deltas** (the first index, then each next index less the previous less one: a run of
 *   cells side by side is a run of zeros, one byte each as a varint) and `blocks` a blob of one byte for each.
 * - **One value, one spelling**: a file whose chunks are not in strictly increasing key order, with an empty chunk, a delta that runs past the chunk or lists of different lengths is refused with a sentence that
 *   names the place (`$.chunks[3].cells[17]`), so reading then writing gives the same bytes at any number of workers and on any machine (a golden pins it).
 * - **Loading is all or nothing and goes through `checkEdit` for every edit**: a face, a cell, a layer or a block that is not the lattice's is a refusal, never an `ENGINE_CHECK`.
 */
namespace planet {

/** @brief One chunk's edits as they are written. The face is an integer so that it is a number in every format. */
struct ChunkEditsFile {
  std::int32_t face = 0;
  std::int32_t ci = 0;
  std::int32_t cj = 0;
  std::int32_t ck = 0;
  /** The sorted local indices: the first, then each next less the one before less one. */
  std::vector<std::uint32_t> cells;
  /** The block of each, one byte. */
  std::vector<std::uint8_t> blocks;
};
ENGINE_TYPE(ChunkEditsFile, "planet.ChunkEdits", 1, ENGINE_FIELD(face), ENGINE_FIELD(ci), ENGINE_FIELD(cj), ENGINE_FIELD(ck), ENGINE_FIELD(cells), ENGINE_FIELD(blocks))

/** @brief A whole overlay as it is written: the chunks that have edits, by key. */
struct EditsFile {
  std::vector<ChunkEditsFile> chunks;
};
ENGINE_TYPE(EditsFile, "planet.Edits", 1, ENGINE_FIELD(chunks))

/** @brief The file's form of a snapshot (its chunks in key order, the indices as deltas). */
EditsFile makeEditsFile(EditSnapshot const &snapshot);

/**
 * @brief The edits a file holds, or the first thing wrong with it in a sentence with the file's own path. Nothing is changed by a refusal; the edits come out in the file's order (chunks by key,
 * cells by index), so `EditOverlay::replace` of them is the overlay that was saved.
 */
std::expected<std::vector<CellEdit>, std::string> editsOf(Lattice const &lattice, EditsFile const &file);

/** @brief The text of a snapshot: canonical JSON with one final line end. Fails only for what cannot be written (nothing a snapshot holds). */
std::expected<std::string, std::string> saveEditsJson(EditSnapshot const &snapshot);

/** @brief The binary form of a snapshot (ADR 003's `EBIN`). */
std::expected<std::vector<std::uint8_t>, std::string> saveEditsBinary(EditSnapshot const &snapshot);

/**
 * @brief Read the text of a save. A syntax error, a field of the wrong kind and an edit the lattice refuses are each a sentence (`file:line:col: error: path: message`). `limits` is the parser's: the default
 * keeps only the depth, which is right for the owner's own file; a mod's file is read with `serialization::ParseLimits::untrusted()`.
 */
std::expected<std::vector<CellEdit>, std::string> loadEditsJson(Lattice const &lattice, std::string_view text, std::string_view fileName = {},
                                                                serialization::ParseLimits const &limits = serialization::ParseLimits::trusted());

/** @brief Read the bytes of a save, as `loadEditsJson` does the text. */
std::expected<std::vector<CellEdit>, std::string> loadEditsBinary(Lattice const &lattice, std::span<std::uint8_t const> bytes, std::string_view fileName = {},
                                                                  serialization::BinaryLimits const &limits = serialization::BinaryLimits::trusted());

} // namespace planet
