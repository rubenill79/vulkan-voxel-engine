#pragma once

#include <cstddef>
#include <deque>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/Device.hpp"
#include "Engine/Frustum.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/Renderer.hpp"

/**
 * @brief The voxel terrain: a set of chunks, each with its own mesh.
 *
 * Chunks are plain data, not entities. The world hands the renderer one draw item per non-empty
 * chunk; a chunk at chunk coordinate c is drawn at c * CHUNK_SIZE. A chunk's mesh depends on its
 * neighbours (faces between two solid chunks are hidden), so adding or replacing a chunk only marks it
 * and its neighbours dirty; update() rebuilds the dirty meshes, a few per call.
 */
class World {
public:
  /**
   * @brief Create an empty world.
   * @param device The device chunk meshes are created on (must outlive the world).
   */
  explicit World(Device const &device) : device(device) {}

  /**
   * @brief Set how each BlockId looks. Set before update() first meshes any chunk.
   * @param types The block types, indexed by BlockId.
   */
  void setBlockTypes(std::vector<BlockType> types) { blockTypes = std::move(types); }

  /**
   * @brief Set the material every chunk is drawn with. Its texture is an array with one layer per block
   * tile (BlockType::topTile and friends index it), shown once per block face.
   * @param newMaterial The material.
   */
  void setMaterial(std::shared_ptr<Material const> newMaterial) { material = std::move(newMaterial); }

  /**
   * @brief Add or replace a chunk. Its mesh, and its neighbours' meshes, are rebuilt by update(); a
   * replaced chunk keeps drawing its old mesh until then.
   * @param coord The chunk coordinate.
   * @param chunk The chunk's blocks.
   */
  void setChunk(glm::ivec3 const &coord, Chunk chunk);

  /**
   * @brief Rebuild the meshes of chunks that were added or changed, oldest first.
   * @param maxChunksToMesh The most chunks to rebuild in this call, so that adding many chunks at once
   * spreads the meshing and GPU upload over several frames instead of stalling one.
   */
  void update(std::size_t maxChunksToMesh);

  /**
   * @brief Get a chunk.
   * @param coord The chunk coordinate.
   * @return The chunk, or nullptr if there is none there.
   */
  Chunk const *getChunk(glm::ivec3 const &coord) const;

  /**
   * @brief Get how many chunks the world holds.
   * @return The chunk count.
   */
  std::size_t getChunkCount() const { return chunks.size(); }

  /**
   * @brief Append a draw item for every chunk that has something to draw and could be on screen.
   * @param drawList The list to append to.
   * @param frustum What the camera sees; chunks entirely outside it are skipped. Null skips nothing.
   * @return How many chunks were appended.
   */
  std::size_t appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *frustum) const;

private:
  struct ChunkEntry {
    Chunk chunk;
    // Null when the chunk has no visible faces (or hasn't been meshed yet).
    std::shared_ptr<Mesh const> mesh;
    // True while the chunk is waiting in dirtyQueue for its mesh to be rebuilt.
    bool dirty = false;
  };

  Device const &device;
  std::vector<BlockType> blockTypes;
  std::shared_ptr<Material const> material;
  std::unordered_map<glm::ivec3, ChunkEntry> chunks;
  std::deque<glm::ivec3> dirtyQueue;

  void markDirty(glm::ivec3 const &coord);
  void rebuildMesh(glm::ivec3 const &coord, ChunkEntry &entry);
};
