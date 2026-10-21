# ADR 007: Task graph, time budgets and cancellation for the job system

Status: the design below is **[P]** and **written and tested** (2026-10-21; "What was written and measured" at the end has the
numbers). On 2026-10-21 the owner said "code it" after the proposal and its three questions, which were taken as answered with
the recommendations (so they are **[P]** with the owner's word, and can be reopened on request): **"budget" is the time slice
of main-thread work**, **a graph's edges are inferred from declared reads and writes**, and **cancellation is by group**. It
settles the "task graph and per-frame budgets: to do" of the job system's entry in section 6.1 of the plan, and the "task
graph per frame" that A4 listed as still to come (the frame's own graph is phase 2's).

## Question

How do jobs that depend on other jobs run in parallel without the result depending on the schedule (a frame's systems; the
chain generate, mesh, upload of a chunk); how is work that must be applied on the main thread (installing finished imports,
uploading meshes) kept from eating a frame; and how does queued work that nobody wants any more (a chunk the player left
behind) stop before it costs anything?

## What the rest of the engine asks of it

1. **Dependencies between jobs.** Phase 2's frame is a chain with forks: simulate, build the frame packet, record command
   buffers in parallel, submit. The asset pipeline and, from phase 5, the world have their own: a chunk is generated, then
   meshed, then uploaded. Today the only dependency a caller can say is "wait for this group", which makes the caller the
   scheduler.
2. **The same result at any thread count** (ADR 002). `parallelFor` gets this by construction (its pieces never depend on
   the workers). A graph gives much more freedom to get it wrong: two nodes that touch the same data and are not ordered are
   a race that shows at some thread counts and not others. The design has to make the safe thing the easy thing.
3. **Bounded main-thread work.** `AssetDatabase::update()` installs every finished import in one call, so a rescan that
   finishes 1,000 imports at once puts them all in one frame. The same shape returns with mesh uploads and the activation of
   chunks. A frame has a length; work that has to happen on the main thread must fit in a share of it or wait for the next
   frame, and must still make progress.
4. **Cancellation.** Streaming will queue generation and meshing for chunks around the player; when the player moves, the
   ones behind are no longer wanted. Today the version stamp ignores the stale *result*, but only after the work was done.
5. **A mod's script gets a CPU-time budget** (A6, ADR 001). How a script is stopped is spike S5's; what it is *given* should be
   the same kind of object as the rest of the engine's budgets.
6. **Visible.** Every node a zone of the profiler (every job already is one), and later the critical path of a run.

## What exists and what it costs (spike S3, 2026-10-18; Release, 8 cores and 16 threads)

- A `submit` of an empty job costs 2 to 6 microseconds at 8 or more workers (87 ns with none), a `parallelFor` piece 13 to 29
  ns; a job of about 46 microseconds is within 4% of `parallelFor`. The rule that came out: **a unit worth submitting is
  about 50 microseconds or more**. A graph node that makes its successors ready is a `submit`, so the same rule is the
  graph's: nodes of about 50 microseconds and up, and finer work inside a node as a `parallelFor`.
- `steady_clock::now()` costs 24 ns and ticks in steps of 100 ns (`profiler::now()` is that clock): fine for a budget of
  hundreds of microseconds, not for a deadline checked inside a loop of nanosecond work.

## The design

### A. `jobs::TaskGraph`: edges from what each node says it touches

```cpp
jobs::TaskGraph graph;
auto chunkBlocks = jobs::resourceKey("chunk.blocks");   // xxHash64 of the name, the same on every machine
auto chunkMesh   = jobs::resourceKey("chunk.mesh");
auto generate = graph.add("generate chunk", [&]() noexcept { ... }, Priority::Normal,
                          {Access::write(chunkBlocks)});
auto mesh     = graph.add("mesh chunk",     [&]() noexcept { ... }, Priority::Normal,
                          {Access::read(chunkBlocks), Access::write(chunkMesh)});
graph.compile();
graph.run(jobSystem);          // returns when every node has finished; the caller helps like in wait()
```

(`Access::read` and `Access::write`, not bare `read` and `write`, which are POSIX functions.)

- **Nodes are added in a declaration order, and that order is the reference**: the graph is defined to give the result of
  running the nodes one after another in that order on one thread, whatever the schedule is.
- **Edges come from declared accesses** (`Access{ResourceKey, Read|Write}`; a `ResourceKey` is an opaque 64-bit value that
  the caller makes, by hashing a name or a component type, so the jobs layer knows nothing about the ECS): a node that
  writes K comes after every earlier node that reads or writes K; a node that reads K comes after the last earlier writer of
  K; readers of the same K run together. That is the read-after-write, write-after-read and write-after-write rule, and it is
  what makes "equals the sequential run" true *provided every node touches only what it declared*. Explicit
  `graph.after(later, earlier)` also exists, for an order that is not about data.
- **An edge only goes from an earlier node to a later one** (`ENGINE_CHECK`: it comes from a file or a mod as often as from
  code), so a graph cannot have a cycle and there is nothing to detect.
- **`compile()`** makes the plan once: the successors of every node in one array, the number of predecessors of each. It is
  rebuilt only when the graph changes, so a frame's graph costs nothing to rebuild.
- **`run()`** copies the counts into the run's own array (one allocation, on the first run), submits the nodes with no
  predecessors, and a finishing node decrements each successor's count (acquire and release) and submits the ones that reach
  zero. The caller waits in a `JobGroup`, so it helps and a pool with no workers works: that is the reference single-thread
  run. One run at a time for a graph (`ENGINE_CHECK`: a second `run` is refused and returns an empty result). A node is a `noexcept` job with a label (a string literal), so it is a
  zone of the profiler with no extra code.
- **The graph is static while it runs.** Work whose shape depends on data is a node that does a `parallelFor` or submits to
  a `JobGroup` of its own; nothing adds a node to a running graph.
- **What it cannot check:** that a node touches only what it declared. A node that lies is a data race the graph cannot
  see. The defences are the golden test (below), ThreadSanitizer in CI, and keeping declarations next to the code they
  describe.

### B. `jobs::Budget`: a deadline for work that must be applied at a point of the frame

A small value type (8 bytes) over `profiler::now()`: `Budget::microseconds(n)` starts counting when it is made,
`Budget::unlimited()`, `exhausted()` and `remainingNanoseconds()`.

- **How it is used:** a function that applies queued results takes one and stops when it is exhausted. **It always does at
  least one item per call**, so a budget of zero still makes progress and a queue can never starve behind a budget that is
  always spent. It returns how many it did and whether work is left.
- **First consumer:** `AssetDatabase::update(Budget = unlimited)`. Mesh upload and chunk activation (phases 2 and 5) are the
  next.
- **The rule that keeps it out of the way of determinism: a budget decides *when* a result is applied, never *what* it is,
  and it is never an input to deterministic code** (ADR 002: it is a clock, like the log's). The simulation does not read a
  budget. A streaming result that changes the simulation (a region becoming active) is applied at a tick number, not at a
  time; one that is only seen (a mesh appearing) may be applied a frame earlier or later from run to run.
- **The numbers:** measured with the coding, in the last section: an install costs about 1 microsecond, so no default budget
  is needed at today's sizes. The first cvar is `assets.install_budget_us` (live; 0, the default, is no limit). **[?]** what
  to set it to once an install carries a decode or an upload.

### C. Cancellation: `JobGroup::cancel()` and `TaskGraph::cancel()`

- `cancel()` sets a flag on the group. A queued job of the group is **skipped when it comes to the front**: it does not run,
  its captures are destroyed on the thread that skips it, and it counts as finished, so `wait` returns. A job already
  running finishes, and may poll `group.cancelled()` at the boundaries of its pieces if it is long.
- A cancelled **graph** stops walking: a node already queued is dropped when a thread comes to it, a node that finishes
  after the cancel submits none of its successors, and `run()` returns when the jobs already submitted have finished. Its
  `RunResult` says how many nodes ran, how many did not (`skipped` is every node that did not run, whether it was queued,
  waiting for a predecessor or never submitted) and that it was cancelled. (The first version counted a skipped node's
  successors down and queued them to be dropped one by one; measured, that cost 131 ms to drain 100,000 independent nodes at
  16 workers, against 18 ms for the version that does not queue them.)
- The flag is cleared when a `wait` returns, like `leastUrgent` is, so a group is reusable.
- **Streaming's use:** one group for the chunks of a ring, cancelled when the ring moves. A cancel can lose the race against a
  job that already finished; the version stamp still ignores that stale result.
- **Cost:** one relaxed load of the group's flag where the worker already reads the group pointer. To be measured.

## What is not in this record

- **A reserve of workers** (a cap on how many workers `Background` may hold, so that an `Immediate` job never waits for a long
  one): jobs are not preemptible, so an urgent job can wait as long as the longest running job. At 46 microseconds that is
  nothing; when generation jobs are milliseconds (phase 5) it may matter. A measurement then, not a design now.
- **A mod's CPU budget:** `Budget` is the type; enforcing it inside a script runtime is spike S5's and ADR 001's.
- **The render thread and frame packets:** phase 2. The graph is what schedules their producers.
- **Scheduling ECS systems from the components they read and write:** a layer above, after parallel iteration over views is
  written. It will make `ResourceKey`s from component names; the jobs layer stays ignorant of the ECS.
- **Work stealing:** spike S3 did not ask for it.

## Decisions (all [P])

1. **Edges are inferred from declared reads and writes in declaration order, and the declaration order is the reference
   result** (question 2).
2. **A graph has only edges from an earlier node to a later one**: no cycles, and a backward edge is an `ENGINE_CHECK`.
3. **A graph is compiled once and run many times, with no allocation after the first run**, one run at a time.
4. **A budget is a deadline over `profiler::now()`, always lets one item through, and is never an input to deterministic
   code** (question 1).
5. **Cancellation is by group** (question 3), skipping queued jobs and never interrupting a running one.
6. **The size rule of S3 holds for nodes**: about 50 microseconds and up.

## Questions for the owner (taken as answered with the recommendations, 2026-10-21: "code it")

1. **What does "budget" mean here?** Recommendation: **the time slice of main-thread work** (section B), because that is the
   one with a consumer today and a frame length to compare with. Two other things go by that name and are different
   mechanisms: a cap on the share of workers a priority may hold (not needed yet, see above) and a mod's CPU time per frame
   (S5). The alternative is to define the budget as the worker share first; I would not, since nothing contends yet.
2. **Edges inferred from declared accesses (recommended), or only explicit ones?** Inferred makes determinism a property of the
   declarations, at the price of writing them; explicit-only is simpler and any missed edge is a silent race that shows at
   some thread counts, which is exactly what ADR 002's rule is there to prevent.
3. **Cancellation by group (recommended), or a token for each job?** A group is a flag that streaming already has a place for
   (the ring); a token per job allows finer choice at the price of a shared object for each job, against S3's finding that
   per-job overhead is what to avoid.

## What the coding has to show

- **Tests:** each edge kind (read after write, write after read, write after write, readers together, forced to overlap with
  a `std::latch`); a backward edge refused; cancel before a job starts, while it runs and after it finished; a budget of zero
  still passes one item; an exhausted budget stays exhausted; a graph run twice; one run at a time asserted.
- **Golden and property:** random graphs with random declared accesses over shared buffers, run at 0, 1, 4 and 16 workers,
  must equal a plain model that runs the nodes in declaration order (S3's hashes, generalised), and a graph with a node
  that *lies* about its accesses must fail that comparison (a control that proves the comparison can see a race).
- **Numbers, Release:** the cost of a node (empty nodes, 0 to 16 workers) against `submit`'s 2 to 6 microseconds; S3's
  generate-then-mesh work as a graph of 8,712 chunks against S3's flat run (57.6 ms at 8 workers), to show the overhead is
  noise at the size of real jobs; the latency of a cancel; the cost of `exhausted()`.
- **A pass of deliberate breakages**, as for every piece, and ThreadSanitizer in CI as the real check of the atomics.

## What was written and measured (2026-10-21)

**Written:** `Jobs/Budget.hpp`; `JobGroup::cancel()`, `cancelled()` and `Stats::skipped`; `Jobs/TaskGraph.hpp` and
`Src/Jobs/TaskGraph.cpp`; `AssetDatabase::update(Budget)` with an owner-thread backlog, `stats().awaitingInstall`, the `install:`
line of the `assets` console status, the cvar `assets.install_budget_us` and `Application::tick()` passing it; spike S3 running
as a graph (a node per chunk, a node per column). Where the code differs from the sketch above: the accesses are `Access::read`
and `Access::write` (bare `read` and `write` are POSIX functions); a second `run` and a backward edge are `ENGINE_CHECK`s that
refuse and return, not asserts; `RunResult::skipped` counts every node that did not run.

**Tests:** 49 new CTest entries (1019 to 1068, Debug and Release all green): each edge kind and the edge rules; the forced
overlaps (readers together, independent nodes together, a writer never with another node that touches the key); a plain `int`
passed down a chain with no atomics of the test; a rerun, a recompile and a nested `parallelFor`; every kind of cancel (when no
run is going on, from a node, from another thread, after the last node started, with nodes already queued); the
random-graph property (60 seeds, random declared accesses over shared buffers, 0, 1, 4 and 16 workers, equal to the sequential
model, and a transitive-closure check that the edges order exactly the conflicts) with a node that lies as its control; the
budget at its edges; the backlog (order, a stale result, the manifest, `waitIdle`, `read`, destruction with results waiting).
The first 44 of the new tests ran 25 times each pinned to 2 processors and to 1: no failure (the last five came with the
mutation pass and were run in the full suites only).

**Mutation testing:** 93 deliberate breakages of the new code, **86 caught**. The first pass caught 72; 6 did not compile
under `-Werror` and were rewritten; 15 survived. Of those, one was a mutant that changed nothing (rewritten, then caught) and
seven showed **gaps in the tests, now closed**: an edge to the first number past the nodes, an edge added after a compile,
predecessors that must come sorted and once, a cancel with several nodes already queued, a node's priority reaching the pool, a
budget of nothing being spent on every read (a clock that ticks in 100 ns steps hid it from a single read), and a console line
with exactly one result waiting. An eighth gap showed when the six that did not compile were rewritten: the budget counting what
was taken from the queue and not what was installed (a stale result is the item a spent budget lets through). **The 7 left
cannot be told apart here:**
`combined.mode = it->mode` inside the branch where it already is `Write` (equivalent), the clock read that an unlimited budget
skips (equivalent, a cost only), the acquire and release order of the countdown (x86 and `-O0` make them no-ops: the Linux
ThreadSanitizer job is the real check, and it has not run on this code), the order of a skipped job's destruction and its
`finish` (visible only as a timing between two threads), the profiler zone `assets.update` (a label), `update()` before `scan()`
returning early (already in ADR 005's list), and the line in `Application::tick()` that passes the cvar's budget (glue: a test
would need a backlog built through the application's own workers).

**Numbers** (Release, Ryzen 7 7800X3D, 8 cores and 16 threads):

- **`Budget::exhausted()`** 26 ns (the clock read: `steady_clock::now()` is 24); an unlimited budget never reads it (0.00 ns).
- **A node costs about what a `submit` costs, and less when a worker makes it ready.** An empty node with no predecessors is
  `submit` plus about 5 ns (88 against 83 ns with no workers). A node that a finishing worker makes ready costs 97, 179, 194,
  264, 338, 358 and 345 ns at 0, 1, 2, 4, 8, 12 and 16 workers, against 83 to 6,336 ns for `submit` from one thread
  (2.2 microseconds at 8 workers, 6.3 at 12: the wake-up cost S3 already found).
- **S3 as a graph** (9,801 nodes, 75,272 edges; or 2,178 nodes and 9,409 edges, compiled in 2.2 ms): the same hashes at 0 to 16
  workers, and the same time as the flat run within about 2% (best of 30: 133.0 ms flat against 130.9 per chunk at 4 workers,
  83.4 against 81.5 at 8, 69.8 against 69.7 at 16, 9.1 times one thread).
- **Cancel.** A group with 100,000 queued jobs of 50 microseconds: 2.8 to 4.3 ms from `cancel()` to the return of `wait` at 1 to
  16 workers, 29 to 47 ns for each skipped job. A graph of 100,000 independent nodes: 6.7 to 19.8 ms, 73 to 201 ns for each node
  that was queued. The first version of the graph's cancel counted a skipped node's successors down and queued them to be
  dropped one by one, and **took 131 ms at 16 workers**; it now stops walking. (The canceller sleeps 2 ms, which on Windows is
  up to a timer tick: the cancel landed after 100 to 8,500 nodes had run.)
- **Install.** 3,000 imports finished and waiting: an install costs **1.25 microseconds** with no budget (3.75 ms for all; the
  call took 15.5 ms because the **manifest write, 11.75 ms for 3,000 assets, is in it**). In slices of 100 microseconds the
  3,000 took 20 frames, 0.75 microsecond an install, a frame at most 385 microseconds, and the last frame 11.4 ms: that is the
  manifest. **The budget bounded the installs and not that write**, so a burst of imports ended in one long frame (ADR 005
  measured 48 ms for 10,000 assets). The write is a job since 2026-10-21: see "The manifest write on a job" below.
- **Spike S3's golden entries** in Debug went from 44 s to 85 s (the graph is two more passes at each worker count), and the
  fused control, which runs `--no-graph`, takes 33 s; Release 5.7 s and 3.6 s. The pinned entry's `TIMEOUT` is 900 s now. CI's
  two-processor runners took five times this machine's time before the change, so about 425 s are expected there in Debug.

**Not verified:** anything on Linux beyond `clang -fsyntax-only` of every new and changed file (the graph and cancel tests are
the first of ThreadSanitizer's to see in CI), and the editor's use of any of it.

## The manifest write on a job (2026-10-21)

The follow-up that the install measurement asked for, written on the owner's "code it". It is **[P]** like the rest of this
record: the numbers below are a measurement on this machine, and the application has not run with it.

**What changed.** `AssetDatabase::update()` no longer writes the manifest inside the frame. When the imports have settled and
something changed it **copies what the manifest says** (`snapshotManifest()`, on the owner thread, outside the budget: the
table is the owner thread's alone, so the copy cannot move) and submits a **Background job**, `"assets manifest"`, on a
`JobGroup` of its own. The job sorts the copy by path, makes the text and writes the file through a temporary file renamed
over the old one (`writeManifestFile`, the same code and the same bytes as the synchronous `saveManifest`). The rules:

- **One write at a time**, since two would share the temporary file. A change that settles while one runs makes the manifest
  dirty again, and the next `update` that finds the write finished starts another, so the last state reaches the disk after at
  most two writes. The copy is made when the write starts, so what the file says is what had been installed at that moment.
- **A failure is said once, by the owner thread.** A job that fails stores its `Error` (a plain `std::optional` that only a
  failing job writes: the group's release and acquire order it with the owner's read) and the `update` that notices the end
  of the write logs it and clears it. The dirty flag was cleared when the write started, so a write that keeps failing is not
  tried again every frame, only after the next change, as before.
- **`saveManifest()` stays synchronous** (`collectGarbage` needs the file written before it runs) and first waits for a write in
  progress. `waitIdle()` waits for it too, so the file is there when it returns, as it always was. **The destructor waits for a
  started write** after the imports: it is finished, not dropped, because it carries what the last imports made. A manifest that
  was dirty and never started is not flushed at destruction (unchanged).
- `stats().manifestWriting`, and a `manifest: being written by a background job` line in the `assets` status, only while it runs.

**Measured** (Release, this machine, 3,000 and 10,000 `.json` assets with one dependency each, a throwaway program):

| | 3,000 | 10,000 |
|---|---|---|
| `update()` with no budget: all the installs and the copy | 2.2 ms | 7.8 ms |
| what `update()` did inside the frame before (`saveManifest()` on the calling thread) | 11.0 ms | 37.4 ms |
| the job: sort, text, file | 10.3 ms (3.4 µs an asset) | 33.2 ms |
| one worker, `update(100 µs)` frames until the write ended (140,078 and 66,630 of them: the 200 µs sleep asked between two was honoured as much less): frame p50 / p99 | 0.1 / 2.7 µs | 0.1 / 3.6 µs |
| the same run, the longest frame (imports included) | **0.71 ms** | **2.65 ms** |
| the write, beside those frames | 12.1 ms | 36.5 ms |

Before, the last frame of a burst of 3,000 imports took 11.4 ms. What is left in the frame is the copy: at most 0.24 and 0.27
microseconds an asset (the longest frame also holds up to 100 µs of installs; **which frame is the longest was not separated**),
8 to 18 times less than the stall it replaces. Making the records shared (`shared_ptr<const Record>`, about 15 sites in
`AssetDatabase.cpp`) would turn the copy into pointer copies; it is **not done**, and a measurement in a running frame should
decide whether 2.65 ms at 10,000 assets is worth it.

**Tests:** 10 new (`Tests/Assets/ManifestJobTests.cpp`) and four older ones changed to say where the job runs, 1157 CTest
entries in all (was 1147), Debug and Release green under `-Werror`. The pool has no workers in them, so only `runQueued()` (or
a wait) finishes the job and "started and not finished" is a state a test can stand in: the update that settles the imports
returns with no file; the job's label and priority (`runQueued(Normal)` leaves it queued); a change that settles while the
write is queued waits and is written by the next job; `saveManifest()`, `waitIdle()` and the destructor each wait for a queued
write; a failing job says nothing until the owner's `update` finds it, then once, and a later change writes again; a failed
`saveManifest()` returns its error and leaves the manifest dirty; the file is sorted by path though the table lists this
run's assets before the entries kept from the last run; the console line.

**Mutation testing:** 31 deliberate breakages of the new code, **30 caught and 1 equivalent**. The first pass (30 runs) caught
26: one did not compile under `-Werror` (rewritten, then caught), and **two were gaps in the tests**, now closed: nothing
checked that a failed `saveManifest()` returns its error or leaves the manifest dirty, and the `reset()` of the job's failure
survived because the job also stored an empty failure on success, which made it redundant (the job now stores a failure only,
and the owner clears it). **The 1 left cannot be told apart here:** the early return of `collectManifestWrite` when nothing is
writing, since what follows is a no-op then (a wait on an empty group and a flag that is already false).

**Not verified:** anything on Linux beyond `clang -fsyntax-only` of the changed files (the group's release and acquire around
`manifestFailure`, and the job's file calls, are for the ThreadSanitizer job to see in CI; the order of the acquire load of
`isDone()` is, like the countdown's, not something x86 can tell), a write that races a real-time file scanner (the write of
10,000 assets took 36.5 ms of wall time beside the frames, but a scanner's effect on it was not looked at), and the
application's own frame with the job running (`Application::tick()` calls `update` as before; no running program was
looked at). The profiler zone `assets.manifest_snapshot` is a label and was not mutated.

## Consequences and costs

- A graph's safety rests on its declarations; the golden comparison catches a lie only if a test exercises it.
- A budget makes "when does it appear" depend on the machine, which is visible in the frame and must never leak into the
  simulation; decision 4's rule is the whole defence, and a code review is the check.
- Cancellation adds one branch to the path every job takes.
