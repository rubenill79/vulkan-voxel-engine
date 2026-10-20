# ADR 004: Memory: tracked categories and arenas

Status: the design below is **[P]**, with measurements behind it. On 2026-10-18 the owner said "code it" after the proposal
and its two questions, and the questions were taken as answered with the recommendations (they are **[D]** now, and can be
reopened on request): **no replacement of the global `operator new`**, and **a hard failure only for limited (mod)
resources, a soft budget warning for the engine's own categories**. **Written (2026-10-18):** tracked categories (A) and the
linear arena with per-thread scratch (B), below. **Not written:** per-frame generations (C, phase 2, when a frame has
something to be a generation of), the profiler's counters (the live bytes of each category as a plot, which the proposal
mentioned and this piece does not do), and anything that uses the categories: no engine code allocates through one yet. It
settles the "Memory" item of section 6.1 of the plan, and gives decision 4 of ADR 001 (a mod must not be able to exhaust
the machine's memory) a mechanism to rest on.

## Question

How does the engine know where its memory goes, stop a mod that asks for too much, and make the hot paths (a mesher that
allocates a few thousand temporary buffers a chunk, a frame's draw lists) cheaper than `malloc`, without a global allocator
that every thread contends on and without breaking the rule that the same code gives the same bits (ADR 002)?

## What the rest of the engine asks of it

1. **Numbers for the overlay and for bug reports**: how much each system holds, its peak, and how that compares with what
   the operating system says the process holds (a gap there is a leak in something not tracked).
2. **A cap for what a mod can make the engine hold** (ADR 001, decision 4): a mod's data, its scripts' heaps, the assets it
   loads. A limit must hold exactly, and be refused with an answer the caller can handle, not by the machine running out.
3. **Budgets for the engine's own categories** that say when a system has grown past what it was planned for (the chunk
   cache, the mesh queue), without stopping the game on the player: a warning with the numbers.
4. **Cheap temporary memory for jobs** (the generator and the mesher: many short-lived buffers each job needs only while it
   runs), with the cost of an allocation close to that of a pointer addition, and the same results at any thread count.
5. **Nothing global that a test or a second `Application` cannot replace**: the log, the crash handler and the profiler are
   already process-wide and are a standing cost; the memory layer should not add to it.

## Measurements behind the choices (2026-10-18, MSYS2 clang 22, `-O2`, Ryzen 7 7800X3D, 8 cores and 16 threads, Windows)

Throwaway programs, nanoseconds per `allocate` and `deallocate` pair unless said otherwise.

| What | 1 thread | 4 | 8 | 16 |
|---|---|---|---|---|
| `malloc` and `free`, any size from 64 B to 4 KiB | 22 | | | 43 to 45 |
| the same, 64 blocks held at once before freeing | 24 | | | 105 |
| a private bump arena (a bare pointer, no checks) | 0.8 | | | 1.7 |
| one bump pointer shared by all threads (an atomic add) | 1.6 | 18 | | 146 |
| the shared counter of a category updated by every thread | | | | 146 |
| a block handed to another thread and freed there | 90 to 128 | | | |

Three things follow. **A counter shared by every thread costs more than the `malloc` it counts** (146 ns against 22 at 16
threads), so the counters are sharded: 32 cache-line-sized shards, a thread picks one at its first allocation and adds to
it with a relaxed atomic. **A bump pointer that threads share is worse than `malloc`**, so an arena belongs to one thread.
**`malloc` itself holds up** (the CRT's allocator is per-thread-cached), which is why no global replacement is proposed:
there is nothing to win by replacing it, and a replacement is the one change that touches every allocation in the process,
including the ones in the C++ library and in Vulkan's loader. A closure of up to 24 bytes fits in a `Job`'s inline storage
(40 bytes in all); one of 32 or more allocates once at `submit`, on the calling thread, and is freed on a worker.

## The design

### A. A `Category` is a `std::pmr::memory_resource`

`memory::Category` wraps another resource (the C++ runtime's `new` and `delete` unless it is given one) and counts what
goes through it. Containers use it the standard way: `std::pmr::vector<T> v(&category)`. Nothing intercepts an allocation
that does not ask for a category, so what is tracked is what chose to be, and the rest is the gap the process line of the
`memory` command shows against the operating system's figure.

**Counting.** Four counters in each of 32 shards (bytes and blocks, allocated and freed), read freed-before-allocated: a
block is counted as allocated before it can be counted as freed, so read in that order the live number can only be too high
for a moment, never too low. A reader still clamps at zero, so a torn read never wraps to 2^64. The peak of an unlimited
category is **sampled**: it is the highest live number any `stats()` call has seen, so a spike between two reads is
missed. That is a stated limit, kept because the exact peak needs a compare-and-swap on a shared word, which is what the
shards avoid; a limited category has the exact peak for free (below).

**Limits.** A category made with a limit counts its live bytes in **one** atomic and reserves with a compare-and-swap:
the live bytes are never over the limit, not even for a moment, so a reader or a second allocation never sees a number the
cap forbids. `tryAllocate` returns null (counted in `refused`); `allocate`, the `pmr` entry, throws `std::bad_alloc`, which
is what a container expects. A request for more than the limit is refused before any arithmetic that could wrap. A block
is returned to the upstream **before** it is subtracted, so the limit never admits more than the upstream has really got
back. An upstream that refuses rolls the reservation back.

**Budgets.** A budget is not a limit. `Tracker::checkBudgets()`, which the application's `tick()` calls once a frame, logs a
warning (channel `memory`) the first time a category's live bytes pass its budget, and an `info` line when they fall back
to 90% of it: the hysteresis keeps a category that hovers at its budget from writing a line a frame. Nothing is refused.

**The `Tracker`** is made by the application (no global), owns the categories by name (a name is `[A-Za-z0-9_.:-]`, up to 96
bytes, at most 256 categories; the first call makes it, a later one with other options is a warning and keeps the
existing ones), and gives back the same address for the same name for as long as it lives. When the tracker is destroyed it
warns for each category that still holds a block, naming it: a leak, or something that outlives the application. It is
declared first among the application's members, so it is destroyed last.

### B. A linear `Arena` and the thread's scratch

`memory::Arena` is a bump allocator over blocks (64 KiB by default, aligned to 64 bytes, from any upstream, so a category
can sit under it and count them). `mark()` and `rewind(marker)` give back everything allocated after the mark in one
step; `reset()` gives back everything and keeps the blocks, so a frame as large as the last one allocates from the upstream
not at all; `release()` returns the blocks. A request that does not fit a block gets a block of its own. `deallocate` does
nothing, so a `std::pmr::vector` that grows leaves its old buffers behind until the rewind: `reserve` first.

`threadScratch()` is a `thread_local` arena, made at its first use and released when the thread ends, so a thread that
never uses it holds nothing. `ScratchScope` marks it and rewinds at the end of the scope: the pattern of a job is
`memory::ScratchScope scratch; std::pmr::vector<int> work(&scratch.resource()); work.reserve(n);`. Scopes nest.

**Not thread safe, on purpose**: one thread uses an arena, and a result a job returns must not point into it. In a build
with assertions the memory a rewind gives back is filled with `0xDD`, so a stale pointer reads a pattern, not the old data;
under AddressSanitizer the range is also poisoned, so the use is reported. The ASan hooks are compiled only under that
sanitizer and **have never run here** (the sanitizer's runtime is not available on this MSYS2 install); the Linux CI job
ran them on 2026-10-19 and the suite passed.

### C. Per-frame generations (not written)

A frame allocator whose contents are freed one or two frames later (the render side's staging data, the draw lists) needs a
frame to exist, so it waits for phase 2. The arena is its building block.

### The process's own figure

`platform::processMemory()` reports the working set, its peak and the private bytes (Windows: `K32GetProcessMemoryInfo`,
no extra library; Linux: `/proc/self/statm` and `VmHWM`, run in CI on Linux since 2026-10-19). It costs 0.28 microseconds a call.

## Decisions

1. **No replacement of the global `operator new`** **[D]** (2026-10-18, owner's "code it"). Memory is tracked where a system
   chooses a category; the rest of the process is left alone. Reopen if a leak that no category sees turns up.
2. **A hard failure only for limited resources; engine categories warn** **[D]** (2026-10-18). A limit is for what a mod can
   make us hold, and it fails the request, never the game. A budget is a warning with the numbers.
3. **The tracker belongs to the application** **[P]**, not to the process: tests make their own, and a second application
   in one process (which the log, the crash handler and the profiler still forbid) would not share counts.
4. **The tracking is meant for blocks of about 1 KiB and up** **[P]**: a category costs 4 to 8 ns an allocation when
   unlimited (below), which is nothing for a chunk's mesh and too much for a `std::pmr::list` node. Small things use an
   arena or the plain allocator.
5. **Limited categories are for rare, large allocations** **[P]**: the exact limit is one shared word, and that word
   contends (below). A mod's heap, its loaded assets and its script state are the use; a hot path under a limit is not.

## What it costs (Release, this machine, 2026-10-18)

Nanoseconds per `allocate` plus `deallocate`, each thread running its own loop, best of three, the average of the threads;
64-byte and 4,096-byte blocks gave the same numbers within 0.5 ns.

| | 1 thread | 4 | 8 | 16 |
|---|---|---|---|---|
| `new_delete_resource` (the baseline) | 27.1 | 29.4 | 32.5 | 51.5 |
| `Category`, no limit | 31.0 | 32.6 | 38.3 | 59.1 |
| `Category`, with a limit (exact) | 32.0 | 79.2 | 164.2 | **700.4** |
| `Arena`, 64 B, `reset` every 10,000 | 4.05 | 4.12 | 4.89 | 7.77 |
| `ScratchScope` and one 64 B allocation | 7.84 | 7.84 | 9.24 | 13.58 |

- An **unlimited category adds 3 to 8 ns** to an allocation and scales with the baseline.
- **A limited category is as cheap as an unlimited one with one thread and 13 times the baseline with 16**: the
  compare-and-swap on the one live-bytes word retries as the threads collide. That is the price of the exact limit, and
  decision 5 keeps it off the hot paths. If a mod's allocation ever has to be fast from many threads, the fix is for each
  thread to reserve a slice of the limit and spend it locally; it is not written because nothing needs it.
- **An arena allocation is 4 to 8 ns**: 6.7 times quicker than a `malloc` and `free` pair at one thread and 6.6 at 16 (27.1
  and 51.5 ns against 4.05 and 7.77; the arena frees nothing one block at a time, which is the point), with the checks of
  alignment and block fit in it (a bare pointer is 0.8 to 1.7); a `ScratchScope` with an allocation costs 8 to 14 ns. The arena numbers do not touch the memory they hand out (they are a ceiling on the
  allocator's own cost, not on a mesher's).
- `Tracker::checkBudgets()`: 8 ns with no budgets, 323 ns with 8, 2.3 microseconds with 64 (two lock acquisitions and a
  vector), once a frame. `snapshot()` costs the same. Both are for a frame, not for an allocation.

## Consequences and costs

- Every category is one more name to keep: a name is a contract with the overlay and with whoever reads a report, so a
  rename is a change.
- The sampled peak can miss a spike. A tool that needs the exact peak of an unlimited category should put a limit of
  "everything" on it (`limit = max`) and pay the contended word, or the profiler's counters (not written) should record it.
- An arena used from two threads is a data race that no test here would see; the rule is in the header and the arena asserts
  nothing about threads. A thread-checking assertion in debug builds is possible (`std::this_thread::get_id()` at the
  first use) and is not written.
- `release()`-ing a thread's scratch is the thread's end; a `ScratchScope` that outlives a `thread_local`'s destruction
  (a destructor of another thread-local that uses scratch) is undefined order. No code does it yet.

## Verification (2026-10-18)

- **Tests** (`Tests/Memory/`, `Tests/Platform/ProcessMemoryTests.cpp`, `Tests/App/MemoryCommandTests.cpp` and a test in
  `Tests/App/ApplicationTests.cpp`): 64 new tests. Counts of bytes and blocks, alignment passed through, upstream accounting,
  `pmr` containers, a category as one resource (equal only to itself), refusals with and without a limit, a request too big
  to add without wrapping, the exact limit under an 8-thread race (exactly as many blocks granted as the limit holds), the
  live bytes never over the limit under churn with a thread sampling them, counts adding up from 8 threads, a block freed
  by another thread, a refusing upstream rolling back, budgets crossing once per crossing with the 90% edge, names, the
  256-category cap, the leak warning, 8 threads making the same ten names, arena alignment and non-overlap, oversize blocks,
  rewind giving the same addresses, a model test (6 seeds of 400 random allocate, mark and rewind steps against a plain
  record), poison on and off, a refusing upstream leaving the arena usable, scratch scopes nesting, one scratch arena for
  each thread and four workers of a `parallelFor` using theirs, the process's memory rising when 64 MiB is touched.
- **Builds**: 597 tests in `CoreTests` (598 with the FMA program) pass in Debug and Release from the same configure under
  `-DENGINE_WARNINGS_AS_ERRORS=ON`, each alone in its process and all in one; every new or changed `.cpp` passes `clang -fsyntax-only` for x86_64 Linux against
  Ubuntu 24.04's headers (the arena also with `-fsanitize=address`, against a stand-in for the sanitizer header, since the
  real one is not installed).
- **Deliberate breakage**: 139 mutants of `Category`, `Tracker`, `Arena`, the `memory` command and the application's wiring
  (boundaries, off-by-ones, a dropped counter, a check turned off, a rollback left out, a column swapped), each run against
  the memory and application tests with a memory ceiling of 3 GB on the test process. The first pass caught 110 and found
  18 gaps in the tests, now closed (the plan's progress table lists them); 136 are caught in the end. **The 3 left cannot
  be told apart here:** the order in which the shards' totals are read (freed before allocated), and the live floor under
  the exact peak, both of which differ only under a data race that a test cannot arrange, and a leak check that tests
  blocks and not bytes, which differs only after a block is freed with the wrong size.
- **Not verified**: the ASan hooks and the Linux half of `processMemory()` have not run; nothing has been measured with a
  real consumer (no engine code allocates through a category yet), so the numbers above are the allocator's own cost.
