// What the MSVC runtime gives NVIDIA's NGX static library, written for a MinGW build.
//
// The library's objects are built with MSVC (/GS, /guard:cf, /MD and its C++ library), and the few things they take from the compiler's own runtime rather than
// from the C library are not in MinGW's. Each is a few lines; the NGX build's undefined symbols were exactly these.
#include <windows.h>

#include <cstdint>
#include <cstdlib>
#include <mutex>

extern "C" {

// Stack protection (/GS): the code compares a cookie that nothing ever changes, so there is nothing for the check to find. `__security_check_cookie` is called
// with every register in use (the caller keeps its return value in rax across the call), so it cannot be a C++ function, which may use any it likes.
uintptr_t __security_cookie = 0x2B992DDFA232ull;
__asm__(".text\n.globl __security_check_cookie\n__security_check_cookie:\n  ret\n");

// The exception handlers that /GS functions name in their unwind data (only reached when an exception goes through them).
EXCEPTION_DISPOSITION __GSHandlerCheck(PEXCEPTION_RECORD, void *, PCONTEXT, PDISPATCHER_CONTEXT) { return ExceptionContinueSearch; }
EXCEPTION_DISPOSITION __GSHandlerCheck_EH(PEXCEPTION_RECORD, void *, PCONTEXT, PDISPATCHER_CONTEXT) { return ExceptionContinueSearch; }

// Control flow guard (/guard:cf): the code calls its function pointers through `__guard_dispatch_icall_fptr`, with the target in rax, and checks the ones it
// does not call through `__guard_check_icall_fptr`, with the target in rcx. MinGW's runtime keeps its own versions of both in a data section, which cannot be
// executed. These check nothing: one jumps to the target, the other returns.
void guardDispatchJump();
void guardCheckReturn();
__asm__(".text\n.globl guardDispatchJump\nguardDispatchJump:\n  jmp *%rax\n.globl guardCheckReturn\nguardCheckReturn:\n  ret\n");
void *__guard_dispatch_icall_fptr = reinterpret_cast<void *>(&guardDispatchJump);
void *__guard_check_icall_fptr = reinterpret_cast<void *>(&guardCheckReturn);

// operator new and operator delete, under the names MSVC gives them.
void *msvcNew(size_t size) __asm__("??2@YAPEAX_K@Z");
void msvcDelete(void *pointer) __asm__("??3@YAXPEAX@Z");
void *msvcNew(size_t size) {
  void *pointer = std::malloc(size ? size : 1);
  if (!pointer) {
    std::abort();
  }
  return pointer;
}
void msvcDelete(void *pointer) { std::free(pointer); }

// std::_Xbad_alloc and std::_Xlength_error, which the objects import from the MSVC runtime's DLL (through the import address table: a pointer to the function).
static void failBadAlloc() { std::abort(); }
static void failLength(char const *) { std::abort(); }
void *__imp_Xbad_alloc __asm__("__imp_?_Xbad_alloc@std@@YAXXZ") = reinterpret_cast<void *>(&failBadAlloc);
void *__imp_Xlength_error __asm__("__imp_?_Xlength_error@std@@YAXPEBD@Z") = reinterpret_cast<void *>(&failLength);

// The thread safe initialisation of function statics, the way the MSVC runtime does it: the guard is 0 before, -1 while a thread runs the initialiser and the
// epoch's value after it. A thread that finds the guard set to an epoch it has not seen goes through the lock once, which is what makes it see the values the
// initialising thread wrote.
thread_local int _Init_thread_epoch = INT32_MIN;
}

static std::recursive_mutex initMutex;
static int globalEpoch = INT32_MIN;

extern "C" void _Init_thread_header(int *guard) {
  initMutex.lock();
  if (*guard == 0) {
    *guard = -1; // this thread runs the initialiser, and holds the lock until the footer
    return;
  }
  _Init_thread_epoch = *guard;
  initMutex.unlock();
}

extern "C" void _Init_thread_footer(int *guard) {
  *guard = ++globalEpoch;
  _Init_thread_epoch = *guard;
  initMutex.unlock();
}
