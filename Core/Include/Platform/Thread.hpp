#pragma once

#include <string_view>

namespace platform {

/**
 * @brief Give the calling thread a name, which debuggers and profilers show.
 * @param name The name. Systems limit its length (Linux to 15 characters): a longer one is cut.
 */
void setCurrentThreadName(std::string_view name);

/**
 * @brief Make the calling thread yield to the program's other threads whenever they want a core.
 *
 * For worker threads: when every core is busy with jobs, the main thread and the graphics driver's threads are
 * the ones that should get to run.
 */
void lowerCurrentThreadPriority();

} // namespace platform
