#pragma once

#include <cstddef>
#include <memory>
#include <memory_resource>
#include <span>
#include <string>
#include <string_view>

#include <doctest/doctest.h>
#include "Assets/Types.hpp"
#include "VFS/Source.hpp"
#include "VFS/Vfs.hpp"

namespace support {

/**
 * A virtual file system with one layer held in memory, called `base` and trusted: the files the asset tests put their
 * sources in. `set` changes a file and `files.rescan()` makes the change visible, the way an edit on disk would be.
 */
class MemoryFiles {
public:
  MemoryFiles() {
    auto const mounted = files.mount("base", source, vfs::Limits::trusted());
    CHECK(mounted.has_value());
  }

  MemoryFiles(MemoryFiles const &) = delete;
  MemoryFiles &operator=(MemoryFiles const &) = delete;

  void set(std::string path, std::string_view text) { source->setText(std::move(path), text); }
  bool remove(std::string_view path) { return source->remove(path); }

  vfs::Vfs files;
  std::shared_ptr<vfs::MemorySource> source = std::make_shared<vfs::MemorySource>();
};

/** Text as bytes held in memory from `memory`. */
inline assets::Bytes bytesOf(std::string_view text, std::pmr::memory_resource &memory = *std::pmr::get_default_resource()) {
  assets::Bytes bytes{std::pmr::polymorphic_allocator<std::byte>(&memory)};
  auto const view = std::as_bytes(std::span(text.data(), text.size()));
  bytes.assign(view.begin(), view.end());
  return bytes;
}

/** Bytes as text. */
inline std::string textOf(std::span<std::byte const> bytes) {
  return std::string(reinterpret_cast<char const *>(bytes.data()), bytes.size());
}

} // namespace support
