#pragma once

#include "Engine/BinaryIO.hpp"
#include "Engine/Chunk.hpp"

/**
 * @brief Write a chunk's blocks in whichever of several encodings comes out smallest.
 *
 * The encodings are the raw blocks, runs of one block (cheap for uniform chunks, like solid stone), and each
 * of those two compressed with zstd (much better for a chunk with a terrain surface in it). What is written
 * is the encoding, the size, and the bytes; readChunkBlocks() reads all of them, so old data stays readable
 * however the encoders change.
 * @param out Where to write.
 * @param chunk The chunk.
 */
void writeChunkBlocks(BinaryWriter &out, Chunk const &chunk);

/**
 * @brief Read a chunk written by writeChunkBlocks(). Everything is checked, so damaged data is reported
 * instead of read.
 * @param in The data.
 * @return The chunk.
 * @throws std::runtime_error If the data is damaged.
 */
Chunk readChunkBlocks(BinaryReader &in);
