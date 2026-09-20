#pragma once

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
#include "Engine/Material.hpp"
#include "Engine/Mesh.hpp"
#include "Engine/Renderer.hpp"

/**
 * @brief The voxel terrain: a set of chunks, each with its own mesh.
 *
 * Chunks are plain data, not entities. The world hands the renderer one draw item per non-empty
 * chunk; a chunk at chunk coordinate c is drawn at c * CHUNK_SIZE.
 */
class World {
public:
  /**
   * @brief Create an empty world.
   * @param device The device chunk meshes are created on (must outlive the world).
   */
  explicit World(Device const &device) : device(device) {}

  /**
   * @brief Set how each BlockId looks. Set before adding chunks: chunks are meshed as they are added.
   * @param types The block types, indexed by BlockId.
   */
  void setBlockTypes(std::vector<BlockType> types) { blockTypes = std::move(types); }

  /**
   * @brief Set the material every chunk is drawn with (its texture is tiled once per block face).
   * @param newMaterial The material.
   */
  void setMaterial(std::shared_ptr<Material const> newMaterial) { material = std::move(newMaterial); }

  /**
   * @brief Add or replace a chunk, meshing it immediately.
   * @param coord The chunk coordinate.
   * @param chunk The chunk's blocks.
   */
  void setChunk(glm::ivec3 const &coord, Chunk chunk);

  /**
   * @brief Get a chunk.
   * @param coord The chunk coordinate.
   * @return The chunk, or nullptr if there is none there.
   */
  Chunk const *getChunk(glm::ivec3 const &coord) const;

  /**
   * @brief Append a draw item for every chunk that has something to draw.
   * @param drawList The list to append to.
   */
  void appendDrawItems(std::vector<DrawItem> &drawList) const;

private:
  struct ChunkEntry {
    Chunk chunk;
    // Null when the chunk has no visible faces.
    std::shared_ptr<Mesh const> mesh;
  };

  Device const &device;
  std::vector<BlockType> blockTypes;
  std::shared_ptr<Material const> material;
  std::unordered_map<glm::ivec3, ChunkEntry> chunks;
};
