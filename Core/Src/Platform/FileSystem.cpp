#include "Platform/FileSystem.hpp"

#include <cstddef>
#include <format>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace platform {

namespace fs = std::filesystem;

namespace {

std::string toUtf8(fs::path const &path) {
  std::u8string const text = path.u8string();
  return std::string(reinterpret_cast<char const *>(text.data()), text.size());
}

} // namespace

std::expected<std::vector<DirectoryEntry>, std::string> listDirectoryPortable(fs::path const &directory,
                                                                              std::size_t maxEntries) {
  std::error_code error;
  fs::directory_iterator it(directory, error);
  if (error) {
    return std::unexpected(std::format("cannot list '{}': {}", toUtf8(directory), error.message()));
  }

  std::vector<DirectoryEntry> entries;
  for (fs::directory_iterator const end; it != end;) {
    fs::directory_entry const &item = *it;
    DirectoryEntry entry;
    try {
      entry.name = toUtf8(item.path().filename());
    } catch (std::exception const &) {
      entry.name = "?";
      entry.validName = false;
    }

    std::error_code statusError;
    fs::file_status const status = item.symlink_status(statusError);
    if (statusError) {
      entry.kind = EntryKind::Other;
    } else if (fs::is_symlink(status)) {
      entry.kind = EntryKind::Link;
    } else if (fs::is_directory(status)) {
      entry.kind = EntryKind::Directory;
    } else if (fs::is_regular_file(status)) {
      entry.kind = EntryKind::File;
      std::error_code sizeError;
      std::error_code timeError;
      entry.size = item.file_size(sizeError);
      entry.modified = item.last_write_time(timeError).time_since_epoch().count();
      if (sizeError || timeError) {
        entry.kind = EntryKind::Other;
      }
    } else {
      entry.kind = EntryKind::Other;
    }
    entries.push_back(std::move(entry));
    if (entries.size() > maxEntries) {
      break;
    }

    it.increment(error);
    if (error) {
      return std::unexpected(std::format("cannot list '{}': {}", toUtf8(directory), error.message()));
    }
  }
  return entries;
}

#if defined(_WIN32)

namespace {

// Converts a UTF-16 name to UTF-8. Returns false for a name that is not valid UTF-16 (NTFS allows a lone surrogate);
// `out` then holds a form with replacement characters.
bool wideToUtf8(wchar_t const *text, std::string &out) {
  int const length = static_cast<int>(wcslen(text));
  out.clear();
  if (length == 0) {
    return true;
  }
  int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, length, nullptr, 0, nullptr, nullptr);
  bool const valid = size > 0;
  if (!valid) {
    size = WideCharToMultiByte(CP_UTF8, 0, text, length, nullptr, 0, nullptr, nullptr);
  }
  if (size <= 0) {
    out = "?";
    return false;
  }
  out.resize(static_cast<std::size_t>(size));
  WideCharToMultiByte(CP_UTF8, valid ? WC_ERR_INVALID_CHARS : 0, text, length, out.data(), size, nullptr, nullptr);
  return valid;
}

} // namespace

std::expected<std::vector<DirectoryEntry>, std::string> listDirectory(fs::path const &directory,
                                                                      std::size_t maxEntries) {
  std::wstring pattern = directory.native();
  if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') {
    pattern += L'\\';
  }
  pattern += L'*';

  WIN32_FIND_DATAW data;
  HANDLE const find = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                       FIND_FIRST_EX_LARGE_FETCH);
  if (find == INVALID_HANDLE_VALUE) {
    return std::unexpected(std::format("cannot list '{}': Windows error {}", toUtf8(directory), GetLastError()));
  }

  std::vector<DirectoryEntry> entries;
  bool stopped = false;
  do {
    wchar_t const *name = data.cFileName;
    if (name[0] == L'.' && (name[1] == L'\0' || (name[1] == L'.' && name[2] == L'\0'))) {
      continue;
    }

    DirectoryEntry entry;
    entry.validName = wideToUtf8(name, entry.name);

    DWORD const attributes = data.dwFileAttributes;
    // dwReserved0 holds the reparse tag when the entry is a reparse point. Only the two tags that mean "this is
    // somewhere else" are links; the rest (cloud placeholders, deduplicated files) read like ordinary entries.
    bool const link = (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0 &&
                      (data.dwReserved0 == IO_REPARSE_TAG_SYMLINK || data.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT);
    if (link) {
      entry.kind = EntryKind::Link;
    } else if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
      entry.kind = EntryKind::Directory;
    } else if ((attributes & FILE_ATTRIBUTE_DEVICE) != 0) {
      entry.kind = EntryKind::Other;
    } else {
      entry.kind = EntryKind::File;
      entry.size = (static_cast<std::uint64_t>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    }
    entry.modified = static_cast<std::int64_t>((static_cast<std::uint64_t>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                                               data.ftLastWriteTime.dwLowDateTime);
    entries.push_back(std::move(entry));
    if (entries.size() > maxEntries) {
      stopped = true;
      break;
    }
  } while (FindNextFileW(find, &data));

  DWORD const last = GetLastError();
  FindClose(find);
  if (!stopped && last != ERROR_NO_MORE_FILES) {
    return std::unexpected(std::format("cannot list '{}': Windows error {}", toUtf8(directory), last));
  }
  return entries;
}

#else

std::expected<std::vector<DirectoryEntry>, std::string> listDirectory(fs::path const &directory,
                                                                      std::size_t maxEntries) {
  return listDirectoryPortable(directory, maxEntries);
}

#endif

} // namespace platform
