#include "Engine/DisplayHdr.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dxgi1_6.h>
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

#include <cstring>
#include <vector>

namespace {

// Releases a COM object when it goes out of scope.
template <typename T> struct ComPtr {
  T *pointer = nullptr;
  ComPtr() = default;
  ComPtr(ComPtr const &) = delete;
  ComPtr &operator=(ComPtr const &) = delete;
  ~ComPtr() {
    if (pointer != nullptr) {
      pointer->Release();
    }
  }
  T **put() { return &pointer; }
};

// The "SDR content brightness" of the monitor that has this GDI device name (\\.\DISPLAY1), in nits; 0 if it can't be told.
float sdrWhiteNitsOf(wchar_t const *gdiName) {
  UINT32 pathCount = 0;
  UINT32 modeCount = 0;
  if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || pathCount == 0) {
    return 0.0f;
  }
  std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
  std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
  if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(), &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
    return 0.0f;
  }
  for (UINT32 i = 0; i < pathCount; ++i) {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
    source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    source.header.size = sizeof(source);
    source.header.adapterId = paths[i].sourceInfo.adapterId;
    source.header.id = paths[i].sourceInfo.id;
    if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, gdiName) != 0) {
      continue;
    }
    DISPLAYCONFIG_SDR_WHITE_LEVEL white{};
    white.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
    white.header.size = sizeof(white);
    white.header.adapterId = paths[i].targetInfo.adapterId;
    white.header.id = paths[i].targetInfo.id;
    if (DisplayConfigGetDeviceInfo(&white.header) == ERROR_SUCCESS && white.SDRWhiteLevel > 0) {
      // (1000 is the reference white of sRGB, 80 nits.)
      return static_cast<float>(white.SDRWhiteLevel) / 1000.0f * 80.0f;
    }
  }
  return 0.0f;
}

} // namespace

HdrDisplayInfo queryHdrDisplay(Window const &window) {
  HdrDisplayInfo info;
  HWND const handle = glfwGetWin32Window(window.getHandle());
  HMONITOR const monitor = MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST);
  if (monitor == nullptr) {
    return info;
  }
  MONITORINFOEXW monitorInfo{};
  monitorInfo.cbSize = sizeof(monitorInfo);
  if (!GetMonitorInfoW(monitor, &monitorInfo)) {
    return info;
  }

  ComPtr<IDXGIFactory1> factory;
  if (FAILED(CreateDXGIFactory1(IID_IDXGIFactory1, reinterpret_cast<void **>(factory.put())))) {
    return info;
  }
  for (UINT adapterIndex = 0;; ++adapterIndex) {
    ComPtr<IDXGIAdapter1> adapter;
    if (factory.pointer->EnumAdapters1(adapterIndex, adapter.put()) == DXGI_ERROR_NOT_FOUND) {
      break;
    }
    for (UINT outputIndex = 0;; ++outputIndex) {
      ComPtr<IDXGIOutput> output;
      if (adapter.pointer->EnumOutputs(outputIndex, output.put()) == DXGI_ERROR_NOT_FOUND) {
        break;
      }
      DXGI_OUTPUT_DESC description{};
      if (FAILED(output.pointer->GetDesc(&description)) || description.Monitor != monitor) {
        continue;
      }
      ComPtr<IDXGIOutput6> output6;
      if (FAILED(output.pointer->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void **>(output6.put())))) {
        return info; // (an older Windows: no HDR to speak of)
      }
      DXGI_OUTPUT_DESC1 description1{};
      if (FAILED(output6.pointer->GetDesc1(&description1))) {
        return info;
      }
      info.known = true;
      info.hdrOn = description1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
      info.peakNits = description1.MaxLuminance;
      info.sdrWhiteNits = sdrWhiteNitsOf(monitorInfo.szDevice);
      return info;
    }
  }
  return info;
}

#else

// Nothing to ask here (the compositors do not say): the surface's formats are what decides.
HdrDisplayInfo queryHdrDisplay(Window const &) {
  return HdrDisplayInfo{};
}

#endif
