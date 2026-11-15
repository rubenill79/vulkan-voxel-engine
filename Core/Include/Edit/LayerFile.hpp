#pragma once

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

/**
 * @file
 * Where a save goes (Docs/adr/013-inspector-and-undo.md, section F). The editor never writes the hand-written file: a save is the
 * document's canonical JSON, written under the same virtual path into the **editor layer**, a folder of the state directory that
 * is mounted on top of the base game and the mods, so the saved file wins and the original stays as it was, comments and all.
 * The Virtual file system has no write path; the layer's folder is written here, and the next `rescan()` makes the file seen.
 */
namespace edit {

/** @brief The folder of the editor layer: `<state>/editor`. */
std::filesystem::path editorLayerDirectory(std::filesystem::path const &stateDirectory);

/**
 * @brief The file a virtual path is saved to inside `layerDirectory`, or why the path cannot be. The path must be a valid virtual path
 * (`vfs::pathProblem`: no `..`, no `\`, nothing the other system could not store), so the result is inside the folder.
 */
std::expected<std::filesystem::path, std::string> layerFilePath(std::filesystem::path const &layerDirectory, std::string_view virtualPath);

/**
 * @brief Write `text` as the file of `virtualPath` in the layer, through a temporary file renamed over the old one, so that a failure never
 * leaves half a file (and a rescan never sees one). Folders are made as needed.
 * @return The file written, or what went wrong.
 */
std::expected<std::filesystem::path, std::string> saveToLayer(std::filesystem::path const &layerDirectory, std::string_view virtualPath,
                                                              std::string_view text);

} // namespace edit
