#include "Support/TempDir.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#endif

namespace support {

bool TempDir::makeSparseFile(std::string_view relative, std::uint64_t size) const {
  std::filesystem::path const file = at(relative);
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);

#if defined(_WIN32)
  HANDLE const handle =
      CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) {
    return false;
  }
  // Sparse first, and only then the size: on a file that is not sparse, a file of several gigabytes takes its room.
  DWORD returned = 0;
  bool made = DeviceIoControl(handle, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr) != 0;
  if (made) {
    LARGE_INTEGER end;
    end.QuadPart = static_cast<LONGLONG>(size);
    made = SetFilePointerEx(handle, end, nullptr, FILE_BEGIN) != 0 && SetEndOfFile(handle) != 0;
  }
  CloseHandle(handle);
  if (!made) {
    std::filesystem::remove(file, error);
  }
  return made;
#else
  {
    std::ofstream create(file, std::ios::binary | std::ios::trunc);
    if (!create) {
      return false;
    }
  }
  std::filesystem::resize_file(file, size, error);
  if (error) {
    std::filesystem::remove(file, error);
    return false;
  }
  return true;
#endif
}

} // namespace support
