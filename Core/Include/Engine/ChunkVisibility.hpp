#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>
#include <glm/glm.hpp>

#include "Engine/ChunkConnectivity.hpp"
#include "Engine/Frustum.hpp"

/**
 * @brief Works out which chunks, and which regions of the see-through space in them, a viewer could see into, by searching
 * outwards from the chunk the viewer is in through that space. A cave with no way in from the open air is never reached, so its faces
 * need not be drawn, even when it is in a chunk that is drawn for other reasons (the ground over it).
 *
 * This is the "cave culling" search. Each chunk knows its see-through space in regions and which tiles of each face of the chunk each
 * region touches (see ChunkRegions), and a region of a chunk is reached from a reached region of the chunk next to it if the two
 * touch the same tile of the face between them. It is conservative: it may reach regions that are really hidden, but never skips one
 * that is in view (chunks whose state is not known yet count as see-through, all of it).
 *
 * The chunks live in a small dense grid that wraps around (a torus) so that looking one up is an array access rather
 * than a hash lookup; the search visits thousands of them a frame. The grid covers the chunks around the viewer that
 * can be loaded, and every cell remembers which chunk it holds, so chunks that share a cell can't be mixed up. The regions of the
 * chunks (which are bigger than a cell) are kept apart from it, in a pool.
 *
 * Only the layers from 0 to `layers` - 1 hold chunks (the terrain); the layer `layers` above them is the open sky,
 * which the search can start from.
 */

/**
 * @brief One cell of the grid as the GPU's copy of it is to hold it (see ChunkVisibility::takeGpuUpdates()): the culling that the GPU does
 * (GpuDraws) asks the same questions of the grid as World::cullRange() does, isVisible() and reachedRegions().
 */
struct GpuCellUpdate {
  /** @brief Which cell: its place in the grid, x + dimension * (y + dimension * z), with x and y wrapped. */
  uint32_t index = 0;
  /** @brief The chunk the cell holds, as its x (low 16 bits) and y (high 16 bits) coordinates; meaningful when STATE_HOLDS is set. */
  uint32_t identity = 0;
  /** @brief The last search that looked at the cell (the one with the number ChunkVisibility::getStamp() gives is the current one). */
  uint32_t stamp = 0;
  /** @brief What that search found: the bits of STATE_*. */
  uint32_t state = 0;

  /** @brief The search was in the chunk (it is the viewer's own). */
  static constexpr uint32_t STATE_START = 0x1;
  /** @brief The search went into the chunk. */
  static constexpr uint32_t STATE_ENTERED = 0x2;
  /** @brief The search found the chunk outside the view. */
  static constexpr uint32_t STATE_OUTSIDE = 0x4;
  /** @brief The regions the search reached, one bit each, from this bit up (eight of them). */
  static constexpr uint32_t STATE_REACHED_SHIFT = 3;
  /** @brief The chunk's regions are known (see ChunkVisibility::reachedRegions()). */
  static constexpr uint32_t STATE_KNOWN = 1u << 11;
  /** @brief The cell holds a chunk (or a bit of open air). */
  static constexpr uint32_t STATE_HOLDS = 1u << 12;
};

class ChunkVisibility {
public:
  /**
   * @brief Set how much the grid has to cover. The grid is rebuilt (empty) if it changed size.
   * @param radius How many chunks around the viewer, on the ground plane, can hold chunks.
   * @param layers How many chunks tall the terrain is; the layer above is the open sky.
   * @return True if the grid was rebuilt, so that the caller has to put every chunk into it again.
   */
  bool configure(int radius, int layers);

  /**
   * @brief Forget every chunk (the grid keeps its size).
   */
  void clear();

  /**
   * @brief Record a chunk that exists, and its see-through space. Ignored outside the terrain's layers.
   * @param coord The chunk coordinate.
   * @param regions See ChunkMeshes::regions; ChunkRegions::unknown() for a chunk that is not meshed yet (or has changed since), which
   * counts as see-through, all of it, and all of what is drawn of it is drawn.
   */
  void setChunk(glm::ivec3 const &coord, ChunkRegions const &regions);

  /**
   * @brief Record a place with no chunk in a loaded column: open air (or the sky layer above the terrain). Ignored
   * outside the terrain's layers and the sky above them.
   * @param coord The chunk coordinate.
   */
  void setOpen(glm::ivec3 const &coord);

  /**
   * @brief Forget a chunk or a bit of open air (its column was unloaded). The chunk is no longer traversed.
   * @param coord The chunk coordinate.
   */
  void remove(glm::ivec3 const &coord);

