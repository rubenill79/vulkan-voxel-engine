#include "Planet/Edits.hpp"

#include <algorithm>
#include <array>
#include <format>

#include "Math/Integer.hpp"

namespace planet {

namespace {

constexpr auto size = static_cast<std::int32_t>(chunkCells);

/** The layers a cell may be in: a chunk's layer index is an int32 and the chunk at +2^25 would start at cell 2^30 (ADR 016). */
constexpr std::int32_t layerLimit = 1 << 30;

struct Item {
  ChunkKey chunk;
  std::uint32_t local = 0;
  Block block = blocks::air;
  Cell cell;
};

bool sameChunkPlace(Item const &a, Item const &b) noexcept { return a.chunk == b.chunk && a.local == b.local; }

bool before(Item const &a, Item const &b) noexcept { return a.chunk != b.chunk ? a.chunk < b.chunk : a.local < b.local; }

Item itemOf(CellEdit const &edit) noexcept { return Item{chunkOf(edit.cell), localIndexOf(edit.cell), edit.block, edit.cell}; }

void sortAndUnique(std::vector<ChunkKey> &keys) {
  std::stable_sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}

void sortAndUnique(std::vector<ColumnKey> &keys) {
  std::stable_sort(keys.begin(), keys.end());
  keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
}

/** What a change of these cells touches. */
EditChange changeOf(Lattice const &lattice, std::span<Cell const> cells) {
  EditChange change;
  change.cells = cells.size();
  for (Cell const &cell : cells) {
    std::vector<ChunkKey> const keys = chunksChangedBy(lattice, cell);
    change.chunks.insert(change.chunks.end(), keys.begin(), keys.end());
    change.columns.push_back(columnOf(chunkOf(cell)));
  }
  sortAndUnique(change.chunks);
  sortAndUnique(change.columns);
  return change;
}

} // namespace

std::uint32_t localIndexOf(Cell const &cell) noexcept {
  auto const li = static_cast<std::uint32_t>(math::floorMod<std::int32_t>(cell.i, size));
  auto const lj = static_cast<std::uint32_t>(math::floorMod<std::int32_t>(cell.j, size));
  auto const lk = static_cast<std::uint32_t>(math::floorMod<std::int32_t>(cell.k, size));
  return (lk * chunkCells + lj) * chunkCells + li;
}

Cell cellOfLocal(ChunkKey const &key, std::uint32_t index) noexcept {
  std::uint32_t const li = index % chunkCells;
  std::uint32_t const lj = (index / chunkCells) % chunkCells;
  std::uint32_t const lk = index / (chunkCells * chunkCells);
  return Cell{key.face, key.ci * size + static_cast<std::int32_t>(li), key.cj * size + static_cast<std::int32_t>(lj), key.ck * size + static_cast<std::int32_t>(lk)};
}

std::optional<std::string> checkEdit(Lattice const &lattice, Cell const &cell, Block block) {
  if (!isValid(lattice, cell)) {
    return std::format("the cell (face {}, {}, {}, layer {}) is not one of the lattice's (faces 0 to 5, {} cells a side)", static_cast<unsigned>(cell.face), cell.i, cell.j, cell.k, lattice.cells);
  }
  if (cell.k < -layerLimit || cell.k >= layerLimit) {
    return std::format("the layer {} is beyond the {} that a chunk's layer index holds", cell.k, layerLimit);
  }
  if (block > mostBlock) {
    return std::format("the block {} is not one this piece knows (0 to {})", static_cast<unsigned>(block), static_cast<unsigned>(mostBlock));
  }
  return std::nullopt;
}

std::optional<Block> ChunkEdits::find(std::uint32_t local) const noexcept {
  auto const at = std::lower_bound(cells.begin(), cells.end(), local);
  if (at == cells.end() || *at != local) {
    return std::nullopt;
  }
  return blocks[static_cast<std::size_t>(at - cells.begin())];
}

std::vector<ChunkKey> chunksChangedBy(Lattice const &lattice, Cell const &cell) {
  // The chunks whose padded block holds the cell: the cell's own and the chunks of the cells it touches. A cell at a chunk's border is in the padding of the chunk across it (across a cube's edge: the
  // fold's), and one at two borders is in the padding's diagonal of the chunk across both; so the columns the cell can be a neighbour of are found by stepping across a border once and twice (every
  // order), and each column's chunk is taken in its own layer and, at a layer's border, in the layer beside it too.
  constexpr std::array<Side, 4> sides{Side::PlusI, Side::MinusI, Side::PlusJ, Side::MinusJ};
  auto const atBorder = [](Cell const &c, Side side) {
    switch (side) {
    case Side::PlusI:
      return math::floorMod<std::int32_t>(c.i, size) == size - 1;
    case Side::MinusI:
      return math::floorMod<std::int32_t>(c.i, size) == 0;
    case Side::PlusJ:
      return math::floorMod<std::int32_t>(c.j, size) == size - 1;
    case Side::MinusJ:
      return math::floorMod<std::int32_t>(c.j, size) == 0;
    }
    return false;
  };
  std::vector<Cell> columns{cell};
  for (Side const side : sides) {
    if (atBorder(cell, side)) {
      columns.push_back(neighbour(lattice.cells, cell, side));
    }
  }
  std::size_t const firstStep = columns.size();
  for (std::size_t n = 1; n < firstStep; ++n) {
    Cell const stepped = columns[n];
    for (Side const side : sides) {
      if (atBorder(stepped, side)) {
        columns.push_back(neighbour(lattice.cells, stepped, side));
      }
    }
  }
  auto const lk = math::floorMod<std::int32_t>(cell.k, size);
  std::vector<ChunkKey> keys;
  for (Cell const &column : columns) {
    ChunkKey const own = chunkOf(column);
    keys.push_back(own);
    if (lk == 0 || lk == size - 1) {
      ChunkKey beside = own;
      beside.ck += lk == 0 ? -1 : 1;
      keys.push_back(beside);
    }
  }
  sortAndUnique(keys);
  return keys;
}

std::uint64_t EditSnapshot::bytes() const noexcept {
  std::uint64_t total = 0;
  for (auto const &[key, edits] : chunks_) {
    total += static_cast<std::uint64_t>(edits->size()) * (sizeof(std::uint16_t) + sizeof(Block));
  }
  return total;
}

ChunkEdits const *EditSnapshot::find(ChunkKey const &key) const noexcept {
  auto const at = chunks_.find(key);
  return at == chunks_.end() ? nullptr : at->second.get();
}

std::optional<Block> EditSnapshot::at(Cell const &cell) const noexcept {
  ChunkEdits const *const edits = find(chunkOf(cell));
  return edits == nullptr ? std::nullopt : edits->find(localIndexOf(cell));
}

EditOverlay::EditOverlay(Lattice const &lattice) : lattice_(lattice) {}

std::optional<Block> EditOverlay::get(Cell const &cell) const noexcept {
  auto const at = chunks_.find(chunkOf(cell));
  return at == chunks_.end() ? std::nullopt : at->second->find(localIndexOf(cell));
}

std::expected<EditChange, std::string> EditOverlay::set(Cell const &cell, Block block) {
  CellEdit const edit{cell, block};
  return setMany(std::span<CellEdit const>(&edit, 1));
}

std::expected<EditChange, std::string> EditOverlay::setMany(std::span<CellEdit const> edits) {
  for (std::size_t n = 0; n < edits.size(); ++n) {
    if (std::optional<std::string> problem = checkEdit(lattice_, edits[n].cell, edits[n].block)) {
      return std::unexpected(std::format("edit {}: {}", n, *problem));
    }
  }
  std::vector<Item> items;
  items.reserve(edits.size());
  for (CellEdit const &edit : edits) {
    items.push_back(itemOf(edit));
  }
  // The last write of a cell wins: a stable sort keeps the writes of one cell in the order they were given, and the last of a run is the one that stays.
  std::stable_sort(items.begin(), items.end(), before);
  std::vector<Cell> changed;
  std::size_t added = 0;
  for (std::size_t first = 0; first < items.size();) {
    std::size_t last = first;
    while (last + 1 < items.size() && items[last + 1].chunk == items[first].chunk) {
      ++last;
    }
    ChunkKey const chunk = items[first].chunk;
    auto const existing = chunks_.find(chunk);
    ChunkEdits const *const old = existing == chunks_.end() ? nullptr : existing->second.get();
    // The merge of the old list with this chunk's writes, both sorted by local index.
    auto merged = std::make_shared<ChunkEdits>();
    merged->key = chunk;
    std::size_t o = 0;
    std::size_t groupChanged = 0;
    std::size_t groupAdded = 0;
    std::size_t n = first;
    auto const takeOld = [&] {
      merged->cells.push_back(old->cells[o]);
      merged->blocks.push_back(old->blocks[o]);
      ++o;
    };
    while (n <= last) {
      // The last write of this place, and where the run of writes to it ends.
      std::size_t run = n;
      while (run + 1 <= last && sameChunkPlace(items[run + 1], items[n])) {
        ++run;
      }
      Item const &write = items[run];
      while (old != nullptr && o < old->size() && old->cells[o] < write.local) {
        takeOld();
      }
      if (old != nullptr && o < old->size() && old->cells[o] == write.local) {
        if (old->blocks[o] != write.block) {
          changed.push_back(write.cell);
          ++groupChanged;
        }
        ++o; // replaced
      } else {
        changed.push_back(write.cell);
        ++groupChanged;
        ++groupAdded;
      }
      merged->cells.push_back(static_cast<std::uint16_t>(write.local));
      merged->blocks.push_back(write.block);
      n = run + 1;
    }
    while (old != nullptr && o < old->size()) {
      takeOld();
    }
    if (groupChanged > 0) {
      chunks_[chunk] = std::move(merged);
      added += groupAdded;
    }
    first = last + 1;
  }
  if (changed.empty()) {
    return EditChange{};
  }
  editCount_ += added;
  ++revision_;
  cached_.reset();
  return changeOf(lattice_, changed);
}

std::expected<EditChange, std::string> EditOverlay::replace(std::span<CellEdit const> edits) {
  for (std::size_t n = 0; n < edits.size(); ++n) {
    if (std::optional<std::string> problem = checkEdit(lattice_, edits[n].cell, edits[n].block)) {
      return std::unexpected(std::format("edit {}: {}", n, *problem));
    }
  }
  std::uint64_t const revision = revision_;
  EditChange change = clear();
  std::expected<EditChange, std::string> const made = setMany(edits);
  if (!made) {
    return std::unexpected(made.error()); // cannot happen after the checks above
  }
  if (revision_ != revision) {
    revision_ = revision + 1; // a replacement is one change, not a clear and a batch (the cached snapshot was dropped by the clear and the batch: nothing took one in between)
  }
  change.cells += made->cells;
  change.chunks.insert(change.chunks.end(), made->chunks.begin(), made->chunks.end());
  change.columns.insert(change.columns.end(), made->columns.begin(), made->columns.end());
  sortAndUnique(change.chunks);
  sortAndUnique(change.columns);
  return change;
}

EditChange EditOverlay::clear() {
  std::vector<Cell> cells;
  cells.reserve(editCount_);
  for (auto const &[key, edits] : chunks_) {
    for (std::uint16_t const local : edits->cells) {
      cells.push_back(cellOfLocal(key, local));
    }
  }
  if (cells.empty()) {
    return EditChange{};
  }
  chunks_.clear();
  editCount_ = 0;
  ++revision_;
  cached_.reset();
  return changeOf(lattice_, cells);
}

std::shared_ptr<EditSnapshot const> EditOverlay::snapshot() {
  if (cached_ == nullptr) {
    auto made = std::make_shared<EditSnapshot>();
    made->chunks_ = chunks_;
    made->revision_ = revision_;
    made->editCount_ = editCount_;
    cached_ = std::move(made);
  }
  return cached_;
}

} // namespace planet
