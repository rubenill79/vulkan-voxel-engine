#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <glm/glm.hpp>

#include "Engine/ChunkConnectivity.hpp"
#include "Engine/Frustum.hpp"

/**
 * @brief Works out which chunks a viewer could see into, by searching outwards from the chunk the viewer is in through
 * the chunks' see-through blocks. A chunk closed off from the open air (a cave with no way in) is never reached, so
 * its faces need not be drawn.
 *
 * This is the "cave culling" search: each chunk knows which of its faces can be seen through to which others (see
 * ChunkMeshes::connectivity), and a chunk is reached by entering a reached chunk's neighbour through a face that the
 * chunk is see-through to. It is conservative: it may reach chunks that are really hidden, but never skips one that
 * is in view (chunks whose state is not known yet count as see-through).
 *
 * The chunks live in a small dense grid that wraps around (a torus) so that looking one up is an array access rather
 * than a hash lookup; the search visits thousands of them a frame. The grid covers the chunks around the viewer that
 * can be loaded, and every cell remembers which chunk it holds, so chunks that share a cell can't be mixed up.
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
   * @brief Record a chunk that exists, and how its faces are connected. Ignored outside the terrain's layers.
   * @param coord The chunk coordinate.
   * @param connectivity See ChunkMeshes::connectivity; ALL_FACES_CONNECTED for a chunk that is not meshed yet.
   */
  void setChunk(glm::ivec3 const &coord, uint16_t connectivity);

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
   * @brief Search outwards from the viewer's chunk, marking the chunks that can be seen into (see isVisible()). A viewer
   * above the terrain starts from every sky chunk in view instead, since its own chunk is not in the grid.
   * @param eye The chunk the viewer is in.
   * @param frustum What the viewer sees; a chunk outside it is not searched through.
   * @return False if the search could not be made because the chunk (or, above the terrain, the sky over it) is not
   * known, since its column is not loaded; nothing should be skipped then.
   */
  bool search(glm::ivec3 const &eye, Frustum const &frustum);

  /**
   * @brief Check whether the last search() reached a chunk.
   * @param coord The chunk coordinate.
   * @return False only if the chunk is known and the search did not reach it; true for chunks that are not known.
   */
  bool isVisible(glm::ivec3 const &coord) const;

  /**
   * @brief Get how many layers of terrain the grid was configured for.
   * @return The layer count (0 before configure()).
   */
  int getLayers() const { return layers; }

private:
  enum class Kind : uint8_t { Unknown, Open, Chunk };

  struct Cell {
    // The last search that looked at the cell; `entered` is only meaningful when it is the current one.
    uint32_t stamp = 0;
    // The chunk the cell holds, as its low 16 bits (the grid is far narrower than that).
    int16_t x = 0;
    int16_t y = 0;
    uint16_t connectivity = 0;
    Kind kind = Kind::Unknown;
    // Which faces the search has entered the chunk by (the low six bits), plus START_BIT and OUTSIDE_BIT.
    uint8_t entered = 0;
  };

  // A chunk and the face the search entered it by (-1 for the start).
  struct Step {
    int x;
    int y;
    int z;
    int face;
  };

  static constexpr uint8_t ENTRY_BITS = 0x3F;
  static constexpr uint8_t START_BIT = 0x40;
  static constexpr uint8_t OUTSIDE_BIT = 0x80;

  int layers = 0;
  int dimension = 0;
  int mask = 0;
  std::vector<Cell> cells;
  uint32_t stamp = 0;
  std::vector<Step> queue;

  // The cell a chunk coordinate maps to, whatever it holds (null outside the layers the grid has).
  Cell *slot(int x, int y, int z);
  // The cell if it holds this very chunk (null if it holds nothing, or another chunk that maps to the same cell).
  Cell const *find(int x, int y, int z) const;
  // The cell for a chunk, emptied first if it held another chunk; null outside the layers (the sky layer is only
  // allowed for open air).
  Cell *claim(glm::ivec3 const &coord, bool allowSky);
  static bool holds(Cell const &cell, int x, int y) {
    return cell.kind != Kind::Unknown && cell.x == static_cast<int16_t>(x) && cell.y == static_cast<int16_t>(y);
  }
};