  /**
   * @brief Search outwards from the viewer's chunk, marking the chunks and the regions that can be seen into (see isVisible() and
   * reachedRegions()). A viewer above the terrain starts from every sky chunk in view instead, since its own chunk is not in the grid.
   * @param eye The chunk the viewer is in.
   * @param frustum What the viewer sees; a chunk outside it is not searched through.
   * @param allowReuse True to keep the last search's result when nothing it depends on has changed: the same chunk, the same planes (or, with a margin, the camera's
   * frustum inside the one the last search was made with), and no chunk that the search was in changed since. A camera that is not moving (most of the time, building)
   * then costs no search at all, which at a high view was the biggest part of the CPU's culling; chunks that came since (a world that streams in under a moving camera)
   * are searched into from the chunks next to them, and added to what was found, rather than searching again. False to search again (for timing it).
   * @param margin How far to move the frustum's planes out for the search, in blocks: a camera that moves or turns a little then still has what it sees inside the
   * frustum that was searched, and the result is kept (more chunks are found than the camera sees, never fewer: each chunk is still tested against the camera's own
   * frustum when it is drawn). 0 for the exact frustum, which is then kept only for the very same planes.
   * @return False if the search could not be made because the chunk (or, above the terrain, the sky over it) is not
   * known, since its column is not loaded; nothing should be skipped then.
   */
  bool search(glm::ivec3 const &eye, Frustum const &frustum, bool allowReuse = true, float margin = 0.0f);

  /** @brief What the searches since the last call came to (they are counted for the log): made whole, added to, or kept as they were. */
  struct SearchCounts {
    uint32_t full = 0;
    uint32_t extended = 0;
    uint32_t reused = 0;
  };

  /** @brief Take the counts of the searches made since the last call. */
  SearchCounts takeSearchCounts() {
    SearchCounts taken = searchCounts;
    searchCounts = SearchCounts{};
    return taken;
  }

  /**
   * @brief Check whether the last search() reached a chunk (or went into it from a chunk next to it: a wall of a cave is a chunk that
   * is drawn for the faces it has toward the cave).
   * @param coord The chunk coordinate.
   * @return False only if the chunk is known and the search did not reach it; true for chunks that are not known.
   */
  bool isVisible(glm::ivec3 const &coord) const;

  /**
   * @brief Get which regions of a chunk the last search() reached. Only asked of a chunk that isVisible().
   * @param coord The chunk coordinate.
   * @return One bit for each region (bit n is the n-th, biggest first); all bits set for a chunk that is not known or whose regions are
   * not known (everything of it is drawn).
   */
  uint8_t reachedRegions(glm::ivec3 const &coord) const;

  /**
   * @brief Get how many layers of terrain the grid was configured for.
   * @return The layer count (0 before configure()).
   */
  int getLayers() const { return layers; }

  /**
   * @brief Get the width and height of the grid in cells (a power of two): a chunk's cell is its x and y wrapped by it, with a plane of that
   * many squared cells for each layer.
   * @return The dimension (0 before configure()).
   */
  int getDimension() const { return dimension; }

  /**
   * @brief Get the number of the last search: a cell was looked at by it if its stamp is this.
   * @return The number (zero before the first search).
   */
  uint32_t getStamp() const { return stamp; }

  /**
   * @brief Get how many cells the grid has.
   * @return The count (0 before configure()).
   */
  std::size_t getCellCount() const { return cells.size(); }

  /**
   * @brief Start or stop keeping a list of what changes in the grid, for the GPU's copy of it (see takeGpuUpdates()). Starting asks for
   * every cell to be sent once.
   * @param enabled True to keep the list.
   */
  void setGpuTracking(bool enabled);

  /**
   * @brief Take what has changed in the grid since the last call (nothing while tracking is off).
   * @param updates Where the changed cells are put (the list is replaced).
   * @return True if the grid was made again, or the list got too long to be worth sending: the GPU's copy has to be cleared first, and
   * `updates` then holds every cell that holds anything.
   */
  bool takeGpuUpdates(std::vector<GpuCellUpdate> &updates);

private:
  enum class Kind : uint8_t { Unknown, Open, Chunk };

  static constexpr uint32_t NO_REGIONS = UINT32_MAX;

