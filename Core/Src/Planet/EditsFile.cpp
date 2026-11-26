#include "Planet/EditsFile.hpp"

#include <format>

namespace planet {

namespace {

constexpr std::int64_t chunkLayerLimit = std::int64_t{1} << 25;

/** The first error of a report, as a sentence (`format` gives `file:line:col: error: path: message` for text, and the offset's own line for bytes). */
template <class Format> std::string firstError(serialization::ReadReport const &report, Format &&format) {
  for (serialization::Issue const &issue : report.issues) {
    if (issue.severity == serialization::Severity::Error) {
      std::string text = format(issue);
      if (report.errors > 1) {
        text += std::format(" (and {} more)", report.errors - 1);
      }
      return text;
    }
  }
  return "the file could not be read";
}

} // namespace

EditsFile makeEditsFile(EditSnapshot const &snapshot) {
  EditsFile file;
  file.chunks.reserve(snapshot.chunks().size());
  for (auto const &[key, edits] : snapshot.chunks()) {
    ChunkEditsFile chunk;
    chunk.face = key.face;
    chunk.ci = key.ci;
    chunk.cj = key.cj;
    chunk.ck = key.ck;
    chunk.cells.reserve(edits->size());
    chunk.blocks.reserve(edits->size());
    std::uint32_t previous = 0;
    for (std::size_t n = 0; n < edits->size(); ++n) {
      std::uint32_t const index = edits->cells[n];
      chunk.cells.push_back(n == 0 ? index : index - previous - 1);
      chunk.blocks.push_back(edits->blocks[n]);
      previous = index;
    }
    file.chunks.push_back(std::move(chunk));
  }
  return file;
}

std::expected<std::vector<CellEdit>, std::string> editsOf(Lattice const &lattice, EditsFile const &file) {
  std::vector<CellEdit> edits;
  std::optional<ChunkKey> previous;
  auto const chunkCount = static_cast<std::int64_t>(lattice.cells / chunkCells);
  for (std::size_t c = 0; c < file.chunks.size(); ++c) {
    ChunkEditsFile const &chunk = file.chunks[c];
    std::string const where = std::format("$.chunks[{}]", c);
    if (chunk.face < 0 || chunk.face > 5) {
      return std::unexpected(std::format("{}.face: {} is not a face of the cube (0 to 5)", where, chunk.face));
    }
    if (chunk.ci < 0 || chunk.cj < 0 || chunk.ci >= chunkCount || chunk.cj >= chunkCount) {
      return std::unexpected(std::format("{}: the chunk column ({}, {}) is not one of the lattice's ({} chunks a side)", where, chunk.ci, chunk.cj, chunkCount));
    }
    if (chunk.ck < -chunkLayerLimit || chunk.ck >= chunkLayerLimit) {
      return std::unexpected(std::format("{}.ck: the chunk layer {} is beyond the {} that a layer index holds", where, chunk.ck, chunkLayerLimit));
    }
    ChunkKey const key{static_cast<std::uint8_t>(chunk.face), chunk.ci, chunk.cj, chunk.ck};
    if (previous && !(*previous < key)) {
      return std::unexpected(std::format("{}: the chunks must be in strictly increasing order of (face, ci, cj, ck), so that a file has one spelling; this one is not after the one before it", where));
    }
    previous = key;
    if (chunk.cells.empty()) {
      return std::unexpected(std::format("{}: a chunk with no edits is not written", where));
    }
    if (chunk.cells.size() != chunk.blocks.size()) {
      return std::unexpected(std::format("{}: {} cells but {} blocks (one block for each cell)", where, chunk.cells.size(), chunk.blocks.size()));
    }
    std::uint64_t index = 0;
    for (std::size_t n = 0; n < chunk.cells.size(); ++n) {
      index = n == 0 ? chunk.cells[0] : index + chunk.cells[n] + 1;
      if (index >= cellsInChunk) {
        return std::unexpected(std::format("{}.cells[{}]: the index runs to {}, past the {} cells of a chunk", where, n, index, cellsInChunk));
      }
      Cell const cell = cellOfLocal(key, static_cast<std::uint32_t>(index));
      if (std::optional<std::string> problem = checkEdit(lattice, cell, chunk.blocks[n])) {
        return std::unexpected(std::format("{}.blocks[{}]: {}", where, n, *problem));
      }
      edits.push_back(CellEdit{cell, chunk.blocks[n]});
    }
  }
  return edits;
}

std::expected<std::string, std::string> saveEditsJson(EditSnapshot const &snapshot) {
  std::expected<std::string, serialization::Issue> text = serialization::dumpJson(makeEditsFile(snapshot));
  if (!text) {
    return std::unexpected(serialization::format(text.error()));
  }
  *text += '\n';
  return std::move(*text);
}

std::expected<std::vector<std::uint8_t>, std::string> saveEditsBinary(EditSnapshot const &snapshot) {
  std::expected<std::vector<std::uint8_t>, serialization::Issue> bytes = serialization::toBinary(makeEditsFile(snapshot));
  if (!bytes) {
    return std::unexpected(serialization::formatBinary(bytes.error()));
  }
  return std::move(*bytes);
}

std::expected<std::vector<CellEdit>, std::string> loadEditsJson(Lattice const &lattice, std::string_view text, std::string_view fileName, serialization::ParseLimits const &limits) {
  EditsFile file;
  std::expected<serialization::ReadReport, serialization::Issue> report = serialization::loadJson(text, file, limits);
  if (!report) {
    return std::unexpected(serialization::format(report.error(), fileName, text));
  }
  if (!report->ok()) {
    return std::unexpected(firstError(*report, [&](serialization::Issue const &issue) { return serialization::format(issue, fileName, text); }));
  }
  std::expected<std::vector<CellEdit>, std::string> edits = editsOf(lattice, file);
  if (!edits && !fileName.empty()) {
    return std::unexpected(std::format("{}: error: {}", fileName, edits.error()));
  }
  return edits;
}

std::expected<std::vector<CellEdit>, std::string> loadEditsBinary(Lattice const &lattice, std::span<std::uint8_t const> bytes, std::string_view fileName, serialization::BinaryLimits const &limits) {
  EditsFile file;
  std::expected<serialization::ReadReport, serialization::Issue> report = serialization::loadBinary(bytes, file, limits);
  if (!report) {
    return std::unexpected(serialization::formatBinary(report.error(), fileName));
  }
  if (!report->ok()) {
    return std::unexpected(firstError(*report, [&](serialization::Issue const &issue) { return serialization::formatBinary(issue, fileName); }));
  }
  std::expected<std::vector<CellEdit>, std::string> edits = editsOf(lattice, file);
  if (!edits && !fileName.empty()) {
    return std::unexpected(std::format("{}: error: {}", fileName, edits.error()));
  }
  return edits;
}

} // namespace planet
