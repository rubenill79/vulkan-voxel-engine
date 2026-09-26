#pragma once

#include <cstddef>
#include <cstdint>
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
   * @return False if the search could not be made because the chunk (or, above the terrain, the sky over it) is not
   * known, since its column is not loaded; nothing should be skipped then.
   */
  bool search(glm::ivec3 const &eye, Frustum const &frustum);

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
  // The regions of the chunks in the grid, and the places in it that are free.
  std::vector<ChunkRegions> pool;
  std::vector<uint32_t> freePool;
  uint32_t stamp = 0;
  std::vector<Step> queue;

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
