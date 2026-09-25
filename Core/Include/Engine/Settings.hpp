#pragma once

#include <filesystem>
#include <map>
#include <string>

#include <glm/glm.hpp>

/**
 * @brief A list of named settings that can be kept in a text file: one `name = value` per line, `#` starts a comment.
 *
 * The names are up to whoever uses it (the engine's start with `display.`, `graphics.` and so on). Reading one that is missing,
 * or that isn't a value of the kind asked for (the file was edited by hand), gives the fallback, so a file from another
 * version, or half of one, is never a problem.
 */
class Settings {
public:
  /**
   * @brief Replace everything with the contents of a file.
   * @param path The file. A missing file is not an error: it is like an empty one.
   * @return False if the file exists but could not be read (the settings are then empty).
   */
  bool load(std::filesystem::path const &path);

  /**
   * @brief Write everything to a file, replacing it.
   * @param path The file.
   * @return False if it could not be written.
   */
  bool save(std::filesystem::path const &path) const;

  /**
   * @brief Get the text a file would have, so that two sets of settings can be compared.
   * @return The text.
   */
  std::string toText() const;

  /** @brief Get whether a setting is there. */
  bool has(std::string const &name) const { return values.contains(name); }

  /** @brief Get a yes/no setting (written `true` or `false`). */
  bool getBool(std::string const &name, bool fallback) const;
  /** @brief Get a whole number. */
  int getInt(std::string const &name, int fallback) const;
  /** @brief Get a number with a fraction; never NaN or infinite. */
  float getFloat(std::string const &name, float fallback) const;
  /** @brief Get three numbers (a color, or a direction). */
  glm::vec3 getVec3(std::string const &name, glm::vec3 const &fallback) const;
  /** @brief Get some text. */
  std::string getString(std::string const &name, std::string const &fallback) const;

  void setBool(std::string const &name, bool value);
  void setInt(std::string const &name, int value);
  void setFloat(std::string const &name, float value);
  void setVec3(std::string const &name, glm::vec3 const &value);
  void setString(std::string const &name, std::string const &value);

private:
  // Sorted by name, so that the file always lists them in the same order.
  std::map<std::string, std::string> values;
};
