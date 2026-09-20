#pragma once

#include <filesystem>

#include "Engine/Mesh.hpp"

/**
 * @brief Load a Wavefront OBJ model into CPU-side mesh geometry, deduplicating identical vertices.
 * @param file Path to the .obj file.
 * @return The mesh geometry.
 */
MeshData loadObj(std::filesystem::path const &file);
