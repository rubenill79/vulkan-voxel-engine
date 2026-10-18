#pragma once

#include <span>
#include <string>

#include "Assets/AssetDatabase.hpp"
#include "Cvar/Console.hpp"
#include "VFS/Vfs.hpp"

namespace app {

/** @brief How the command is written, for the console's `help`. */
inline constexpr char const *assetsUsage = "assets [status | list [prefix] | import [path] | wait | rescan | save | gc]";

/**
 * @brief The console command `assets`, the asset database's face in the console:
 * - `assets` or `assets status`: how many assets are pending, importing, ready and failed, what the imports have done so
 *   far, and where the cache is;
 * - `assets list [prefix]`: each asset (status, version, cooked size, path; a failed one with the reason), the first 200;
 * - `assets import [path]`: queue the import of one asset, or of every asset that is not up to date, and keep them up to
 *   date from now on; it returns at once (`status` shows the progress, the program's tick installs the results);
 * - `assets wait`: wait until the queued imports are done (this holds the console for as long as they take);
 * - `assets rescan`: look at the files again and apply what changed, which is what an edit on disk needs;
 * - `assets save`: write the manifest of the cache now;
 * - `assets gc`: delete the cooked files nothing refers to (only when no import is running).
 * @param arguments What follows the command word.
 * @param database The asset database. @param files The file system it reads, for `rescan`.
 */
cvar::CommandResult assetsCommand(std::span<std::string const> arguments, assets::AssetDatabase &database, vfs::Vfs &files);

} // namespace app
