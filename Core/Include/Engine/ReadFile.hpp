#pragma once

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <vector>

/**
 * @brief Read a whole file (a compiled SPIR-V shader, for the pipelines) into memory.
 * @param filename The file to read.
 * @return Its bytes.
 * @throws std::runtime_error If the file can't be opened.
 */
inline std::vector<char> readFile(std::filesystem::path const &filename) {
  std::ifstream file(filename, std::ios::ate | std::ios::binary);
  if (!file.is_open()) {
    throw std::runtime_error("failed to open file: " + filename.string());
  }
  std::vector<char> buffer(file.tellg());
  file.seekg(0, std::ios::beg);
  file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  return buffer;
}
