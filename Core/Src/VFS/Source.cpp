#include "VFS/Source.hpp"

#include <format>
#include <fstream>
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

class DirectorySource final : public Source {
public:
  explicit DirectorySource(fs::path folder) : root(std::move(folder)) {
    // A relative folder means the one it was when the source was made, not wherever the program has moved to since.
    std::error_code error;
    if (fs::path const absolute = fs::absolute(root, error); !error) {
      root = absolute;
    }
  }

  std::expected<Scan, Error> scan() const override {
    std::error_code error;
    fs::file_status const status = fs::status(root, error);
    if (error || !fs::exists(status)) {
      return std::unexpected(Error{ErrorCode::NotFound, std::format("the folder '{}' does not exist", toUtf8(root))});
    }
    if (!fs::is_directory(status)) {
      return std::unexpected(Error{ErrorCode::Io, std::format("'{}' is not a folder", toUtf8(root))});
    }

    Scan result;
    std::vector<std::string> pending{std::string()};
    while (!pending.empty()) {
      std::string const directory = std::move(pending.back());
      pending.pop_back();

      auto listing = platform::listDirectory(directory.empty() ? root : root / fromUtf8(directory));
      if (!listing) {
        if (directory.empty()) {
          return std::unexpected(Error{ErrorCode::Io, listing.error()});
        }
        result.skipped.push_back({directory, SkipReason::Unreadable});
        continue;
      }

      for (platform::DirectoryEntry &entry : *listing) {
        std::string path = directory.empty() ? entry.name : directory + '/' + entry.name;
        if (!entry.validName || !nameProblem(entry.name).empty()) {
          result.skipped.push_back({std::move(path), SkipReason::InvalidPath});
          continue;
        }
        switch (entry.kind) {
        case platform::EntryKind::File:
          result.files.push_back({std::move(path), FileInfo{entry.size, entry.modified}});
          break;
        case platform::EntryKind::Directory:
          pending.push_back(std::move(path));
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

  std::expected<std::vector<std::byte>, Error> read(std::string_view path) const override {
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

    std::vector<std::byte> bytes(static_cast<std::size_t>(size));
    if (size > 0 && !stream.read(reinterpret_cast<char *>(bytes.data()), size)) {
      return std::unexpected(Error{ErrorCode::Io, std::format("cannot read '{}' in '{}'", path, toUtf8(root))});
    }
    return bytes;
  }

private:
  fs::path root;
};

} // namespace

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

std::expected<Scan, Error> MemorySource::scan() const {
  std::lock_guard const lock(mutex);
  Scan result;
  result.files.reserve(files.size());
  for (auto const &[path, file] : files) {
    result.files.push_back({path, FileInfo{file.bytes.size(), file.stamp}});
  }
  return result;
}

std::expected<std::vector<std::byte>, Error> MemorySource::read(std::string_view path) const {
  std::lock_guard const lock(mutex);
  auto const it = files.find(path);
  if (it == files.end()) {
    return std::unexpected(Error{ErrorCode::NotFound, std::format("no file '{}' in memory", path)});
  }
  return it->second.bytes;
}

} // namespace vfs
