#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace support {

/**
 * A folder of its own under the system's temporary folder, deleted with the object. The name is random, so tests that
 * run at the same time (CTest runs them in parallel) never meet.
 *
 * Links get their own care: a link made through linkDirectory() is removed on its own before the tree is, so that
 * deleting the tree can never follow a junction out of it.
 */
class TempDir {
public:
  TempDir() {
    std::random_device device;
    std::uint64_t const number = (static_cast<std::uint64_t>(device()) << 32) | device();
    root = std::filesystem::temp_directory_path() / "vulkan-voxel-engine-tests" / std::format("t-{:016x}", number);
    std::filesystem::create_directories(root);
  }

  TempDir(TempDir const &) = delete;
  TempDir &operator=(TempDir const &) = delete;

  ~TempDir() {
    std::error_code error;
    for (std::filesystem::path const &link : links) {
      std::filesystem::remove(link, error);
    }
    std::filesystem::remove_all(root, error);
  }

  std::filesystem::path const &path() const { return root; }

  /** The folder `relative` (UTF-8, '/' between names) inside this one, as a path. */
  std::filesystem::path at(std::string_view relative) const { return root / fromUtf8(relative); }

  /** Make a folder, and the ones above it. */
  bool makeDirectory(std::string_view relative) const {
    std::error_code error;
    std::filesystem::create_directories(at(relative), error);
    return !error;
  }

  /** Write a file, making the folders above it. False if the system would not take the name. */
  bool write(std::string_view relative, std::string_view text) const {
    return writeBytes(relative, std::as_bytes(std::span(text.data(), text.size())));
  }

  bool writeBytes(std::string_view relative, std::span<std::byte const> bytes) const {
    std::filesystem::path const file = at(relative);
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream stream(file, std::ios::binary | std::ios::trunc);
    if (!stream) {
      return false;
    }
    stream.write(reinterpret_cast<char const *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(stream);
  }

  /**
   * Make a file of `size` bytes that takes (almost) no room on disk, for the tests of what a huge file does. On Windows
   * the file is marked sparse first; where that or the size is not possible (a file system without sparse files, or
   * not enough room) this returns false and the test that needed it has nothing to check. Never read it whole.
   */
  bool makeSparseFile(std::string_view relative, std::uint64_t size) const;

  /**
   * Make `relative` a link to the folder `target`: a symbolic link, or on Windows a junction (a symbolic link there
   * needs administrator rights, a junction does not, and the engine treats both the same). False if the system would
   * not make it, in which case the test that needed it has nothing to check.
   */
  bool linkDirectory(std::string_view relative, std::filesystem::path const &target) {
    std::filesystem::path const link = at(relative);
    std::error_code error;
    std::filesystem::create_directories(link.parent_path(), error);
#if defined(_WIN32)
    std::string const command = "cmd /c mklink /J \"" + std::filesystem::path(link).make_preferred().string() +
                                "\" \"" + std::filesystem::path(target).make_preferred().string() + "\" >nul 2>&1";
    bool const made = std::system(command.c_str()) == 0;
#else
    std::filesystem::create_directory_symlink(target, link, error);
    bool const made = !error;
#endif
    if (made) {
      links.push_back(link);
    }
    return made;
  }

  /** Make `relative` a symbolic link to the file `target`. False where that is not allowed (Windows, no rights). */
  bool linkFile(std::string_view relative, std::filesystem::path const &target) {
    std::filesystem::path const link = at(relative);
    std::error_code error;
    std::filesystem::create_directories(link.parent_path(), error);
    std::filesystem::create_symlink(target, link, error);
    if (error) {
      return false;
    }
    links.push_back(link);
    return true;
  }

  static std::filesystem::path fromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(reinterpret_cast<char8_t const *>(text.data()), text.size()));
  }

private:
  std::filesystem::path root;
  std::vector<std::filesystem::path> links;
};

} // namespace support
