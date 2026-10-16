#pragma once

#include <string_view>

namespace platform {

/**
 * @brief Give the calling thread a name, which debuggers and profilers show.
 * @param name The name. Systems limit its length (Linux to 15 characters): a longer one is cut.
 */
void setCurrentThreadName(std::string_view name);

/**
 * @brief The name the calling thread was given with `setCurrentThreadName`, or empty if it was never named.
 *
 * Kept by the engine, not asked of the system, so it is cheap and the same on every platform; a name over 31 bytes is
 * cut here too. The view is valid as long as the thread lives and is not renamed.
 */
std::string_view currentThreadName() noexcept;

/**
 * @brief Make the calling thread yield to the program's other threads whenever they want a core.
 *
 * For worker threads: when every core is busy with jobs, the main thread and the graphics driver's threads are
 * the ones that should get to run.
 */
void lowerCurrentThreadPriority();

} // namespace platform
