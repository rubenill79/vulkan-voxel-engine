#pragma once

#include <span>

#include "Engine/Chunk.hpp"
#include "Engine/Mesh.hpp"

/**
 * @brief Build a chunk's mesh, emitting a quad only for block faces next to air.
 *
 * Positions are in chunk-local block coordinates. Everything outside the chunk counts as air, so
 * faces on the chunk's border are always emitted.
 * @param chunk The chunk to mesh.
 * @param blockTypes How each BlockId looks, indexed by BlockId. Unknown ids are drawn magenta.
 * @return The mesh geometry; empty if the chunk has no visible faces.
 */
MeshData meshChunk(Chunk const &chunk, std::span<BlockType const> blockTypes);
