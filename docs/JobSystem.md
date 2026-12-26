# Job System

The job system spreads work across the machine's cores. A system with work that splits into independent pieces, such as posing many characters, hands the pieces to a pool of worker threads as *jobs*, and the thread that handed them over helps run them until they are done. The code is in `src/Pikzel/Core/`: `JobPool.h`, `JobGroup.h`, `ParallelFor.h` and `Async.h`.

Box3D's stepping and animation use the frame pool (see [Threading](Physics.md#threading) in Physics.md and [Threading](Animation.md#threading) in Animation.md); asset loading and compiling use the background pool (see [Threading](AssetSystem.md#threading) and [Compiling in parallel](AssetSystem.md#compiling-in-parallel) in AssetSystem.md). [Design decisions](#design-decisions) explains why the design is what it is rather than a library or fibers.

## Pieces

| | What it is | For |
|---|---|---|
| `JobPool` | A set of worker threads, each with its own deque of jobs | Owning the threads |
| `JobGroup` | A count of unfinished jobs plus the first exception any threw | Fork/join: run jobs, wait for all of them |
| `ParallelFor` | A function over `[0, count)` in ranges | The common case: the same work on many items |
| `Async` | One function, run on a worker, with a `std::future` for its result | Background work collected later |
| `Job` | `std::move_only_function<void()>` | One piece of work |

```cpp
// Every item processed, on every core; returns when all are done.
pk::ParallelFor(pool, items.size(), 16, [&](std::size_t begin, std::size_t end) {
   for (std::size_t i = begin; i < end; ++i) {
      Process(items[i]);
   }
});

// Jobs of different kinds, waited for together.
pk::JobGroup group(pool);
group.Run([&] { BuildA(a); });
group.Run([&] { BuildB(b); });
group.Wait();

// Background work with a result, collected later.
std::future<CompileResult> result = pk::Async(backgroundPool, [sources] { return CompileAll(sources); });
```

## Ownership

There is no global pool. A program makes the pools it needs and passes them, by reference, to what uses them, as it does with its `AssetManager`. An engine usually wants two pools of the same class:

- **A frame pool**, with a worker for each core but one (the main thread is the last), for work that must be done within the frame and is waited for: physics, animation.
- **A background pool**, with a few workers (two in the editor and `PikzelRun`), for work that is long or blocks on I/O, and that no frame waits for: loading, compiling. `PikzelAssetCompiler`, which does nothing else, compiles on a pool with a worker for each hardware thread but one.

Keeping them apart means a frame's work never queues behind a two-second compile, and a thread waiting for frame work never picks one up (see [Waiting helps](#waiting-helps)).

A pool must outlive every `JobGroup` made on it, so it is made before anything that runs jobs on it, and destroyed after. Its destructor asserts this.

## Work stealing

Each worker has a deque of jobs. A job submitted by a worker (a job starting others) goes on the back of that worker's own deque, and each worker takes its next job from the back of its own deque: newest first. That keeps a worker on data that is likely still in its cache, and finishes nested work before starting more, so the deques stay short. A worker with an empty deque steals from the *front* of another's: the oldest job there, which tends to be the start of a large piece of work, so one steal gives the thief plenty to do. Jobs submitted from threads that are not workers (the main thread, mostly) go on a shared queue, which workers look at before stealing.

Each deque is a `std::deque` guarded by a `std::mutex`. Its owner is almost the only thread that ever locks it, and an uncontended lock costs a few nanoseconds. Production schedulers often use a lock-free deque (Chase and Lev, 2005) that lets the owner push and pop without any lock, but its correctness rests on subtle memory ordering that is hard to read and harder to test. Since `ParallelFor` makes one job per worker rather than one per item, job counts stay in the hundreds per frame, where the locks do not show in a profile. If they ever do, a lock-free deque can replace the locked one without changing anything outside `JobPool.cpp`.

Idle workers sleep on a condition variable. Submitting a job wakes one; a worker that wakes and finds nothing simply sleeps again. The count of queued jobs is raised *before* a job is queued and lowered after it is taken, so it is never less than the jobs that can be taken, and a thread that sees it at zero, while holding the sleep mutex, can sleep without missing a job.

Workers do not spin before sleeping, as many schedulers do to avoid the operating system's wake-up latency. It was tried with Box3D's steps, spinning for 10, 50 and 200 microseconds, and made no measurable difference with a pool of 7 workers; with larger pools, the longer spins made steps slower, as spinning threads took cores from those doing the work.

## Waiting helps