  struct Cell {
    // The last search that looked at the cell; `entered` and `reached` are only meaningful when it is the current one.
    uint32_t stamp = 0;
    // Where the chunk's regions are in `pool`, or NO_REGIONS (open air, whose one region touches everything).
    uint32_t regions = NO_REGIONS;
    // The chunk the cell holds, as its low 16 bits (the grid is far narrower than that).
    int16_t x = 0;
    int16_t y = 0;
    Kind kind = Kind::Unknown;
    // Whether the search was in the chunk (START_BIT), went into it (ENTERED_BIT) or found it outside the view (OUTSIDE_BIT).
    uint8_t entered = 0;
    // The regions the search has reached, one bit each.
    uint8_t reached = 0;
    // How many regions the chunk has, and whether they are known (if not, there is one that touches everything).
    uint8_t count = 0;
    bool known = false;
  };

  // A region of a chunk that the search has to go on from.
  struct Step {
    int x;
    int y;
    int z;
    int region;
  };

  static constexpr uint8_t START_BIT = 0x01;
  static constexpr uint8_t ENTERED_BIT = 0x02;
  static constexpr uint8_t OUTSIDE_BIT = 0x04;

  int layers = 0;
  int dimension = 0;
  int mask = 0;
  std::vector<Cell> cells;
  // For the GPU's copy of the grid (see setGpuTracking()): what changed since it was last taken, and whether it has to be sent whole.
  bool gpuTracking = false;
  bool gpuResend = false;
  std::vector<GpuCellUpdate> gpuUpdates;
  // The cells the search being made has looked at (what each holds is final when it ends).
  std::vector<uint32_t> touched;
  void noteCell(std::size_t index);
  GpuCellUpdate describe(std::size_t index) const;
  // A chunk (or open air) is about to change in the cell: say what that does to the result of the last search (see search()). `seed` is true when the cell holds something
  // after it; `refinement` when it only goes from a chunk whose regions are not known to what they are, which can only take reach away.
  void noteChange(std::size_t index, bool seed, bool refinement);
  // The search from what is in `queue` (see search()); with `tracking`, the cells whose state changes are noted for the GPU's copy.
  void flood(glm::ivec3 const &start, Frustum const &frustum, bool tracking);
  // Go on from the chunks that came since the last search (`changedCells`), from the chunks next to them that it was in.
  void extend(glm::ivec3 const &start);
  // The regions of the chunks in the grid, and the places in it that are free.
  std::vector<ChunkRegions> pool;
  std::vector<uint32_t> freePool;
  uint32_t stamp = 0;
  std::vector<Step> queue;
  // What the last search was made for, to know when its result still holds (see search()).
  bool searchHolds = false;
  std::optional<Frustum> searchedFrustum;
  glm::ivec3 searchedEye{0};
  bool searchedAbove = false;
  float searchedMargin = 0.0f;
  // Set when something the last search went into changed (it has to be made again), and the cells that came since (a chunk next to them it was in may now go on).
  bool redoNeeded = false;
  std::vector<uint32_t> changedCells;
  static constexpr std::size_t MAX_CHANGED = 4096;
  // A chunk the search went into got its regions known since: what the search holds for it (and beyond it) is more than a search made now would find, drawn for nothing
  // until it is made again. That is done once the camera has stood within the search for `REFINE_REDO_AFTER` calls (so that the chunks of a world that is still streaming in,
  // which refine all the time, do not make it every frame), and only the one whole search settles it.
  bool refinedSince = false;
  uint32_t callsSinceWhole = 0;
  static constexpr uint32_t REFINE_REDO_AFTER = 24;
  SearchCounts searchCounts;

  // The cell a chunk coordinate maps to, whatever it holds (null outside the layers the grid has).
  Cell *slot(int x, int y, int z);
  // The cell if it holds this very chunk (null if it holds nothing, or another chunk that maps to the same cell).
  Cell const *find(int x, int y, int z) const;
  // The cell for a chunk, emptied first if it held another chunk; null outside the layers (the sky layer is only
  // allowed for open air).
  Cell *claim(glm::ivec3 const &coord, bool allowSky);
  // Empty a cell, giving back its regions.
  void release(Cell &cell);
  static bool holds(Cell const &cell, int x, int y) {
    return cell.kind != Kind::Unknown && cell.x == static_cast<int16_t>(x) && cell.y == static_cast<int16_t>(y);
  }
  // The tiles a region of the cell's chunk touches of one of its faces.
  uint64_t tiles(Cell const &cell, int region, int face) const {
    return cell.regions == NO_REGIONS || !cell.known ? ~uint64_t{0} : pool[cell.regions].faceTiles[static_cast<std::size_t>(region)][static_cast<std::size_t>(face)];
  }
};
