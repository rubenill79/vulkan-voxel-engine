#pragma once

#include <chrono>
#include <filesystem>
#include <functional>

#include "Engine/Settings.hpp"

/**
 * @brief The file the game's settings are kept in between runs (the display, the graphics, the sky and so on), and keeping it
 * up to date.
 *
 * It is read when the game starts, before the engine exists (some settings, like the anti-aliasing, can only be applied
 * then). Once the game says how to collect its settings (setCollector()), update() checks a few times a second whether any
 * changed and writes the file if so, so nothing is lost if the game is closed without asking or crashes. The settings in the
 * file that the game doesn't know about (from another version, or added by hand) are kept.
 */
class SettingsFile {
public:
  /**
   * @brief Read the file, if there is one.
   * @param path Where the file is, relative to the working directory.
   */
  explicit SettingsFile(std::filesystem::path path);

  /**
   * @brief Get what the file held at the start (and after that, what was last written).
   * @return The settings.
   */
  Settings const &get() const { return current; }

  /**
   * @brief Say how to collect the settings as they are now.
   * @param collect Puts the current settings into the given set, which already holds what the file had.
   */
  void setCollector(std::function<void(Settings &)> collect) { this->collect = std::move(collect); }

  /**
   * @brief Write the file if a setting changed since it was last written, at most once every second (call it every
   * frame). Does nothing until setCollector() was called.
   */
  void update();

  /**
   * @brief Write the file now if a setting changed, without waiting (call it when the game closes).
   */
  void flush();

private:
  std::filesystem::path path;
  std::function<void(Settings &)> collect;
  Settings current;
  std::chrono::steady_clock::time_point lastCheck = std::chrono::steady_clock::now();
  bool warned = false; // the file could not be written, and it has been said once
};
