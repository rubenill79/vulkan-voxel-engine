#pragma once

#include <cstddef>
#include <deque>
#include <limits>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/hash.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/ChunkMesher.hpp"
#include "Engine/Frustum.hpp"
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/MeshPool.hpp"
#include "Engine/Ray.hpp"
#include "Engine/Renderer.hpp"

/**
 * @brief How much the world holds, for the debug overlay and for finding the engine's limits.
 */
struct WorldStats {
  /** @brief Chunks in the world. */
  std::size_t chunks = 0;
  /** @brief Chunks that have a mesh on the GPU (the rest are empty, hidden or not meshed yet). */
  std::size_t meshedChunks = 0;
  /** @brief Chunks waiting to have their mesh (re)built. */
  std::size_t pendingChunks = 0;
  /** @brief Vertices in all the chunk meshes. */
  std::size_t vertices = 0;
  /** @brief Indices in all the chunk meshes (three per triangle). */
  std::size_t indices = 0;
  /** @brief Bytes of vertex and index data the chunk meshes hold on the GPU. */
  std::size_t meshBytes = 0;
};

/**
 * @brief How many chunks World::appendDrawItems() put in a draw list.
 */
struct ChunkDrawCounts {
  /** @brief Chunks the camera can see. */
  std::size_t seen = 0;
  /** @brief Chunks that are drawn into the sun's shadow map (they may cast a shadow into view). */
  std::size_t shadowCasters = 0;
};

/**
 * @brief Where a ray hit the world, as found by World::raycast().
 */
struct BlockHit {
  /** @brief The block that was hit, in world coordinates. */
  glm::ivec3 block;
  /**
   * @brief The face that was hit, as the direction it points away from the block. The empty cell in front
   * of the face, where a block could be placed against it, is block + normal. All zero if the ray
   * started inside the block.
   */
  glm::ivec3 normal;
  /** @brief What kind of block it is. */
  BlockId id;
  /** @brief How far along the ray the face was hit. */
  float distance;
};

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
   * @param meshPool The pool chunk meshes are created in (must outlive the world).
   */
  explicit World(MeshPool &meshPool) : meshPool(meshPool) {}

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
   * @brief Get a block.
   * @param position The block position in world coordinates.
   * @return The block, or BLOCK_AIR if there is no chunk there.
   */
  BlockId getBlock(glm::ivec3 const &position) const;

  /**
   * @brief Change a block, creating its chunk if there is none. The changed chunk (and any neighbour whose
   * border faces it touches) is re-meshed by the next update(), ahead of chunks that are merely waiting
   * to be meshed for the first time.
   * @param position The block position in world coordinates.
   * @param id The new block; BLOCK_AIR removes it.
   * @return True if the block changed, false if it already was that block.
   */
  bool setBlock(glm::ivec3 const &position, BlockId id);

  /**
   * @brief Find the first solid block along a ray.
   * @param ray Where to look from and in which direction.
   * @param maxDistance How far along the ray to look.
   * @param hitFluids Whether fluid blocks (water) count. Left out they are like air: the ray passes through
   * them and hits what is under the water.
   * @return What the ray hit, or nothing if it reached maxDistance first.
   */
  std::optional<BlockHit> raycast(Ray const &ray, float maxDistance, bool hitFluids = false) const;

  /**
   * @brief Get how a kind of block is defined.
   * @param id The block.
   * @return Its entry in the block type table, or nullptr for BLOCK_AIR and ids that have none.
   */
  BlockType const *getBlockType(BlockId id) const {
    return id != BLOCK_AIR && id < blockTypes.size() ? &blockTypes[id] : nullptr;
  }

  /**
   * @brief Check whether a kind of block is a fluid (see BlockType::fluid).
   * @param id The block.
   * @return True for fluids; false for air, solids and unknown ids.
   */
  bool isFluid(BlockId id) const {
    BlockType const *type = getBlockType(id);
    return type && type->fluid;
  }

  /**
   * @brief Check whether a chunk is waiting to have its mesh (re)built.
   * @param coord The chunk coordinate.
   * @return True if the chunk exists and its mesh is out of date.
   */
  bool isPending(glm::ivec3 const &coord) const {
    auto it = chunks.find(coord);
    return it != chunks.end() && it->second.dirty;
  }

  /**
   * @brief Get how many chunks the world holds.
   * @return The chunk count.
   */
  std::size_t getChunkCount() const { return chunks.size(); }

  /**
   * @brief Get what the world holds; cheap, the totals are kept up to date as meshes are rebuilt.
   * @return The stats.
   */
  WorldStats getStats() const;

  /**
   * @brief Append a draw item for every chunk that has something to draw and could be on screen, or could cast
   * a shadow onto what is.
   * @param drawList The list to append to.
   * @param cameraFrustum What the camera sees; chunks entirely outside it are not drawn in the main pass. Null
   * draws them all.
   * @param sunFrustum What the sun's shadow map covers; chunks inside it are drawn into the shadow map. Null
   * draws none (no shadows).
   * @return How many chunks are in each pass.
   */
  ChunkDrawCounts appendDrawItems(std::vector<DrawItem> &drawList, Frustum const *cameraFrustum,
                                  Frustum const *sunFrustum) const;

  /**
   * @brief Get the box around all the chunks.
   * @return The box's minimum and maximum corner in world coordinates, or nothing if there are no chunks.
   */
  std::optional<std::pair<glm::vec3, glm::vec3>> getBounds() const;

private:
  static constexpr uint32_t NO_RENDERABLE = UINT32_MAX;

  struct ChunkEntry {
    Chunk chunk;
    // Where the chunk's mesh is in `renderables`, or NO_RENDERABLE if it has none (no visible faces, or
    // not meshed yet).
    uint32_t renderable = NO_RENDERABLE;
    // True while the chunk is waiting in dirtyQueue for its mesh to be rebuilt.
    bool dirty = false;
  };

  // What drawing a chunk needs. These are kept in one contiguous array, apart from the chunks' 4 KB of
  // voxel data, so that walking every drawable chunk each frame streams through a small block of memory.
  struct Renderable {
    glm::ivec3 coord;
    glm::vec3 origin;
    // The faces of opaque blocks and of translucent blocks; either can be null, but not both.
    std::shared_ptr<Mesh const> mesh;
    std::shared_ptr<Mesh const> translucentMesh;
  };

  MeshPool &meshPool;
  std::vector<BlockType> blockTypes;
  std::shared_ptr<Material const> material;
  std::unordered_map<glm::ivec3, ChunkEntry> chunks;
  std::vector<Renderable> renderables;
  // Chunks to re-mesh: edits go through urgentQueue, which update() empties first. A chunk can be in both;
  // the dirty flag makes sure it is only meshed once.
  std::deque<glm::ivec3> dirtyQueue;
  std::deque<glm::ivec3> urgentQueue;
  std::size_t pendingCount = 0;
  // The lowest and highest chunk coordinate on each axis (only meaningful while there are chunks).
  glm::ivec3 minChunk{std::numeric_limits<int>::max()};
  glm::ivec3 maxChunk{std::numeric_limits<int>::min()};
  // Running totals over all chunk meshes, for getStats().
  std::size_t meshVertices = 0;
  std::size_t meshIndices = 0;

  void markDirty(glm::ivec3 const &coord, bool urgent = false);
  void addToBounds(glm::ivec3 const &coord);
  void rebuildMesh(glm::ivec3 const &coord, ChunkEntry &entry);
  void setMeshes(glm::ivec3 const &coord, ChunkEntry &entry, std::shared_ptr<Mesh const> opaque,
                 std::shared_ptr<Mesh const> translucent);
};
