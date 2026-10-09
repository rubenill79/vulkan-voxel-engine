#include "Engine/ImageFile.hpp"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

bool writePng(std::filesystem::path const &path, uint32_t width, uint32_t height, std::span<uint8_t const> rgb) {
  if (rgb.size() < std::size_t{width} * height * 3) {
    return false;
  }
  return stbi_write_png(path.string().c_str(), static_cast<int>(width), static_cast<int>(height), 3, rgb.data(), static_cast<int>(width * 3)) != 0;
}
