#include "Memory/Arena.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <limits>
#include <new>

#include "Assert/Assert.hpp"

// Under AddressSanitizer the arena tells it which bytes are in use, so that a pointer used after the rewind, or a write past
// the end of what was allocated, is reported. Compiled in only there; it has been compiled for that case and never run (the
// sanitizer's runtime is not available here: the Linux CI job is the one that runs it).
#if defined(__SANITIZE_ADDRESS__)
#define ENGINE_ARENA_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ENGINE_ARENA_ASAN 1
#endif
#endif

#if defined(ENGINE_ARENA_ASAN)
#include <sanitizer/asan_interface.h>
#define ENGINE_ARENA_POISON(pointer, bytes) ASAN_POISON_MEMORY_REGION(pointer, bytes)
#define ENGINE_ARENA_UNPOISON(pointer, bytes) ASAN_UNPOISON_MEMORY_REGION(pointer, bytes)
#else
#define ENGINE_ARENA_POISON(pointer, bytes) static_cast<void>(sizeof((pointer)) + sizeof((bytes)))
#define ENGINE_ARENA_UNPOISON(pointer, bytes) static_cast<void>(sizeof((pointer)) + sizeof((bytes)))
#endif

namespace memory {

namespace {

/**
 * Where `bytes` at `alignment` would go in `data[start, size)`: the pointer, or null if there is no room. `endOffset` is
 * where the cursor would be after it. The alignment is that of the address, not of the offset: a block's own alignment
 * may be less than the request's.
 */
std::byte *fit(std::byte *data, std::size_t size, std::size_t start, std::size_t bytes, std::size_t alignment,
               std::size_t &endOffset) noexcept {
  std::uintptr_t const unaligned = reinterpret_cast<std::uintptr_t>(data) + start;
  std::uintptr_t const aligned = (unaligned + alignment - 1) & ~(static_cast<std::uintptr_t>(alignment) - 1);
  std::size_t const padding = static_cast<std::size_t>(aligned - unaligned);
  if (padding > size - start || bytes > size - start - padding) {
    return nullptr;
  }
  endOffset = start + padding + bytes;
  return data + start + padding;
}

} // namespace

Arena::Arena(ArenaOptions const &options)
    : options_(options), upstream_(options.upstream != nullptr ? options.upstream : std::pmr::new_delete_resource()) {}

Arena::~Arena() { release(); }

void *Arena::do_allocate(std::size_t bytes, std::size_t alignment) {
  ENGINE_ASSERT(std::has_single_bit(alignment), "an alignment is a power of two");
  if (!std::has_single_bit(alignment)) {
    throw std::bad_alloc();
  }
  std::size_t end = 0;
  // The block being filled first, then the ones after it (kept from an earlier round, or skipped for being too small).
  for (std::size_t i = current_; i < blocks_.size(); ++i) {
    Block const &block = blocks_[i];
    if (std::byte *const pointer = fit(block.data, block.size, i == current_ ? offset_ : 0, bytes, alignment, end)) {
      current_ = i;
      offset_ = end;
      ENGINE_ARENA_UNPOISON(pointer, bytes);
      return pointer;
    }
  }
  if (bytes > std::numeric_limits<std::size_t>::max() - alignment) {
    throw std::bad_alloc();
  }
  std::size_t const size = std::max(options_.blockBytes, bytes + alignment);
  blocks_.reserve(blocks_.size() + 1); // so that nothing can throw after the block has been taken
  std::byte *const data = static_cast<std::byte *>(upstream_->allocate(size, blockAlignment));
  blocks_.push_back({data, size});
  ENGINE_ARENA_POISON(data, size);
  std::byte *const pointer = fit(data, size, 0, bytes, alignment, end);
  ENGINE_ASSERT(pointer != nullptr, "a new block of bytes + alignment holds the request");
  current_ = blocks_.size() - 1;
  offset_ = end;
  ENGINE_ARENA_UNPOISON(pointer, bytes);
  return pointer;
}

void Arena::do_deallocate(void *, std::size_t, std::size_t) {}

bool Arena::do_is_equal(std::pmr::memory_resource const &other) const noexcept { return this == &other; }

void Arena::rewind(Marker marker) noexcept {
  bool const valid = blocks_.empty() ? marker == Marker{}
                                     : marker.block < current_ || (marker.block == current_ && marker.offset <= offset_);
  if (!valid) {
    ENGINE_ASSERT(false, "a marker to rewind to must not be ahead of the cursor");
    return;
  }
  if (blocks_.empty()) {
    return;
  }
  for (std::size_t i = marker.block; i <= current_; ++i) {
    std::size_t const from = i == marker.block ? marker.offset : 0;
    std::size_t const to = i == current_ ? offset_ : blocks_[i].size;
    // The slack of a block the cursor moved past was never handed out, so it is poisoned already: make it writable for the
    // fill, and poison the whole range again.
    ENGINE_ARENA_UNPOISON(blocks_[i].data + from, to - from);
    if (options_.poisonFreed && to > from) {
      std::memset(blocks_[i].data + from, poisonByte, to - from);
    }
    ENGINE_ARENA_POISON(blocks_[i].data + from, to - from);
  }
  current_ = marker.block;
  offset_ = marker.offset;
}

void Arena::release() noexcept {
  for (Block const &block : blocks_) {
    ENGINE_ARENA_UNPOISON(block.data, block.size); // the upstream's own bookkeeping is not ours to poison
    upstream_->deallocate(block.data, block.size, blockAlignment);
  }
  blocks_.clear();
  current_ = 0;
  offset_ = 0;
}

std::size_t Arena::usedBytes() const noexcept {
  if (blocks_.empty()) {
    return 0;
  }
  std::size_t used = offset_;
  for (std::size_t i = 0; i < current_; ++i) {
    used += blocks_[i].size;
  }
  return used;
}

std::size_t Arena::reservedBytes() const noexcept {
  std::size_t reserved = 0;
  for (Block const &block : blocks_) {
    reserved += block.size;
  }
  return reserved;
}

Arena &threadScratch() {
  thread_local Arena scratch;
  return scratch;
}

} // namespace memory
