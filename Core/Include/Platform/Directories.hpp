#pragma once

#include <filesystem>
#include <string_view>

namespace platform {

/**
 * @brief The folder where an application keeps what it writes for itself and nobody else needs: logs, crash reports.
 *
 * Windows: `%LOCALAPPDATA%\<application>`. Linux: `$XDG_STATE_HOME/<application>`, or
 * `~/.local/state/<application>` when that is not set. The folder is not made, and nothing is created by asking. If
 * the system gives no such place (no home folder: a service, a stripped container), the answer is a folder named
 * `<application>` inside the temporary folder.
 *
 * @param application The program's name, as one folder name (no separators).
 */
std::filesystem::path userStateDirectory(std::string_view application);

} // namespace platform
