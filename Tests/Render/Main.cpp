// The test program's console would fill with the warnings and errors that the tests write to the log on purpose (the validation
// channel's counts are what is under test): silence it once, as Tests/Logging/LogTests.cpp does for CoreTests.
#include "Logging/Log.hpp"

namespace {

[[maybe_unused]] bool const consoleSilenced = (logging::console().setMinimum(logging::Level::Off), true);

} // namespace
