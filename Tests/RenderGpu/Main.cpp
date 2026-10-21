// Silence the console once: the validation layer's messages are what the tests count, and the ones a test provokes on purpose
// would fill the output (as Tests/Logging/LogTests.cpp does for CoreTests).
#include "Logging/Log.hpp"

namespace {

[[maybe_unused]] bool const consoleSilenced = (logging::console().setMinimum(logging::Level::Off), true);

} // namespace
