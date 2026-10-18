#include "Platform/SharedMutex.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace platform {

#if defined(_WIN32)

namespace {

static_assert(sizeof(SRWLOCK) == sizeof(void *), "SharedMutex keeps an SRWLOCK in one pointer");
static_assert(alignof(SRWLOCK) <= alignof(void *));

SRWLOCK *native(void **state) noexcept { return reinterpret_cast<SRWLOCK *>(state); }

} // namespace

void SharedMutex::lock() { AcquireSRWLockExclusive(native(&state_)); }
bool SharedMutex::try_lock() { return TryAcquireSRWLockExclusive(native(&state_)) != FALSE; }
void SharedMutex::unlock() { ReleaseSRWLockExclusive(native(&state_)); }

void SharedMutex::lock_shared() { AcquireSRWLockShared(native(&state_)); }
bool SharedMutex::try_lock_shared() { return TryAcquireSRWLockShared(native(&state_)) != FALSE; }
void SharedMutex::unlock_shared() { ReleaseSRWLockShared(native(&state_)); }

#else

void SharedMutex::lock() { state_.lock(); }
bool SharedMutex::try_lock() { return state_.try_lock(); }
void SharedMutex::unlock() { state_.unlock(); }

void SharedMutex::lock_shared() { state_.lock_shared(); }
bool SharedMutex::try_lock_shared() { return state_.try_lock_shared(); }
void SharedMutex::unlock_shared() { state_.unlock_shared(); }

#endif

} // namespace platform
