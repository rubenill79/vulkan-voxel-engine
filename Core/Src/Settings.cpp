#include "Engine/Settings.hpp"

#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sstream>
#include <string>

namespace {

std::string trim(std::string const &text) {
  std::size_t first = 0;
  std::size_t last = text.size();
  while (first < last && std::isspace(static_cast<unsigned char>(text[first]))) {
    ++first;
  }
  while (last > first && std::isspace(static_cast<unsigned char>(text[last - 1]))) {
    --last;
  }
  return text.substr(first, last - first);
}

// Reads a finite number from the start of `text`, and moves `end` to after it.
bool parseFloat(char const *text, char const *&end, float &value) {
  char *stop = nullptr;
  errno = 0;
  float parsed = std::strtof(text, &stop);
  if (stop == text || errno != 0 || !std::isfinite(parsed)) {
    return false;
  }
  end = stop;
  value = parsed;
  return true;
}

} // namespace

bool Settings::load(std::filesystem::path const &path) {
  values.clear();
  std::ifstream file(path);
  if (!file.is_open()) {
    return !std::filesystem::exists(path);
  }
  std::string line;
  while (std::getline(file, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') {
      continue;
    }
    std::size_t equals = line.find('=');
    if (equals == std::string::npos) {
      continue;
    }
    std::string name = trim(line.substr(0, equals));
    if (!name.empty()) {
      values[name] = trim(line.substr(equals + 1));
    }
  }
  return true;
}

std::string Settings::toText() const {
  std::string text = "# Settings, kept up to date by the game as they are changed. Edit them while it is closed.\n";
  for (auto const &[name, value] : values) {
    text += name + " = " + value + "\n";
  }
  return text;
}

bool Settings::save(std::filesystem::path const &path) const {
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  if (!file.is_open()) {
    return false;
  }
  file << toText();
  return file.good();
}

bool Settings::getBool(std::string const &name, bool fallback) const {
  auto found = values.find(name);
  if (found == values.end()) {
    return fallback;
  }
  if (found->second == "true" || found->second == "1") {
    return true;
  }
  if (found->second == "false" || found->second == "0") {
    return false;
  }
  return fallback;
}

int Settings::getInt(std::string const &name, int fallback) const {
  auto found = values.find(name);
  if (found == values.end()) {
    return fallback;
  }
  char *stop = nullptr;
  errno = 0;
  long parsed = std::strtol(found->second.c_str(), &stop, 10);
  if (stop == found->second.c_str() || *stop != '\0' || errno != 0 || parsed < INT_MIN || parsed > INT_MAX) {
    return fallback;
  }
  return static_cast<int>(parsed);
}

float Settings::getFloat(std::string const &name, float fallback) const {
  auto found = values.find(name);
  if (found == values.end()) {
    return fallback;
  }
  char const *end = nullptr;
  float parsed = 0.0f;
  if (!parseFloat(found->second.c_str(), end, parsed) || *end != '\0') {
    return fallback;
  }
  return parsed;
}

glm::vec3 Settings::getVec3(std::string const &name, glm::vec3 const &fallback) const {
  auto found = values.find(name);
  if (found == values.end()) {
    return fallback;
  }
  glm::vec3 result;
  char const *at = found->second.c_str();
  for (int axis = 0; axis < 3; ++axis) {
    if (!parseFloat(at, at, result[axis])) {
      return fallback;
    }
  }
  // Nothing may follow the third number.
  return trim(at).empty() ? result : fallback;
}

std::string Settings::getString(std::string const &name, std::string const &fallback) const {
  auto found = values.find(name);
  return found == values.end() ? fallback : found->second;
}

void Settings::setBool(std::string const &name, bool value) {
  values[name] = value ? "true" : "false";
}

void Settings::setInt(std::string const &name, int value) {
  values[name] = std::to_string(value);
}

void Settings::setFloat(std::string const &name, float value) {
  // The shortest text that reads back as the same number.
  values[name] = std::format("{}", value);
}

void Settings::setVec3(std::string const &name, glm::vec3 const &value) {
  values[name] = std::format("{} {} {}", value.x, value.y, value.z);
}

void Settings::setString(std::string const &name, std::string const &value) {
  values[name] = value;
}
