#pragma once

#include <cstdint>
#include <filesystem>
#include <span>

/**
 * @brief Save a picture as a PNG file.
 * @param path The file.
 * @param width The picture's width, in pixels.
 * @param height The picture's height, in pixels.
 * @param rgb The pixels, three bytes each (red, green, blue), row after row from the top.
 * @return Whether the file was written.
 */
bool writePng(std::filesystem::path const &path, uint32_t width, uint32_t height, std::span<uint8_t const> rgb);
