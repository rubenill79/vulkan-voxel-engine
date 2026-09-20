#pragma once

#include <array>
#include <span>
#include <glm/glm.hpp>

#include "Engine/Chunk.hpp"
#include "Engine/Mesh.hpp"

/**
 * @brief The chunk-coordinate offsets of the six chunks touching a chunk's faces, in the order +X, -X,
 * +Y, -Y, +Z, -Z. Also the index order of ChunkNeighbours.
 */
inline const std::array<glm::ivec3, 6> CHUNK_NEIGHBOUR_OFFSETS = {
    {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}}};

/**
 * @brief The six chunks touching a chunk's faces, indexed like CHUNK_NEIGHBOUR_OFFSETS; null where
 * there is no chunk.
 */
using ChunkNeighbours = std::array<Chunk const *, 6>;

/**
 * @brief Build a chunk's mesh, emitting a quad only for block faces next to air.
 *
 * Positions are in chunk-local block coordinates. A face on the chunk's border is hidden by a solid
 * block in the neighbouring chunk; a missing neighbour counts as air, so that face is emitted.
 * @param chunk The chunk to mesh.
 * @param blockTypes How each BlockId looks, indexed by BlockId. Unknown ids are drawn magenta.
 * @param neighbours The chunks touching this chunk's faces, if loaded.
 * @return The mesh geometry; empty if the chunk has no visible faces.
 */
MeshData meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes, ChunkNeighbours const &neighbours = {});
