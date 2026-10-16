#include "Platform/Directories.hpp"

#include <cstdlib>
#include <string>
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

namespace {

std::filesystem::path applicationFolder(std::string_view application) {
  return std::filesystem::path(
      std::u8string(reinterpret_cast<char8_t const *>(application.data()), application.size()));
}

#if defined(_WIN32)

// The wide variant, so that a user name outside the system's code page survives.
std::filesystem::path environmentPath(wchar_t const *name) {
  DWORD const needed = GetEnvironmentVariableW(name, nullptr, 0);
  if (needed == 0) {
    return {};
  }
  std::wstring value(needed, L'\0');
  DWORD const written = GetEnvironmentVariableW(name, value.data(), needed);
  value.resize(written);
  return std::filesystem::path(value);
}

#else

std::filesystem::path environmentPath(char const *name) {
  char const *value = std::getenv(name);
  return value != nullptr && *value != '\0' ? std::filesystem::path(value) : std::filesystem::path();
}

#endif

} // namespace

std::filesystem::path userStateDirectory(std::string_view application) {
  std::filesystem::path base;
#if defined(_WIN32)
  base = environmentPath(L"LOCALAPPDATA");
#else
  base = environmentPath("XDG_STATE_HOME");
  if (base.empty()) {
    std::filesystem::path const home = environmentPath("HOME");
    if (!home.empty()) {
      base = home / ".local" / "state";
    }
  }
#endif
  if (base.empty()) {
    std::error_code error;
    base = std::filesystem::temp_directory_path(error);
  }
  return base / applicationFolder(application);
}

} // namespace platform
