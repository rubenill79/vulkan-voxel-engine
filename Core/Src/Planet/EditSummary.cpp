#include "Planet/EditSummary.hpp"

#include <algorithm>
#include <cmath>
#include <map>

#include "Assert/Assert.hpp"
#include "Planet/Bounds.hpp"

namespace planet {

namespace {

constexpr auto columnCells = static_cast<std::int32_t>(chunkCells);
constexpr auto blockCells = static_cast<std::int32_t>(summaryCells);
constexpr double blockCellsD = static_cast<double>(summaryCells);
/** The cell columns of a block's footprint: 8 x 8. */
constexpr double blockArea = blockCellsD * blockCellsD;
constexpr double halfPi = 0x1.921fb54442d18p+0;

bool isSolidBlock(Block block) noexcept { return block != blocks::air && block != blocks::water; }

glm::dvec3 blockCentreDirection(Lattice const &lattice, SummaryKey key) noexcept {
  return cellCentreDirection(lattice, Cell{key.face, key.bi * blockCells + blockCells / 2, key.bj * blockCells + blockCells / 2, 0});
}

glm::dvec3 columnCentreDirection(Lattice const &lattice, ColumnKey key) noexcept {
  return cellCentreDirection(lattice, Cell{key.face, key.ci * columnCells + columnCells / 2, key.cj * columnCells + columnCells / 2, 0});
}

double chord(glm::dvec3 const &a, glm::dvec3 const &b) noexcept {
  glm::dvec3 const d = a - b;
  return std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
}

/** The metres of a lattice cell at a face's middle, where a cell is largest (`cellsAcross`): an angle in radians per cell is this over the radius, and a path of `n` cells is at most `n` of them. */
double latticeCellMetres(Lattice const &lattice) noexcept { return (lattice.baseRadius + 0.5) * halfPi / static_cast<double>(lattice.cells); }

/** The kernel's half-width in lattice cells: the larger of a block and the tile's own spacing. */
double kernelWidth(Shape const &shape, Lattice const &lattice, TileKey key) {
  return std::max(blockCellsD, cellSize(shape, key) / latticeCellMetres(lattice));
}

/** What decides whether a block can reach a tile: the tile's middle and the angles (as chord bounds) that its samples and a kernel's reach cover. */
struct Reach {
  glm::dvec3 centre{0.0};
  /** The angle from the tile's middle to its apron's corners, widened. */
  double tileAngle = 0.0;
  /** The angle a kernel reaches from a block's middle, `2 w` cells (a path along the lattice's lines is at most `|dx| + |dy|` cells). */
  double kernelAngle = 0.0;
};

Reach reachOf(Shape const &shape, Lattice const &lattice, TileKey key) {
  Reach reach;
  reach.centre = tileCentreDirection(key, shape.cells);
  double widest = 0.0;
  auto const last = static_cast<std::int32_t>(shape.cells) + 1;
  for (std::int32_t const a : {-1, last}) {
    for (std::int32_t const b : {-1, last}) {
      widest = std::max(widest, chord(sampleDirection(key, a, b, shape.cells), reach.centre));
    }
  }
  // chord <= angle <= (pi / 2) chord for an angle up to pi: a chord that is over the bound made of angles is surely out of reach.
  reach.tileAngle = halfPi * widest;
  reach.kernelAngle = 2.0 * kernelWidth(shape, lattice, key) * latticeCellMetres(lattice) / shape.radius;
  return reach;
}

/**
 * The presence marker of a tile coarser than a block (ADR 019): each candidate block lands on the samples of the tile's own grid that hold at least a quarter of it by bilinear weight, in the tile's own
 * sample coordinates (`facePointOf` of the block's direction), so that **the nearest corner of the cell that holds the block always does** (the four weights sum to 1) whatever the lattice's turn against
 * the tile. A sample that blocks landed on takes +1 when their built fractions sum to at least their dug fractions and -1 when they sum to less: the smooth mark it had is replaced. A block on another face
 * of the cube puts nothing (the smooth kernel is clipped at a cube's edge in the same way), and a sample outside the apron (-1 to `cells + 1`) is not the tile's, so it is skipped. Returns whether any sample was marked.
 */
bool markPresence(Shape const &shape, TileKey key, std::span<EditSummary::Entry const *const> candidates, TileEdits &edits, std::uint32_t side) {
  std::vector<double> built;
  std::vector<double> dug;
  double const across = static_cast<double>(shape.cells) * static_cast<double>(std::uint64_t{1} << key.level);
  double const firstI = static_cast<double>(key.i) * static_cast<double>(shape.cells);
  double const firstJ = static_cast<double>(key.j) * static_cast<double>(shape.cells);
  for (EditSummary::Entry const *entry : candidates) {
    if (entry->summary.built == 0.0f && entry->summary.dug == 0.0f) {
      continue;
    }
    FacePoint const point = facePointOf(entry->centre);
    if (point.face != key.face) {
      continue;
    }
    // The block's middle in the tile's sample units: sample `a` of the tile is at `a`, so the apron runs from -1 to `cells + 1`.
    double const u = (point.s + 1.0) * 0.5 * across - firstI;
    double const v = (point.t + 1.0) * 0.5 * across - firstJ;
    double const lowU = std::floor(u);
    double const lowV = std::floor(v);
    double const fractionU = u - lowU;
    double const fractionV = v - lowV;
    for (int db = 0; db < 2; ++db) {
      for (int da = 0; da < 2; ++da) {
        double const weight = (da == 0 ? 1.0 - fractionU : fractionU) * (db == 0 ? 1.0 - fractionV : fractionV);
        if (weight < 0.25) {
          continue;
        }
        double const a = lowU + static_cast<double>(da);
        double const b = lowV + static_cast<double>(db);
        // Sample (a, b) is at column a + 1 and row b + 1 of the grid with its apron.
        if (a < -1.0 || b < -1.0 || a > static_cast<double>(shape.cells) + 1.0 || b > static_cast<double>(shape.cells) + 1.0) {
          continue;
        }
        if (built.empty()) {
          built.assign(edits.mark.size(), 0.0);
          dug.assign(edits.mark.size(), 0.0);
        }
        std::size_t const at = static_cast<std::size_t>(b + 1.0) * side + static_cast<std::size_t>(a + 1.0);
        built[at] += static_cast<double>(entry->summary.built);
        dug[at] += static_cast<double>(entry->summary.dug);
      }
    }
  }
  bool marked = false;
  for (std::size_t at = 0; at < built.size(); ++at) {
    if (built[at] == 0.0 && dug[at] == 0.0) {
      continue;
    }
    edits.mark[at] = built[at] >= dug[at] ? 1.0f : -1.0f;
    marked = true;
  }
  return marked;
}

} // namespace

ColumnBlocks summarizeColumn(VoxelWorld const &world, std::span<float const> heights, ColumnKey column, EditSnapshot const &edits) {
  ENGINE_ASSERT(heights.size() == surfaceCount, "one height for each padded column");
  ColumnBlocks result{};
  struct Item {
    std::uint32_t at;
    std::int32_t k;
    Block block;
  };
  std::vector<Item> items;
  edits.forEachInColumn(column, [&](ChunkEdits const &chunk) {
    for (std::size_t n = 0; n < chunk.size(); ++n) {
      Cell const cell = cellOfLocal(chunk.key, chunk.cells[n]);
      auto const li = static_cast<std::uint32_t>(cell.i - column.ci * columnCells);
      auto const lj = static_cast<std::uint32_t>(cell.j - column.cj * columnCells);
      items.push_back({lj * chunkCells + li, cell.k, chunk.blocks[n]});
    }
  });
  if (items.empty() || heights.size() != surfaceCount) {
    return result;
  }
  // By cell column, the highest layer first.
  std::stable_sort(items.begin(), items.end(), [](Item const &a, Item const &b) { return a.at != b.at ? a.at < b.at : a.k > b.k; });
  struct Sums {
    std::int64_t delta = 0;
    std::uint32_t built = 0;
    std::uint32_t dug = 0;
    std::int64_t deepest = 0;
  };
  std::array<Sums, summaryBlocksAcross * summaryBlocksAcross> sums{};
  for (std::size_t first = 0; first < items.size();) {
    std::size_t last = first;
    while (last + 1 < items.size() && items[last + 1].at == items[first].at) {
      ++last;
    }
    std::uint32_t const li = items[first].at % chunkCells;
    std::uint32_t const lj = items[first].at / chunkCells;
    Sums &block = sums[(lj / summaryCells) * summaryBlocksAcross + (li / summaryCells)];
    std::int32_t const surface = surfaceLevel(world, heights[static_cast<std::size_t>(lj + 1) * paddedCells + (li + 1)]);
    std::optional<std::int32_t> top;
    for (std::size_t n = first; n <= last && items[n].k > surface; ++n) {
      if (isSolidBlock(items[n].block)) {
        top = items[n].k;
        break;
      }
    }
    if (top) {
      block.delta += static_cast<std::int64_t>(*top) - surface;
      ++block.built;
    } else {
      // A dug column: the run of non-solid edits from the surface down.
      std::int32_t expected = surface;
      std::int64_t run = 0;
      for (std::size_t n = first; n <= last; ++n) {
        if (items[n].k > surface) {
          continue;
        }
        if (items[n].k != expected || isSolidBlock(items[n].block)) {
          break;
        }
        ++run;
        --expected;
      }
      if (run > 0) {
        block.delta -= run;
        ++block.dug;
        block.deepest = std::max(block.deepest, run);
      }
    }
    first = last + 1;
  }
  for (std::size_t n = 0; n < sums.size(); ++n) {
    result[n].heightDelta = static_cast<float>(static_cast<double>(sums[n].delta) / blockArea);
    result[n].built = static_cast<float>(static_cast<double>(sums[n].built) / blockArea);
    result[n].dug = static_cast<float>(static_cast<double>(sums[n].dug) / blockArea);
    result[n].deepest = static_cast<float>(sums[n].deepest);
  }
  return result;
}

BlockSummary const *EditSummary::find(SummaryKey key) const noexcept {
  auto const at = std::lower_bound(entries_.begin(), entries_.end(), key, [](Entry const &entry, SummaryKey const &k) { return entry.key < k; });
  return at != entries_.end() && at->key == key ? &at->summary : nullptr;
}

EditSummaryTable::EditSummaryTable(std::shared_ptr<gen::Program const> program, std::size_t entry, VoxelWorld const &world) : program_(std::move(program)), entry_(entry), world_(world) {
  ENGINE_CHECK(program_ != nullptr, "a summary table needs a program");
  auto empty = std::make_shared<EditSummary>();
  empty->lattice_ = world_.lattice;
  current_ = std::move(empty);
}

std::shared_ptr<EditSummary const> EditSummaryTable::update(jobs::JobSystem &jobs, EditSnapshot const &snapshot, std::span<ColumnKey const> changed) {
  std::vector<ColumnKey> columns(changed.begin(), changed.end());
  std::stable_sort(columns.begin(), columns.end());
  columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
  std::vector<ColumnBlocks> results(columns.size());
  jobs.parallelFor(columns.size(), 1, [&](std::size_t first, std::size_t last) noexcept {
    for (std::size_t n = first; n < last; ++n) {
      bool present = false;
      snapshot.forEachInColumn(columns[n], [&present](ChunkEdits const &) { present = true; });
      if (!present) {
        continue;
      }
      std::vector<float> heights(surfaceCount);
      sampleSurface(*program_, entry_, world_, ChunkKey{columns[n].face, columns[n].ci, columns[n].cj, 0}, heights);
      results[n] = summarizeColumn(world_, heights, columns[n], snapshot);
    }
  });
  std::map<SummaryKey, BlockSummary> merged;
  for (EditSummary::Entry const &entry : current_->entries()) {
    merged.emplace(entry.key, entry.summary);
  }
  auto const across = static_cast<std::int32_t>(summaryBlocksAcross);
  for (std::size_t n = 0; n < columns.size(); ++n) {
    for (std::int32_t bj = 0; bj < across; ++bj) {
      for (std::int32_t bi = 0; bi < across; ++bi) {
        SummaryKey const key{columns[n].face, columns[n].ci * across + bi, columns[n].cj * across + bj};
        BlockSummary const &block = results[n][static_cast<std::size_t>(bj * across + bi)];
        if (block.empty()) {
          merged.erase(key);
        } else {
          merged[key] = block;
        }
      }
    }
  }
  auto made = std::make_shared<EditSummary>();
  made->lattice_ = world_.lattice;
  made->revision_ = snapshot.revision();
  made->entries_.reserve(merged.size());
  for (auto const &[key, summary] : merged) {
    made->entries_.push_back(EditSummary::Entry{key, summary, blockCentreDirection(world_.lattice, key)});
  }
  current_ = std::move(made);
  return current_;
}

std::optional<TileEdits> splatSummary(Shape const &shape, TileKey key, EditSummary const &summary, SplatOptions options) {
  if (summary.empty()) {
    return std::nullopt;
  }
  Lattice const &lattice = summary.lattice();
  Reach const reach = reachOf(shape, lattice, key);
  std::vector<EditSummary::Entry const *> candidates;
  for (EditSummary::Entry const &entry : summary.entries()) {
    if (chord(entry.centre, reach.centre) <= reach.tileAngle + reach.kernelAngle) {
      candidates.push_back(&entry);
    }
  }
  if (candidates.empty()) {
    return std::nullopt;
  }
  double const width = kernelWidth(shape, lattice, key);
  double const scale = blockArea / (width * width);
  std::uint32_t const side = shape.cells + 3;
  TileEdits edits;
  edits.delta.assign(static_cast<std::size_t>(side) * side, 0.0f);
  edits.mark.assign(static_cast<std::size_t>(side) * side, 0.0f);
  bool any = false;
  for (std::uint32_t row = 0; row < side; ++row) {
    for (std::uint32_t column = 0; column < side; ++column) {
      glm::dvec3 const direction = sampleDirection(key, static_cast<std::int32_t>(column) - 1, static_cast<std::int32_t>(row) - 1, shape.cells);
      // A sample is within the kernel of a block only if its chord from the block's middle is under the kernel's reach: the atan2 of a sample's lattice point is paid only near an edit.
      std::optional<LatticePoint> point;
      double delta = 0.0;
      double mark = 0.0;
      bool reached = false;
      for (EditSummary::Entry const *entry : candidates) {
        if (chord(entry->centre, direction) > reach.kernelAngle) {
          continue;
        }
        if (!point) {
          point = latticePointOf(lattice, direction);
        }
        if (entry->key.face != point->face) {
          continue;
        }
        double const dx = std::fabs(point->x - (static_cast<double>(entry->key.bi) * blockCellsD + blockCellsD * 0.5));
        double const dy = std::fabs(point->y - (static_cast<double>(entry->key.bj) * blockCellsD + blockCellsD * 0.5));
        if (!(dx < width) || !(dy < width)) {
          continue;
        }
        double const weight = scale * (1.0 - dx / width) * (1.0 - dy / width);
        delta += static_cast<double>(entry->summary.heightDelta) * weight;
        mark += (static_cast<double>(entry->summary.built) - static_cast<double>(entry->summary.dug)) * weight;
        reached = true;
      }
      if (!reached) {
        continue;
      }
      any = true;
      std::size_t const at = static_cast<std::size_t>(row) * side + column;
      edits.delta[at] = static_cast<float>(delta);
      edits.mark[at] = static_cast<float>(std::clamp(mark, -1.0, 1.0));
    }
  }
  if (options.marker && width > blockCellsD) {
    any = markPresence(shape, key, candidates, edits, side) || any;
  }
  if (!any) {
    return std::nullopt;
  }
  // The tile sinks by the largest rise of its own samples, and by the deepest dig of any block that can reach it (the candidates: a superset, so a tile near an edit may sink a little more than it must).
  float rise = 0.0f;
  for (std::uint32_t row = 1; row <= shape.cells + 1; ++row) {
    for (std::uint32_t column = 1; column <= shape.cells + 1; ++column) {
      rise = std::max(rise, edits.delta[static_cast<std::size_t>(row) * side + column]);
    }
  }
  float deepest = 0.0f;
  for (EditSummary::Entry const *entry : candidates) {
    deepest = std::max(deepest, entry->summary.deepest);
  }
  edits.sink = rise + deepest;
  return edits;
}

bool summaryTouchesTile(Shape const &shape, Lattice const &lattice, TileKey key, std::span<ColumnKey const> columns) {
  Reach const reach = reachOf(shape, lattice, key);
  // A change in a column alters blocks anywhere in it (up to 16 cells each way from its middle, 32 along a path of lines), and each block's kernel reaches `2 w` further.
  double const columnAngle = static_cast<double>(columnCells) * latticeCellMetres(lattice) / shape.radius;
  for (ColumnKey const column : columns) {
    if (chord(columnCentreDirection(lattice, column), reach.centre) <= reach.tileAngle + reach.kernelAngle + columnAngle) {
      return true;
    }
  }
  return false;
}

} // namespace planet