`JobGroup::Wait` does not just sleep. While the group has unfinished jobs, the waiting thread takes queued jobs from the pool and runs them itself; only when nothing is left to take, and the group's last jobs are running on other threads, does it sleep, until one of them finishes the group or a new job is queued.

That has three consequences:

- **The waiting thread is never idle while there is work.** The main thread, waiting for a step's jobs, works on them too, so a pool of N workers runs N + 1 jobs at once.
- **Jobs can wait for jobs they started.** Even with a single worker, or none, the children run, because the waiter runs them. This is what Box3D requires of the task system it is given: its `finishTask` callback must block until a task is done, and its own scheduler runs other tasks while it waits, as this one does.
- **A wait may run unrelated jobs** from the same pool before returning. In a frame pool those are short. Work that is long or blocking belongs in the background pool, which frame waits never touch.

Fibers are the other way to stop a waiting job from wasting its thread: the job is parked with its stack and resumed later. [Design decisions](#design-decisions) explains why the engine does not use them; in short, helping gets most of the benefit for fork/join work without the platform code, thread-local storage problems and tooling trouble fibers bring.

A pool with no workers is valid and useful: every job runs on the thread that waits for it, in the order it was submitted. Tests use it, and so can a program that wants to run on one thread.

## ParallelFor

`ParallelFor(pool, count, grainSize, body)` calls `body(begin, end)` on ranges of `grainSize` indices that together cover `[0, count)` once each. The body takes ranges rather than single indices so that anything it sets up (scratch buffers, say) is set up once per range.

It does not make a job per range. It starts one job for each worker that can help (at most `GetConcurrency() − 1`, and no more than there are ranges, less one), and each of them, and the calling thread, claims the next range from a shared atomic counter until none are left. That is *dynamic* scheduling: a thread whose ranges are cheap claims more, so uneven work (characters with IK next to characters without) balances itself, and the number of jobs stays small however large `count` is. Box3D's own `b3ParallelFor` works the same way.

The grain size trades balance against overhead: each range costs an atomic increment and a call, so it should hold enough work to dwarf that. For work of a few microseconds per item, a grain of 1 to 16 is about right; for trivial items, hundreds.

## Exceptions

A job's exception is caught by the thread that ran it and kept in its group: the first one only, since later ones are usually the same failure seen again. `Wait` rethrows it once the group's jobs have all finished (the others still run to the end), and the group can be used again. `ParallelFor` rethrows the first exception from any range, the calling thread's included, once every range has run. `Async` keeps the exception in its future, which rethrows it from `get`. An exception never escapes a worker thread, which would end the program.

A group destroyed without `Wait`, or with an exception `Wait` has not rethrown, waits for its jobs and logs the exception rather than throwing from a destructor.

## Lifetime and shutdown

A `JobGroup`'s destructor waits for its jobs, as `std::jthread`'s destructor joins its thread. A function that starts jobs therefore cannot return, or unwind from an exception, while they run, so jobs may capture its locals by reference. That is *structured concurrency*: the jobs' lifetime is nested inside the scope that started them, and a whole class of dangling-reference bugs cannot be written.

A pool's destructor tells its workers to stop through their `std::stop_token`s, which wakes them, and joins them once each has finished the job it is running. Jobs still queued are destroyed without running: an `Async` future whose job never ran reports `std::future_errc::broken_promise`. Work that should stop early, such as a queue of loads when the asset manager goes away, is told to by its owner: the owner keeps a `std::stop_source`, its jobs capture the token and return at once if a stop is requested, and the owner's destructor requests the stop and then waits for its group. Cancellation belongs to the owner rather than to the pool. `AssetManager` works this way: its queued loads, on seeing the stop, mark their assets failed rather than loading them, since handles to them may outlive the manager.

## Rules for jobs

Breaking these deadlocks or races rather than failing cleanly, so they are worth knowing before writing a job:

1. **No blocking in frame jobs.** No file I/O, no `AssetHandle::Wait`, no `std::future::get`, no locks held for long. Work that blocks belongs in the background pool.
2. **No spin-waiting for another job.** The spinning thread may be the one that would have run that job, which then sits underneath the spinner on the same stack and never finishes. (Box3D's solver tasks spin on each other, which is safe only because their orchestrator is the thread that calls `b3World_Step`, which never runs them; so `b3World_Step` must not itself be called from a job.)
3. **Nothing that must run on the main thread:** managed scripts, GLFW, Dear ImGui, GPU submission.
4. **No structural changes to a scene while jobs read it:** no entities created or destroyed, no components added or removed. A job writes only to the items it was given. EnTT allows different threads to access different entities and components, as long as no storage changes shape.
5. **Logging is safe but unordered.** The loggers are thread-safe; messages from jobs come out in whatever order the jobs ran. Where order matters, collect messages per item and log them afterwards. For code that logs deep inside libraries of its own, such as an importer, a `Log::Capture` made at the top of the job holds back everything the thread logs, and `Log::Replay` logs it later, in whatever order the caller chooses; the asset database does this, so a parallel compile logs as a serial one would. A capture belongs to the thread that made it, so messages logged on threads the job starts itself (a parallel algorithm's) are not captured.

## Memory ordering

The scheduler's one piece of lock-free synchronisation is a group's count. Each job decrements it with *release* ordering when it finishes, and `Wait` reads it with *acquire* ordering, so when `Wait` sees zero, everything every job wrote is visible to the waiting thread. Results can be written to plain (non-atomic) variables by jobs and read after `Wait`, as the tests do. Everything else (the deques, the shared queue, sleeping) is protected by mutexes, whose lock and unlock give the same guarantee.

Once a job brings the count to zero, the waiter may return and destroy the group at any moment, so the job touches nothing of the group after the decrement: it reads the pool, which outlives the group, before decrementing, and wakes the waiters through it.

## Determinism

Which thread runs which job, and in what order, varies from run to run. Results need not, and for physics and animation must not. The rule that keeps them the same is: **a job writes only to the items it was given, reads only what nothing writes while the jobs run, and anything combined across items is combined afterwards, in a fixed order.** Floating-point results then cannot depend on scheduling, and a run on a pool with no workers matches a run with sixteen bit for bit. Box3D is deterministic across thread counts in the same way, given the same creation order of bodies, shapes and joints.

## Profiling

In a profiling build (see [Profiling.md](Profiling.md)), each worker thread is named after its pool and number ("Frame worker 3"), and `JobGroup::Wait` (and so `ParallelFor`) has a `Wait for jobs` zone on the waiting thread: zones nested inside it are jobs the waiter ran while helping, and gaps in it are time it slept while other threads finished. The scheduler adds no zone for each job, as only the code submitting a job knows a meaningful name for it; jobs put a `PKZL_PROFILE_SCOPE` in their own body, and it then shows on whichever thread ran them.

## Example

`examples/HelloJobs` is a console program (no window or GPU) that walks through the pieces:

- `ParallelFor` rendering a Mandelbrot set, a row per item, on pools of 0 to 31 workers. Rows crossing the set cost far more than others, which the dynamic ranges balance. The image's checksum is the same for every pool size.
- A merge sort built from nested `JobGroup`s. Each level forks a job for one half, sorts the other half itself, then waits. It finishes even with one worker, because waiting threads help.
- `Async` on a background pool while "frames" keep running on the frame pool, polling the future between them.
- Exceptions reaching `JobGroup::Wait` and `std::future::get`.

In a release build on a CPU with 32 hardware threads, the Mandelbrot set took 330 ms on one thread and 15 ms with 31 workers, about 22 times faster. The merge sort was about 5.6 times faster than `std::sort`, limited by its final merges, which each run on one thread. Frames kept a steady 1 ms or so while the background pool worked.

## Design decisions

The choices behind the design, and what was weighed against them.

**Our own scheduler rather than a library.** enkiTS (a small C++11 scheduler with ranged task sets, pinned tasks and helping waits) does almost exactly what the engine needs, and is the fallback if this one proves troublesome: the API could stay, with enkiTS behind it. Taskflow is graph-first and heavily templated; oneTBB is a large binary dependency that hides everything; C++26's `std::execution` was not in the MSVC standard library when this was written, and its sender/receiver model is hard to study. The scheduler is a few hundred lines, and how work is queued and stolen, how a thread waits without wasting itself, and how exceptions and shutdown work are exactly what someone reading an engine wants to see.

**A deque per worker, each behind a mutex.** One shared queue is simpler, but every submission and take contends on one lock, and jobs lose locality. Lock-free Chase–Lev deques remove even the owner's lock, at the cost of memory-ordering code that is hard to get right and harder to test. Locked deques show work stealing, the technique real schedulers use, with structures a reader can reason about (see [Work stealing](#work-stealing)).

**`std::move_only_function<void()>` as the job type.** `std::function` cannot hold move-only captures such as a `std::packaged_task`. A hand-written fixed-size callable never allocates, but is the template machinery the engine avoids, and fails for large captures. Allocation is rare anyway: `ParallelFor` makes one job per worker, and Box3D's tasks capture two pointers.

**Counters, not task graphs.** A `JobGroup` is a counter plus the first exception, the scheme Naughty Dog described in "Parallelizing the Naughty Dog Engine Using Fibers" (GDC 2015). Fork/join, which is all physics, animation and compiling need, is a counter. Explicit task graphs (Taskflow, Unreal's task graph) express arbitrary dependencies, but are a framework in their own right, and `World`'s steps are a sequence with no graph to express. A graph can be built from groups if overlapping steps ever needs one.

**No fibers.** Naughty Dog's engine parks a waiting job, with its stack, so waiting never blocks a thread. Fibers need platform code (`SwitchToFiber` on Windows, `ucontext` or assembly elsewhere); they break thread-local storage, as a fiber can resume on another thread (MSVC needs `/GT` to stop caching thread-local addresses), and locks, which must be unlocked on the thread that locked them; debuggers show parked stacks poorly; and Tracy needs a call around every switch. A wait that helps gets most of the benefit for fork/join work (see [Waiting helps](#waiting-helps)); what fibers add matters only for deep chains of waits the engine does not have.

**Two pools rather than priorities.** Frame work is short and waited for; background work is long and may block on I/O. Sharing workers would let a frame's `ParallelFor` find every worker reading files, and a frame wait help with a two-second compile. Two pools of the same class are the one priority distinction the engine needs, so jobs within a pool have none. The cores are slightly oversubscribed while background work runs, which is acceptable as background threads mostly wait on I/O.

**No main-thread queue.** Work that must run on the main thread (scripts, GLFW, ImGui, GPU submission) is not given to the job system at all. The main thread is not a worker: it takes part only when it waits, which is why a frame pool has one worker fewer than the hardware has threads. Background results come back to it as futures, or as a compile it collects between frames, which it polls.

**Steps stay sequential.** `World`'s steps (gameplay, animation, root motion, physics, late gameplay, transforms) run one after another, each parallel inside. Overlapping them, or simulating frame N+1 while frame N is drawn, would use the cores better, but needs shared state double-buffered and makes the frame much harder to follow.

**Script builds keep their own thread.** `ScriptBuilder` stays on `std::async`: a build waits seconds for an external `dotnet` process, and on the background pool it would hold one of two workers, delaying asset loads behind it.

**No spinning before sleeping** (see [Work stealing](#work-stealing)).

### Not done yet

Left until a profile asks for them:

- **A frame pool sized to the performance cores.** On a CPU with 8 performance and 16 efficiency cores, Box3D steps a little slower with the full 31-worker pool than with 7, as free workers on efficiency cores pick up its tasks (see [Threading](Physics.md#threading)), while animation gains from every core. Telling the cores apart needs platform code.
- **Lower OS priority for background workers** (`SetThreadPriority`, `pthread_setschedparam`).
- **Lock-free deques**, if Tracy shows the deques' locks.
- **Moving the importers' image decoding onto the pool.** They use `std::execution::par`, which runs on the standard library's own threads.
- **Parallel command recording in the renderer**, once it is CPU-bound: a command allocator per thread and frame in flight, and a `ParallelFor` over passes.
- **Character movers in parallel.** They query the world one at a time before each step.

## Testing

`tests/Core/JobPoolTests.cpp` tests, on pools of no workers, one and several:

- that `ParallelFor` visits every index exactly once, in ranges of the grain size, for counts from 0 to 100,000;
- that a group's jobs have all run, and their writes are visible, when `Wait` returns, and that a group can be used again;
- that a pool with no workers runs jobs in submission order on the waiting thread;
- that jobs waiting for jobs they started (three levels deep) finish with one worker or none, where only helping lets them;
- a stress test of many tiny jobs starting more jobs, repeated, to shake out races in queuing, stealing and sleeping;
- that exceptions reach `Wait`, `ParallelFor` and `Async`'s futures, and that a group destroyed without `Wait` does not throw;
- that destroying a pool with background jobs queued finishes the running job and abandons the rest without hanging.

A scheduler bug usually shows as a deadlock, which would hang `ctest` rather than fail it, so the `[jobs]` tests are discovered separately and given a 60-second CTest timeout. ThreadSanitizer would catch races these tests can miss, but MSVC has no ThreadSanitizer, nor does clang-cl on Windows; a Linux build, if the engine gains one, should run these tests under it.
