#include "VFS/Source.hpp"

#include <cstdint>
#include <format>
#include <fstream>
#include <new>
#include <utility>

#include "Platform/FileSystem.hpp"
#include "VFS/Path.hpp"

namespace vfs {

namespace fs = std::filesystem;

namespace {

std::string toUtf8(fs::path const &path) {
  std::u8string const text = path.u8string();
  return std::string(reinterpret_cast<char const *>(text.data()), text.size());
}

fs::path fromUtf8(std::string_view text) {
  return fs::path(std::u8string(reinterpret_cast<char8_t const *>(text.data()), text.size()));
}

Error tooManyEntries(fs::path const &root, Limits const &limits) {
  return Error{ErrorCode::LimitExceeded,
               std::format("the folder '{}' has more than the {} entries a layer may have", toUtf8(root),
                           limits.maxEntries)};
}

class DirectorySource final : public Source {
public:
  explicit DirectorySource(fs::path folder) : root(std::move(folder)) {
    // A relative folder means the one it was when the source was made, not wherever the program has moved to since.
    std::error_code error;
    if (fs::path const absolute = fs::absolute(root, error); !error) {
      root = absolute;
    }
  }

  std::expected<Scan, Error> scan(Limits const &limits) const override {
    std::error_code error;
    fs::file_status const status = fs::status(root, error);
    if (error || !fs::exists(status)) {
      return std::unexpected(Error{ErrorCode::NotFound, std::format("the folder '{}' does not exist", toUtf8(root))});
    }
    if (!fs::is_directory(status)) {
      return std::unexpected(Error{ErrorCode::Io, std::format("'{}' is not a folder", toUtf8(root))});
    }

    // A directory waiting to be listed, and how many names its own path has (the root has none).
    struct Pending {
      std::string path;
      std::size_t depth = 0;
    };

    Scan result;
    std::size_t entries = 0;
    std::vector<Pending> pending{Pending{}};
    while (!pending.empty()) {
      Pending const directory = std::move(pending.back());
      pending.pop_back();

      // Ask for one entry more than the layer has left to spend, which is enough to know it is over, and no more.
      std::size_t const room = limits.maxEntries - entries;
      auto listing = platform::listDirectory(directory.path.empty() ? root : root / fromUtf8(directory.path), room);
      if (!listing) {
        if (directory.path.empty()) {
          return std::unexpected(Error{ErrorCode::Io, listing.error()});
        }
        result.skipped.push_back({directory.path, SkipReason::Unreadable});
        continue;
      }
      if (listing->size() > room) {
        return std::unexpected(tooManyEntries(root, limits));
      }
      entries += listing->size();

      for (platform::DirectoryEntry &entry : *listing) {
        std::string path = directory.path.empty() ? entry.name : directory.path + '/' + entry.name;
        if (!entry.validName || !nameProblem(entry.name).empty()) {
          result.skipped.push_back({std::move(path), SkipReason::InvalidPath});
          continue;
        }
        switch (entry.kind) {
        case platform::EntryKind::File:
          if (directory.depth + 1 > limits.maxDepth) {
            result.skipped.push_back({std::move(path), SkipReason::TooDeep});
          } else {
            result.files.push_back({std::move(path), FileInfo{entry.size, entry.modified}});
          }
          break;
        case platform::EntryKind::Directory:
          // A directory this deep could only hold files that are too deep: do not even list it.
          if (directory.depth + 2 > limits.maxDepth) {
            result.skipped.push_back({std::move(path), SkipReason::TooDeep});
          } else {
            pending.push_back({std::move(path), directory.depth + 1});
          }
          break;
        case platform::EntryKind::Link:
          result.skipped.push_back({std::move(path), SkipReason::Link});
          break;
        case platform::EntryKind::Other:
          result.skipped.push_back({std::move(path), SkipReason::Unreadable});
          break;
        }
      }
    }
    return result;
  }

  using Source::read;

  std::expected<std::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize) const override {
    return readFile<std::vector<std::byte>>(path, maxSize, [](std::size_t size) { return std::vector<std::byte>(size); });
  }

