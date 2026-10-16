#pragma once

#include <cstddef>
#include <string_view>

namespace vfs {

/** @brief The longest a name may be, in bytes of UTF-8: what Linux file systems hold (Windows holds 255 UTF-16 units,
 * and a name of 255 bytes is never more than that). */
inline constexpr std::size_t maxNameLength = 255;

/**
 * @brief Check one name (a single step of a path).
 *
 * A virtual path is something that every operating system the engine runs on can store, so that a mod made on one
 * works on the other. A name therefore must not be empty, "." or "..", must not contain a control character or one of
 * `< > : " / \ | ? *`, must not end with a space or a dot, must not be one that Windows reserves for devices (CON, PRN,
 * AUX, NUL, COM1 to COM9, LPT1 to LPT9, with any extension), must be valid UTF-8, and must not be longer than
 * `maxNameLength` bytes.
 *
 * @return Why the name is not acceptable, or an empty string if it is.
 */
std::string_view nameProblem(std::string_view name) noexcept;

/**
 * @brief Check a virtual path: names joined by '/', with no '/' at the start or the end.
 *
 * Case matters (`Grass.png` and `grass.png` are two paths) and nothing is rewritten: a path is valid as it is, or it
 * is refused. There are no absolute paths, no drive letters and no ".." to step out of a layer.
 *
 * @return Why the path is not acceptable, or an empty string if it is.
 */
std::string_view pathProblem(std::string_view path) noexcept;

/** @brief Check if a virtual path is acceptable (see pathProblem). */
inline bool isValidPath(std::string_view path) noexcept { return pathProblem(path).empty(); }

/**
 * @brief Check if text is well-formed UTF-8: no truncated or overlong sequences, no surrogates, nothing past U+10FFFF.
 */
bool isValidUtf8(std::string_view text) noexcept;

} // namespace vfs
