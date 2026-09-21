#include "Engine/ChunkCodec.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

#include <zstd.h>

namespace {

// The ways a chunk's blocks can be stored, as written in the data. Don't renumber: saved games use them.
constexpr uint8_t ENCODING_RAW = 0;       // the blocks as they are
constexpr uint8_t ENCODING_RUNS = 1;      // runs of one block: a 16-bit length and the block
constexpr uint8_t ENCODING_ZSTD_RAW = 2;  // the raw blocks, compressed with zstd
constexpr uint8_t ENCODING_ZSTD_RUNS = 3; // the runs, compressed with zstd

// A higher level compresses a little better and a lot slower; chunks are tiny, so a middling one.
constexpr int ZSTD_LEVEL = 5;

// If the runs come to less than this, they are already about as small as anything, so zstd isn't tried.
constexpr std::size_t RUNS_GOOD_ENOUGH = 32;

std::vector<uint8_t> encodeRuns(std::span<BlockId const> blocks) {
  std::vector<uint8_t> runs;
  std::size_t i = 0;
  while (i < blocks.size()) {
    std::size_t length = 1;
    while (i + length < blocks.size() && blocks[i + length] == blocks[i] && length < 0xFFFF) {
      ++length;
    }
    runs.push_back(static_cast<uint8_t>(length));
    runs.push_back(static_cast<uint8_t>(length >> 8));
    runs.push_back(blocks[i]);
    i += length;
  }
  return runs;
}

// Expand runs into exactly CHUNK_VOLUME blocks.
void decodeRuns(std::span<uint8_t const> runs, std::span<BlockId> blocks) {
  if (runs.size() % 3 != 0) {
    throw std::runtime_error("a saved chunk is damaged!");
  }
  std::size_t position = 0;
  for (std::size_t i = 0; i < runs.size(); i += 3) {
    std::size_t length = std::size_t{runs[i]} | (std::size_t{runs[i + 1]} << 8);
    if (position + length > blocks.size()) {
      throw std::runtime_error("a saved chunk is damaged!");
    }
    std::fill_n(blocks.begin() + static_cast<std::ptrdiff_t>(position), length, runs[i + 2]);
    position += length;
  }
  if (position != blocks.size()) {
    throw std::runtime_error("a saved chunk is damaged!");
  }
}

std::vector<uint8_t> compress(std::span<uint8_t const> data) {
  std::vector<uint8_t> compressed(ZSTD_compressBound(data.size()));
  std::size_t size = ZSTD_compress(compressed.data(), compressed.size(), data.data(), data.size(), ZSTD_LEVEL);
  if (ZSTD_isError(size)) {
    throw std::runtime_error(std::string("compressing a chunk failed: ") + ZSTD_getErrorName(size));
  }
  compressed.resize(size);
  return compressed;
}

// Decompress into `output`, returning how many bytes came out (at most output.size()).
std::size_t decompress(std::span<uint8_t const> data, std::span<uint8_t> output) {
  std::size_t size = ZSTD_decompress(output.data(), output.size(), data.data(), data.size());
  if (ZSTD_isError(size)) {
    throw std::runtime_error("a saved chunk is damaged!");
  }
  return size;
}

} // namespace

void writeChunkBlocks(BinaryWriter &out, Chunk const &chunk) {
  std::span<BlockId const> blocks = chunk.getBlocks();
  std::span<uint8_t const> raw(reinterpret_cast<uint8_t const *>(blocks.data()), blocks.size());

  // Keep the smallest encoding found.
  uint8_t bestEncoding = ENCODING_RAW;
  std::vector<uint8_t> best(raw.begin(), raw.end());
  auto consider = [&](uint8_t encoding, std::vector<uint8_t> candidate) {
    if (candidate.size() < best.size()) {
      bestEncoding = encoding;
      best = std::move(candidate);
    }
  };

  std::vector<uint8_t> runs = encodeRuns(blocks);
  consider(ENCODING_RUNS, runs);
  if (best.size() > RUNS_GOOD_ENOUGH) {
    consider(ENCODING_ZSTD_RAW, compress(raw));
    consider(ENCODING_ZSTD_RUNS, compress(runs));
  }

  out.writeU8(bestEncoding);
  out.writeU32(static_cast<uint32_t>(best.size()));
  out.writeBytes(best);
}

Chunk readChunkBlocks(BinaryReader &in) {
  uint8_t encoding = in.readU8();
  uint32_t size = in.readU32();
  std::span<uint8_t const> data = in.readBytes(size);

  std::array<BlockId, CHUNK_VOLUME> blocks;
  std::span<uint8_t> blockBytes(reinterpret_cast<uint8_t *>(blocks.data()), blocks.size());
  switch (encoding) {
  case ENCODING_RAW:
    if (data.size() != blocks.size()) {
      throw std::runtime_error("a saved chunk has the wrong size!");
    }
    std::copy(data.begin(), data.end(), blockBytes.begin());
    break;
  case ENCODING_RUNS:
    decodeRuns(data, blocks);
    break;
  case ENCODING_ZSTD_RAW:
    if (decompress(data, blockBytes) != blocks.size()) {
      throw std::runtime_error("a saved chunk has the wrong size!");
    }
    break;
  case ENCODING_ZSTD_RUNS: {
    // The runs are only ever chosen when they are smaller than the raw blocks, so they fit in that much.
    std::array<uint8_t, CHUNK_VOLUME> runs;
    std::size_t runsSize = decompress(data, runs);
    decodeRuns(std::span<uint8_t const>(runs.data(), runsSize), blocks);
    break;
  }
  default:
    throw std::runtime_error("a saved chunk uses an unknown encoding!");
  }

  Chunk chunk;
  chunk.setBlocks(blocks);
  return chunk;
}