  std::expected<std::pmr::vector<std::byte>, Error> read(std::string_view path, std::uint64_t maxSize,
                                                         std::pmr::memory_resource &memory) const override {
    return readFile<std::pmr::vector<std::byte>>(path, maxSize, [&memory](std::size_t size) {
      return std::pmr::vector<std::byte>(size, std::pmr::polymorphic_allocator<std::byte>(&memory));
    });
  }

private:
  // One reading for both kinds of vector: `make(size)` makes the zeroed buffer, and a `std::bad_alloc` out of it (a memory
  // category at its limit, or a machine without the memory) is the same refusal.
  template <typename Bytes, typename Make>
  std::expected<Bytes, Error> readFile(std::string_view path, std::uint64_t maxSize, Make make) const {
    // Never reached with a path the virtual file system has not checked, but a source is a public interface.
    if (std::string_view const problem = pathProblem(path); !problem.empty()) {
      return std::unexpected(Error{ErrorCode::InvalidPath, std::format("'{}': {}", path, problem)});
    }

    fs::path const file = root / fromUtf8(path);
    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
      std::error_code error;
      bool const missing = !fs::exists(file, error) && !error;
      return std::unexpected(Error{missing ? ErrorCode::NotFound : ErrorCode::Io,
                                   std::format("cannot open '{}' in '{}'", path, toUtf8(root))});
    }

    stream.seekg(0, std::ios::end);
    std::streamoff const size = stream.tellg();
    if (size < 0) {
      return std::unexpected(Error{ErrorCode::Io, std::format("cannot read '{}' in '{}'", path, toUtf8(root))});
    }
    stream.seekg(0, std::ios::beg);

    // The file may be much bigger than it was at the scan. Refuse it before setting memory aside for it.
    if (static_cast<std::uint64_t>(size) > maxSize) {
      return std::unexpected(Error{ErrorCode::LimitExceeded,
                                   std::format("'{}' in '{}' has {} bytes, more than the {} allowed", path,
                                               toUtf8(root), size, maxSize)});
    }

    try {
      Bytes bytes = make(static_cast<std::size_t>(size));
      if (size > 0 && !stream.read(reinterpret_cast<char *>(bytes.data()), size)) {
        return std::unexpected(Error{ErrorCode::Io, std::format("cannot read '{}' in '{}'", path, toUtf8(root))});
      }
      return bytes;
    } catch (std::bad_alloc const &) {
      // A trusted layer has no limit, so the file can still be more than this machine can hold.
      return std::unexpected(
          Error{ErrorCode::LimitExceeded,
                std::format("not enough memory to read '{}' in '{}' ({} bytes)", path, toUtf8(root), size)});
    }
  }

  fs::path root;
};

} // namespace

std::expected<std::pmr::vector<std::byte>, Error> Source::read(std::string_view path, std::uint64_t maxSize,
                                                               std::pmr::memory_resource &memory) const {
  std::expected<std::vector<std::byte>, Error> plain = read(path, maxSize);
  if (!plain) {
    return std::unexpected(std::move(plain.error()));
  }
  try {
    return std::pmr::vector<std::byte>(plain->begin(), plain->end(), std::pmr::polymorphic_allocator<std::byte>(&memory));
  } catch (std::bad_alloc const &) {
    return std::unexpected(Error{ErrorCode::LimitExceeded,
                                 std::format("not enough memory to hold '{}' ({} bytes)", path, plain->size())});
  }
}

std::shared_ptr<Source> directorySource(fs::path root) { return std::make_shared<DirectorySource>(std::move(root)); }

void MemorySource::set(std::string path, std::span<std::byte const> bytes) {
  std::lock_guard const lock(mutex);
  File &file = files[std::move(path)];
  file.bytes.assign(bytes.begin(), bytes.end());
  file.stamp = ++lastStamp;
}

void MemorySource::setText(std::string path, std::string_view text) {
  set(std::move(path), std::as_bytes(std::span(text.data(), text.size())));
}

bool MemorySource::remove(std::string_view path) {
  std::lock_guard const lock(mutex);
  auto const it = files.find(path);
  if (it == files.end()) {
    return false;
  }
  files.erase(it);
  return true;
}

std::expected<Scan, Error> MemorySource::scan(Limits const &) const {
  std::lock_guard const lock(mutex);
  Scan result;
  result.files.reserve(files.size());
  for (auto const &[path, file] : files) {
    result.files.push_back({path, FileInfo{file.bytes.size(), file.stamp}});
  }
  return result;
}

std::expected<std::vector<std::byte>, Error> MemorySource::read(std::string_view path, std::uint64_t maxSize) const {
  std::lock_guard const lock(mutex);
  auto const it = files.find(path);
  if (it == files.end()) {
    return std::unexpected(Error{ErrorCode::NotFound, std::format("no file '{}' in memory", path)});
  }
  if (it->second.bytes.size() > maxSize) {
    return std::unexpected(Error{ErrorCode::LimitExceeded,
                                 std::format("'{}' in memory has {} bytes, more than the {} allowed", path,
                                             it->second.bytes.size(), maxSize)});
  }
  return it->second.bytes;
}

} // namespace vfs
