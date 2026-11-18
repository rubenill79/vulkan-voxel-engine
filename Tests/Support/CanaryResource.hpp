#pragma once

#include <algorithm>
#include <cstddef>
#include <memory_resource>
#include <new>
#include <vector>

namespace support {

/**
 * A memory resource whose blocks are filled with a canary byte when they are made, and kept (until the resource goes) so that a test can look at them afterwards.
 *
 * Behind a `memory::Arena` with `blockBytes = 1` and the poison off it shows a write past what the arena handed out: every request of the arena then gets a
 * block of its own, of the bytes asked for and, after them, the alignment asked for as slack that nobody was given, so a loop that runs one lane too far
 * writes into that slack and the canary there is changed. The test knows the sizes of the requests it expects (`bytes + alignment`), which tells the blocks apart.
 */
class CanaryResource final : public std::pmr::memory_resource {
public:
  static constexpr std::byte canary{0x5A};

  struct Block {
    std::byte *data;
    std::size_t size;
  };

  std::vector<Block> blocks;

  CanaryResource() = default;
  CanaryResource(CanaryResource const &) = delete;
  CanaryResource &operator=(CanaryResource const &) = delete;

  ~CanaryResource() override {
    for (Block const &block : blocks) {
      ::operator delete(block.data, std::align_val_t{64});
    }
  }

  /** Whether the last `count` bytes of `block` are all the canary. */
  static bool tailIntact(Block const &block, std::size_t count) {
    return count <= block.size && std::all_of(block.data + (block.size - count), block.data + block.size, [](std::byte value) { return value == canary; });
  }

protected:
  void *do_allocate(std::size_t bytes, std::size_t) override {
    auto *const data = static_cast<std::byte *>(::operator new(bytes, std::align_val_t{64}));
    std::fill_n(data, bytes, canary);
    blocks.push_back({data, bytes});
    return data;
  }
  void do_deallocate(void *, std::size_t, std::size_t) override {}
  bool do_is_equal(std::pmr::memory_resource const &other) const noexcept override { return this == &other; }
};

} // namespace support
