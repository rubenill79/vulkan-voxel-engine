#pragma once

#include <source_location>
#include <string>
#include <string_view>

/**
 * @brief Assertions: a condition that must hold, and what happens when it does not.
 *
 * `ENGINE_ASSERT(condition)` and `ENGINE_ASSERT(condition, "message")` are for the programmer's mistakes: a
 * precondition a caller broke, an invariant that cannot be false. They exist only when `NDEBUG` is not defined (like
 * `assert`), and then the condition is not evaluated at all, so it must have no side effect that the program needs.
 *
 * `ENGINE_CHECK(condition)` and `ENGINE_CHECK(condition, "message")` are always on, in Release too. They are for what
 * must not go on if it is false whatever the build: corrupt state, a size or an index that came from a file or a mod.
 *
 * The message is anything that converts to `std::string_view`, and it is evaluated only when the condition is false,
 * so `ENGINE_CHECK(x < size, std::format("index {} of {}", x, size))` costs nothing on the way through.
 *
 * A failure goes to the handler. The default one writes the expression, the place, the message and a stack trace to
 * `stderr` and aborts; `logging::initialize` installs one that writes the failure to the log first, to every sink,
 * and then aborts. This header depends on nothing else of the engine, so the lowest layers can use it.
 *
 * Use these and not `<cassert>` in engine code: `assert` prints nothing useful, and in a Release build it is gone.
 */
namespace assertion {

enum class Kind : unsigned char {
  Assert, ///< `ENGINE_ASSERT`: debug builds only.
  Check,  ///< `ENGINE_CHECK`: every build.
};

/** @brief What a failed assertion reports. The views are valid only during the handler call. */
struct Failure {
  Kind kind;
  std::string_view expression; ///< The condition as written, e.g. `index < size`.
  std::string_view message;    ///< The message given with it, or empty.
  std::source_location location;
};

/** @brief What to do about a failure. It must not throw. If it returns, the program carries on past the assertion. */
using Handler = void (*)(Failure const &failure);

/**
 * @brief Install a handler.
 * @param handler The new one, or `nullptr` for the default.
 * @return The handler that was in place (never `nullptr`: the default is a real function), to put back later.
 */
Handler setHandler(Handler handler) noexcept;

/** @brief The handler in place now. */
Handler handler() noexcept;

/**
 * @brief The default handler: write the failure with its stack trace to `stderr` and abort. Never returns.
 *
 * A handler that wants to add something (a log line) and then end the program calls this one last.
 */
[[noreturn]] void terminate(Failure const &failure);

/** @brief Replaces the handler for a scope, for a test that wants to see a failure and carry on. */
class ScopedHandler {
public:
  explicit ScopedHandler(Handler replacement) noexcept : previous(setHandler(replacement)) {}
  ~ScopedHandler() { setHandler(previous); }
  ScopedHandler(ScopedHandler const &) = delete;
  ScopedHandler &operator=(ScopedHandler const &) = delete;

private:
  Handler previous;
};

/**
 * @brief A readable report of a failure: the expression, the message, the place, and the stack trace of the caller.
 *
 * Several lines, ending in a newline.
 */
std::string describe(Failure const &failure);

/** @brief The stack of the calling thread, one frame to a line, without the frames of the assertion machinery. */
std::string stackTrace();

/** @brief Whether this build can produce stack traces (it needs `std::stacktrace`; see `Core/CMakeLists.txt`). */
bool stackTraceAvailable() noexcept;

/** @brief Report a failed assertion. Called by the macros; not for direct use. */
[[gnu::cold, gnu::noinline]] void fail(Kind kind, std::string_view expression, std::string_view message = {},
                                       std::source_location location = std::source_location::current());

} // namespace assertion

#define ENGINE_CHECK(condition, ...)                                                                                   \
  (static_cast<bool>(condition) ? static_cast<void>(0)                                                                 \
                                : ::assertion::fail(::assertion::Kind::Check, #condition __VA_OPT__(, __VA_ARGS__)))

#ifdef NDEBUG
#define ENGINE_ASSERT(condition, ...) static_cast<void>(0)
#else
#define ENGINE_ASSERT(condition, ...)                                                                                  \
  (static_cast<bool>(condition) ? static_cast<void>(0)                                                                 \
                                : ::assertion::fail(::assertion::Kind::Assert, #condition __VA_OPT__(, __VA_ARGS__)))
#endif
