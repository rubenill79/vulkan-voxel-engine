#include "SettingsFile.hpp"

#include <iostream>
#include <utility>

SettingsFile::SettingsFile(std::filesystem::path path) : path(std::move(path)) {
  if (!current.load(this->path)) {
    std::cerr << "Warning: could not read the settings in " << this->path.string() << ", using the defaults" << std::endl;
  }
}

void SettingsFile::update() {
  auto const now = std::chrono::steady_clock::now();
  if (now - lastCheck < std::chrono::seconds(1)) {
    return;
  }
  lastCheck = now;
  flush();
}

void SettingsFile::flush() {
  if (!collect) {
    return;
  }
  Settings next = current;
  collect(next);
  if (next.toText() == current.toText()) {
    return;
  }
  if (next.save(path)) {
    current = std::move(next);
    warned = false;
  } else if (!warned) {
    // It is tried again every second, but said only once: a read-only folder is not worth a message every second.
    warned = true;
    std::cerr << "Warning: could not write the settings to " << path.string() << std::endl;
  }
}
