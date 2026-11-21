# Job System Plan

A plan for giving the engine a job system: a set of worker threads that the runtime's systems hand work to, so that a frame's work spreads across the machine's cores. It is a plan, not a description of the code: once the scheduler lands, its design moves into a `JobSystem.md` beside [Profiling.md](Profiling.md), each consumer's part moves into its own subsystem's document ([Physics.md](Physics.md), [Animation.md](Animation.md), [AssetSystem.md](AssetSystem.md)), and this file goes once the plan is done or abandoned.

## Why now

Everything in a frame runs on one thread today. `World::Update` runs its steps one after another, `AnimationSystem::Update` poses characters one at a time, and Box3D steps on the calling thread. Three items on the roadmap need more than one core: multithreaded physics stepping (which ragdolls, the next item after this, will lean on, as each ragdoll is a dozen bodies and joints), multithreaded animation evaluation, and compiling assets in parallel. Each would otherwise make its own threads, as `AssetManager` and `ScriptBuilder` already have, and the machine would end up with several pools that know nothing of each other. A job system is the one place where work is shared out, measured and shut down.

## What the code needs

Surveyed on 2026-11-21. Each candidate consumer, what it does now, and the shape of parallelism it needs.

| Consumer | Today | Shape | Notes |
|---|---|---|---|
| Box3D stepping (`PhysicsWorld`) | `b3World_Step` on the calling thread; `b3WorldDef::enqueueTask`/`finishTask` unset | Fork/join, driven by Box3D | Box3D enqueues tasks and blocks on each in `finishTask`. Needs a handle per task and a wait that helps. |
| Animation (`AnimationSystem::Update`) | One `Each<Animator>` loop | Parallel-for over characters | Characters are independent, but the loop fills shared caches lazily. Needs restructuring first (see [Animation](#animation)). |
| Asset loading (`AssetManager`) | Two loader `std::jthread`s of its own, a mutex-guarded queue of `weak_ptr` slots | Long-running background work, I/O-bound | Already correct and documented as waiting for a job system. Must never compete with frame work for a frame worker. |
| Asset compiling (`AssetDatabase::CompileStale`, `PikzelAssetCompiler`) | Serial over sources, blocking the editor's main thread | Parallel-for over sources, each a long job with I/O; nested parallel-for inside a model (textures) | `AssetDatabase` is not thread-safe; `CompileSource` mixes pure work with updates to the database (see [Asset compiling](#asset-compiling)). |
| Script builds (`ScriptBuilder`) | `std::async`, one build at a time, polled with `TakeResult` | One background task with a result | Blocks a thread for seconds on an external `dotnet` process. Best left as it is (see [Script builds](#script-builds)). |
| `World` frame phases | Steps run in order, each reading what the one before wrote | Sequential phases, each internally parallel | The order does not change; phases do not overlap (see [The frame](#the-frame)). |
| Renderer command recording | One command list, recorded on the main thread | Parallel-for over passes or draw ranges; frame-pipelined later | Out of scope (see [Not in this plan](#not-in-this-plan)). |

Some findings that shape the design:

- **Box3D's contract.** `finishTask` "must block until the task has completed", and Box3D's header warns that a job system which cannot park a job's stack should not call `b3World_Step` from inside a job, because a job that blocks on its own sub-jobs without running other work can deadlock. Box3D's own scheduler runs other pending tasks while it waits. So the scheduler's wait must *help*: run queued jobs until what it waits on is done. Box3D also copes with tasks that run late, out of order, on fewer threads than it asked for, or immediately inside `enqueueTask` (the thread calling `b3World_Step` always takes part as worker 0). It enqueues at most `B3_MAX_TASKS` (256) tasks a step and uses at most `B3_MAX_WORKERS` (32) workers.
- **Box3D's solver tasks spin.** `b3SolverTask` workers spin-wait for the orchestrator to advance solver stages. That is safe only while the orchestrator is a thread that never runs them: the thread in `b3World_Step`. So `b3World_Step` stays on the thread that calls `World::Update`, never inside a job.
- **Box3D task names are short-lived.** The name passed to `enqueueTask` for solver tasks is a stack buffer (`"solve[%d]"`), so a job must copy it, not keep the pointer.
- **Box3D is deterministic across thread counts.** Its documentation says a simulation on two threads matches one on eight, given the same creation order of bodies, shapes and joints. `PhysicsWorld` creates them in the scene's order already.
- **The animation loop is not ready to run in parallel.** It loads assets on first request (`RequestSkeleton`, `RequestClip`, `RequestGraph`, `RequestMask`), retargets clips and resolves masks and IK chains into shared maps on first use, creates graph instances in `m_GraphPlayers`, reuses member scratch buffers (`m_LocalPose`, `m_CrossedEvents`, `m_GraphClips`, `m_GraphMasks`, `m_GraphTargets`), and reports each problem once through shared sets. All of that must happen before the parallel part, or per job.
- **`AssetHandle::Wait` blocks the thread** on an atomic. It is called from the main thread (`World::SetScene`), which is fine; called inside a frame job, it would take a worker out of the pool for the length of a file read.
- **Main-thread affinity exists already.** `ScriptHost` asserts it is used from its owner thread; GLFW's event handling, Dear ImGui and the device's queue submission are main-thread as well.
- **Logging is thread-safe.** The loggers share one `stdout_color_sink_mt`.

## The frame

`World`'s steps keep their order and stay sequential, each one finishing before the next starts: gameplay, animation, root motion, physics, late gameplay, transforms. What changes is *inside* a step: animation spreads its characters over the workers, physics hands Box3D the workers. The thread calling `World::Update` (the main thread) starts each step's work and helps with it until it is done, so a step costs what its work costs divided across the cores, plus a small fork/join overhead, and the code reads in the same order it runs.

Overlapping steps (posing next frame's characters while physics runs, or simulating frame N+1 while frame N is drawn) would use the cores better, but needs every piece of shared state double-buffered and makes the frame much harder to follow. It is not needed yet, and not in this plan.

## Options

### Library or our own

| | What it is | For | Against |
|---|---|---|---|
| **enkiTS** | Small C++11 task scheduler (Doug Binks): task sets over ranges, pinned tasks for specific threads, priorities, dependencies, waits that help | Tiny, proven in games, does almost exactly what this plan asks | It *is* the part worth studying; the engine would wrap it rather than show it |
| **Taskflow** | Header-only task graph library with a work-stealing executor | Expressive graphs, good performance | Heavy template machinery, graph-first API where the engine needs fork/join; much more than needed |
| **oneTBB** | Intel's industrial library: `task_group`, `parallel_for`, arenas, concurrent containers | The most mature option | Large binary dependency, its own allocator and arena model; hides everything |
| **`std::execution`** (C++26) | Senders and receivers; a system thread pool scheduler was added late in the C++26 cycle | Standard | Not in the MSVC standard library the engine builds with when this was written; the model is heavily templated and hard to study; the reference implementation (NVIDIA's stdexec) would be a new dependency |
| **Our own** | A few hundred lines in `Core` | Shows the techniques (work stealing, helping waits, fork/join counters); fits the engine's exact needs; no dependency | We own its bugs; it must be tested properly |

**Recommended: our own.** AGENTS.md asks for custom implementations where they have educational value, and a job scheduler is one of the clearest examples of engine technology people want to read: how work is queued and stolen, how a thread waits without wasting itself, how exceptions and shutdown work. The engine's needs are small and concrete (fork/join for Box3D, parallel-for, background tasks), so the scheduler stays small. enkiTS is the fallback: it matches this design closely, so if our own proves troublesome, the API below can be kept and enkiTS put behind it.

### Queues: one shared queue or a deque per worker

- **One shared queue** (a mutex and a `std::deque`): the simplest pool. Every submission and every take goes through one lock, which becomes contended once jobs are small and threads many, and jobs run in submission order with no locality.
- **A deque per worker, with stealing:** a worker pushes jobs it creates onto the back of its own deque and pops from the back (most recent first, while its data is still in cache, and keeping nested fork/join from growing without bound), and a worker with nothing to do steals from the front of another's (the oldest, usually largest, piece of work). Each deque's lock is almost always taken only by its owner, so it costs little. Jobs submitted from threads that are not workers (the main thread) go to a shared *injection* queue, which workers check before stealing.
- **Lock-free deques** (Chase–Lev) remove even the owner's lock, at the cost of subtle memory-ordering code that is easy to get wrong and hard to test.

**Recommended: a deque per worker with stealing, each deque guarded by a `std::mutex`.** It demonstrates work stealing, which is the technique real schedulers use, while every structure stays a standard container behind a lock that a reader can reason about. A lock-free deque can replace a locked one later, behind the same interface, if Tracy shows the locks matter. Because parallel-for hands out ranges rather than one job per item (see [Parallel-for](#parallel-for)), job counts stay in the hundreds per frame, not tens of thousands, so the locks should not matter.

### Jobs: `std::function` or a fixed-size callable

- `std::function<void()>` is copyable, so it cannot hold move-only captures (a `std::packaged_task`, a `std::unique_ptr`), and allocates for large captures.
- A custom fixed-size callable (an inline buffer of, say, 64 bytes, with type-erasure written by hand) never allocates, but is exactly the kind of template machinery AGENTS.md asks us to avoid, and fails to compile (or must fall back to the heap) for larger captures.
- C++23's `std::move_only_function<void()>` holds move-only captures and has a small-buffer optimisation of its own.

**Recommended: `std::move_only_function<void()>`.** It is standard, needs no explanation beyond the standard's, and allocation is rare: parallel-for makes one job per worker rather than one per item, and Box3D's tasks capture two pointers. If Tracy's memory profiling ever shows job allocation mattering, a fixed-size callable can be introduced then.

### Dependencies: counters or task graphs

- **Counters** (Naughty Dog's "Parallelizing the Naughty Dog Engine Using Fibers", GDC 2015): jobs are submitted against a counter, which each one decrements as it finishes; anything that needs them done waits until the counter reaches zero. Fork/join, which is all Box3D, animation and compiling need, is a counter.
- **Explicit task graphs** (Taskflow, Unreal's task graph): nodes and edges declared up front, then run. They express arbitrary dependencies and let the scheduler start work the moment its inputs are ready, but they are a framework in their own right, and the engine has no graph of dependencies to express yet: `World`'s steps are a sequence.

**Recommended: counters, as a `JobGroup`.** A group is a counter plus the first exception thrown by its jobs. A graph can be built from groups later, if overlapping steps ever needs one.

The group's destructor waits for its jobs, as `std::jthread`'s destructor joins its thread. Jobs then can capture locals by reference without the risk of the locals going first: a function that starts jobs cannot return before they finish. That is *structured* concurrency, and it makes most lifetime bugs impossible to write.

### Fibers

Naughty Dog's engine runs jobs on fibers: a job that waits is parked, with its stack, and the thread picks up another job, resuming the parked one when its counter reaches zero. Waiting never blocks a thread and never nests stacks.

**Recommended: no fibers.** They cost more than they give here:

- **Platform code.** Windows has `ConvertThreadToFiber`/`SwitchToFiber`; elsewhere it is `ucontext` (deprecated) or hand-written assembly. The engine has avoided platform code wherever the standard library suffices.
- **Thread-local storage breaks.** A fiber can resume on another thread, so anything thread-local (the CRT's `errno`, spdlog's and Tracy's internals, our own) may change under it. Compilers cache thread-local addresses across calls, which MSVC only avoids with `/GT` (fiber-safe optimisations).
- **Locks break.** A `std::mutex` locked before a switch must be unlocked on the thread that locked it.
- **Tools struggle.** Debuggers show parked stacks poorly, and Tracy needs `TracyFiberEnter`/`TracyFiberLeave` around every switch to keep zones on the right timeline.
- **The benefit is mostly available without them.** A wait that helps (below) keeps the waiting thread busy, which is what fibers buy for fork/join workloads. What fibers add is that a job can wait in the middle without its stack sitting under another job's, which matters for deep chains of waits the engine does not have.

### Waiting threads help

A thread that waits on a group runs queued jobs from the same pool until the group is done, then returns. It is what makes Box3D's blocking `finishTask` safe and what lets the main thread contribute to every step. Its costs, and the rules that contain them:

- **Unrelated work can delay the wait.** A helping thread may pick up a job from another group, and return a little later than it could have. Frame work is short and comes in phases, so within the frame pool this is small. Long or blocking work goes to a separate pool (below), which frame waits never help with.
- **Stacks nest.** A helped job that itself waits helps in turn. Depth is bounded by how deeply jobs nest groups, which in the engine is two or three levels.
- **A job must never spin-wait for another job.** Helping can put the job being spun on *under* the spinner, on the same stack, where it can never finish. Box3D's solver tasks spin, which is safe only because their orchestrator is the thread in `b3World_Step`, which never runs them (see [What the code needs](#what-the-code-needs)).

### Main-thread affinity

Work that must run on the main thread (managed scripts, GLFW, ImGui, queue submission) simply is not given to the job system: jobs are for the pure computation inside a step. The main thread is not a worker; it takes part only when it waits, and so the pool's workers number one less than the cores. There is no queue for "run this on the main thread"; background results come back as `std::future`s the main thread polls between frames, as `ScriptBuilder` does already.

### Background work and frame work

Frame work is short, must finish this frame, and is waited for. Background work (loading, compiling) is long, may block on I/O, and is never waited for by a frame. If they shared workers, a frame's parallel-for could find every worker busy reading files, and a frame wait could help with a two-second compile.

**Recommended: two pools of the same class.** A *frame* pool of `hardware_concurrency − 1` workers, and a *background* pool of a few (two by default). The cores are slightly oversubscribed while background work runs, which is acceptable: the background threads are mostly waiting on I/O, and their OS priority can be lowered (see [Open decisions](#open-decisions)).

### Priorities

Within a pool, jobs have no priority: frame work all has to finish by the end of its step anyway, and the split into two pools is the one priority distinction the engine needs now. Box3D's critical path (its orchestrator) runs on the main thread regardless. Priorities can be added if a profile shows a critical path being starved.

## The proposed API

Everything is in `namespace Pikzel`, under `src/Pikzel/Core/`, and, like the rest of Core, includes nothing outside Core. Names follow AGENTS.md.

### `Core/JobPool.h`

```cpp
#pragma once

#include <atomic>
#include <cstdint>
#include <exception>
#include <functional>
#include <future>
#include <mutex>
#include <stop_token>
#include <string>
#include <thread>
#include <type_traits>
#include <vector>

namespace Pikzel {

using Job = std::move_only_function<void()>;

struct JobPoolSettings {
   // Threads are named "<name> <index>" in the profiler, such as "Frame worker 3".
   std::string name = "Worker";
   // Worker threads. With none, every job runs on the thread that waits for it, in the order it
   // was submitted: for tests, and for programs that want one thread.
   uint32_t threadCount = 0;
};

// A set of worker threads that run jobs (see docs/JobSystem.md).
//
// Each worker has a deque of jobs. A job submitted from a worker goes on the back of its own
// deque, and workers take from the back of their own (newest first) and steal from the front of
// others' (oldest first). Jobs submitted from other threads go on a shared queue, which workers
// check before stealing. Idle workers sleep until there is work.
//
// Jobs are submitted through a JobGroup (or ParallelFor, or Async), never on their own, so that
// something always knows when they are done.
class JobPool {
public:
   explicit JobPool(const JobPoolSettings& settings);
   // Asserts that no group has jobs outstanding, abandons queued jobs (an Async future reports
   // std::future_errc::broken_promise), and stops and joins the workers.
   ~JobPool();

   // Workers refer to the pool, so it stays where it is.
   JobPool(const JobPool&) = delete;
   JobPool& operator=(const JobPool&) = delete;
   JobPool(JobPool&&) = delete;
   JobPool& operator=(JobPool&&) = delete;

   uint32_t GetThreadCount() const;
   // How many threads can run this pool's jobs at once: the workers, plus the thread waiting.
   uint32_t GetConcurrency() const;

   // Runs function on a worker and returns a future for its result, or its exception. For
   // background work whose result is collected later, such as a compile.
   template<typename Function>
   auto Async(Function function) -> std::future<std::invoke_result_t<Function&>>;

private:
   friend class JobGroup;

   void Submit(Job job);
   // Runs one queued job on the calling thread, if there is one. For waits that help.
   bool TryRunJob();
   void RunWorker(std::stop_token stopToken, uint32_t index);

   struct Worker;   // a mutex-guarded std::deque<Job>
   std::vector<std::unique_ptr<Worker>> m_Workers;
   // ... the injection queue, a count of queued jobs, and a condition variable workers sleep on ...
   // Last, so that the threads are stopped and joined before anything they use is destroyed.
   std::vector<std::jthread> m_Threads;
};

}
```

A thread finds its own deque through one `thread_local` pointer, set when a worker starts. That is the only thread-local state, and it identifies the thread rather than holding engine state; there is no global accessor for a pool.

### `Core/JobGroup.h`

```cpp
// Jobs that are waited for together: a counter of jobs not yet finished, and the first exception
// any of them threw.
//
// Wait runs the pool's queued jobs on the calling thread until the group's are done, rather than
// sleeping, so a thread that waits still works (see "Waiting threads help" in docs/JobSystem.md).
// The destructor waits too, so jobs may capture the locals of the function that started them.
//
//    JobGroup group(pool);
//    for (Chunk& chunk : chunks) {
//       group.Run([&chunk] { Process(chunk); });
//    }
//    group.Wait();
class JobGroup {
public:
   explicit JobGroup(JobPool& pool);
   // Waits for the group's jobs. An exception that Wait did not rethrow is logged, not thrown.
   ~JobGroup();

   JobGroup(const JobGroup&) = delete;
   JobGroup& operator=(const JobGroup&) = delete;

   void Run(Job job);
   // Returns once every job run so far has finished. Rethrows the first exception a job threw;
   // the group's other jobs still run to the end.
   void Wait();
   bool IsDone() const;

private:
   JobPool& m_Pool;
   std::atomic<uint32_t> m_PendingCount = 0;
   std::mutex m_ExceptionMutex;
   std::exception_ptr m_Exception;
};
```

Each job decrements the counter with release ordering when it finishes, and `Wait` reads it with acquire ordering, so everything a job wrote is visible to the thread whose `Wait` returned: the same pairing `AssetManager`'s slot status uses. When there is nothing left to help with but jobs are still running on other threads, `Wait` sleeps on the counter (`std::atomic::wait`), and the job that brings it to zero wakes it.

### `Core/ParallelFor.h`

```cpp
// Calls body(begin, end) on disjoint ranges that together cover [0, count), on the pool's
// workers and the calling thread, and returns when every range is done. Ranges are at least
// grainSize long (but the last). Rethrows the first exception body threw.
//
// The body gets ranges rather than single indices, so that per-range setup (scratch buffers)
// happens once per range rather than once per item.
template<typename Body>
void ParallelFor(JobPool& pool, std::size_t count, std::size_t grainSize, Body&& body);
```

Rather than one job per range, it starts one job per worker that can help (at most `GetConcurrency() − 1`, and no more than there are ranges), and the caller runs the same loop: each claims the next range from a shared atomic counter until none are left. That is dynamic scheduling, as Box3D's own `b3ParallelFor` does: a thread that gets cheap items takes more of them, so uneven work (characters with and without IK) balances itself, and job count stays small however large `count` is. Which thread runs which range varies from run to run; results do not, as long as the body writes only to its own items (see [Determinism](#determinism)).

### Ownership and lifetime

There is no global job system. Each program owns the pools it needs, as it owns its `AssetManager`, and passes them by reference to what uses them:

```cpp
// PikzelRun, simplified. Declared first, so destroyed last: everything below may have jobs in it.
pk::JobPool framePool({.name = "Frame worker", .threadCount = std::max(1u, std::thread::hardware_concurrency()) - 1});
pk::JobPool backgroundPool({.name = "Background worker", .threadCount = 2});
pk::AssetManager assets({.directory = ...}, backgroundPool);
pk::World world(assets, framePool, actions);
```

- `World` takes the frame pool and gives it to `AnimationSystem` and `PhysicsWorld`. The editor's preview worlds share the editor's frame pool.
- `AssetManager` takes the background pool.
- `PikzelAssetCompiler` makes one pool, sized to the machine, for compiling.
- Tests make pools with no threads (everything runs, in order, on the test's thread) or with a few, to test the threaded paths.
- Member order matters in the classes that own pools (`Editor`): pools are declared before anything that submits to them. The pool's destructor asserts that no group is outstanding, which catches a wrong order in debug builds.

When there are more engine-wide services to share than two pools and an asset manager, an aggregate that owns them (an `Engine` or `Runtime` object) may be worth having. Not before.

### Shutdown

A `JobGroup` cannot outlive its waiting, so frame work is always finished before anything it uses goes. Background work is different: an `AssetManager` going away should not wait for every queued load. The pattern is the one it uses now, built from standard parts: the owner holds a `std::stop_source`, jobs capture its token and return at once if a stop was requested, and the owner's destructor requests the stop and then waits for its `JobGroup`. Cancellation is the owner's, through `std::stop_token`, rather than a feature of the pool. The pool itself stops its `std::jthread`s through their own stop tokens.

### Exceptions

A job's exception is caught by the thread that ran it and kept in its group (the first one only; later ones are dropped, as they are usually the same failure seen again), and rethrown from `Wait`. `Async` stores it in the future, which rethrows from `get`. An exception never escapes a worker thread, which would call `std::terminate`. Box3D's tasks are C and do not throw.

### Rules for jobs

Worth stating in `JobSystem.md` and at the top of `JobGroup.h`, since breaking them deadlocks or races rather than failing cleanly:

1. **No blocking in frame jobs**: no file I/O, no `AssetHandle::Wait`, no `std::future::get`, no long-held locks. Work that blocks belongs in the background pool.
2. **No spin-waiting for other jobs** (see [Waiting threads help](#waiting-threads-help)).
3. **Nothing with main-thread affinity**: no managed code, GLFW, ImGui or GPU submission.
4. **No structural changes to a scene**: no entities created or destroyed, no components added or removed, while jobs read it. A job writes only to the components of the items it was given. EnTT allows concurrent access to different components and entities as long as no storage changes shape.
5. **Logging is allowed but unordered.** Where order matters (a test matching log output, or a warning reported once), collect messages per item and log them after the parallel part.

## Consumers

### Physics

`PhysicsWorld::Impl::Create` sets `worldDef.workerCount` to the frame pool's concurrency (at most `B3_MAX_WORKERS`), and points `enqueueTask` and `finishTask` at two functions:

```cpp
// One group per Box3D task, reused every step: Box3D enqueues at most B3_MAX_TASKS a step.
struct PhysicsTasks {
   explicit PhysicsTasks(JobPool& pool);
   std::vector<std::unique_ptr<JobGroup>> groups;
   uint32_t count = 0;   // reset after each b3World_Step
};


void* EnqueuePhysicsTask(b3TaskCallback* task, void* taskContext, void* userContext, const char* taskName) {
   PhysicsTasks& tasks = *static_cast<PhysicsTasks*>(userContext);
   JobGroup& group = *tasks.groups[tasks.count++];
   // The name may be a buffer on Box3D's stack, so it is copied.
   std::array<char, 32> name{};
   std::strncpy(name.data(), taskName, name.size() - 1);
   group.Run([task, taskContext, name] {
      PKZL_PROFILE_SCOPE("Physics task");
      PKZL_PROFILE_ZONE_TEXT("{}", name.data());
      task(taskContext);
   });
   return &group;
}


void FinishPhysicsTask(void* userTask, void*) {
   static_cast<JobGroup*>(userTask)->Wait();
}
```

With a pool of no threads, `workerCount` stays 1 and no hooks are set, so Box3D runs exactly as it does now. `PhysicsWorld`'s interface does not change, as [Physics.md](Physics.md#threading) promised. `b3World_Step` keeps running on the thread that calls `World::Update`.

### Animation

The loop splits in three:

1. **Gather (serial).** One pass over the Animators does everything that touches shared state: requests skeletons, clips, graphs and masks; retargets clips on first play; resolves masks and IK chains; creates, replaces and carries over graph instances; reports problems once. It produces a list of work items, each holding the entities, components, skeleton, graph instance and resolved clips, masks and chains that one character needs.
2. **Evaluate (parallel-for over the items).** Each item advances its clip or graph, converts its IK targets (reading other entities' `Transform`s, which nothing writes during this step), evaluates its pose and takes it to model space, writing only its own `Animator`, `SkeletonPose` and graph instance. Scratch buffers (the local pose, crossed events, the graph's clip, mask and target lists) are allocated once per range, replacing the members that hold them now.
3. **Finish (serial).** Graph instances no Animator played are dropped, and sockets updated, as now.

`ApplyRootMotion` stays serial: it walks hierarchies whose Transforms it may be writing, and is cheap. The gather step costs a pass over the Animators, which is small next to sampling and blending; the profile will show whether it matters.

### Asset loading

`AssetManager`'s loader threads go. `Load` submits a job to the background pool that holds the slot's `weak_ptr` and the directory by value, skips the load if the slot has expired (as now) or the manager is stopping, and otherwise loads it. The manager holds a `JobGroup` for its loads and a `std::stop_source` (see [Shutdown](#shutdown)). Its interface does not change. The `Assets queued` plot goes with the loader threads, unless a plot of the background pool's queue replaces it.

### Asset compiling

`CompileSource` does pure work (reading a source, importing it, writing compiled files under ids nobody else writes) and then updates the database (the source's state, error, settings and assets, the result's counts and changed ids, the import record). Those split into an `ImportSource` that takes what it needs by value and returns an outcome, and a serial `CommitSource` that applies it. `CompileStale` and `CompileAll` then import every stale source in parallel and commit them in the database's order, so results and logs come out the same however the imports interleave. Within a model, decoding and mipmapping textures is a nested parallel-for.

Imports read files and run for seconds, so they are background work. `PikzelAssetCompiler` sizes its pool to the machine. In the editor, compiling stays blocking at first (still on the main thread's wait, but spread across the background pool), and becomes non-blocking (the editor keeps drawing, collects the outcome from a future and commits it between frames) as a later step, since the database must then refuse edits to sources being compiled.

### Script builds

`ScriptBuilder` stays on `std::async`. A build spends seconds waiting for an external `dotnet` process; on the background pool it would hold one of two workers for all that time and delay asset loads behind it. A thread of its own is the right tool for one blocking task, which is what its comment already says.

## Profiling

- **Thread names.** Each worker calls `PKZL_PROFILE_THREAD_NAME` with its pool's name and index ("Frame worker 3", "Background worker 1"), so Tracy shows one labelled row per worker, as it does for the asset loaders now.
- **Zones per job.** The scheduler adds no zone per job: a zone needs a static name, which only the code submitting the job has, and an anonymous "Job" zone on every job adds clutter without information. Jobs put a `PKZL_PROFILE_SCOPE` in their own body (Box3D's tasks are labelled with their task name as zone text, above). `ParallelFor` takes no name; its body's zone shows on every thread that ran a range.
- **Waits.** `JobGroup::Wait` has a `Wait for jobs` zone, so time spent helping (zones nested inside it) and time spent idle (the zone with nothing inside) are both visible on the waiting thread.
- **Plots.** None yet (see [Rollout](#rollout), step 1).
- **Locks.** If the deque locks need examining, Tracy's lockable wrappers (`TracyLockable`) can be added as a new `PKZL_PROFILE_` macro then, as Profiling.md describes for macros not yet needed.
- **Fibers.** Not used, so nothing applies. Were fibers ever added, every switch would need `TracyFiberEnter`/`TracyFiberLeave`.

## Determinism

The rule that keeps results independent of thread count and scheduling: **parallel work writes only to the items it was given, reads only what nothing writes during that phase, and anything combined across items is combined afterwards, serially, in a fixed order.** Floating-point results then cannot depend on which thread ran what, and a run with no workers matches a run with sixteen bit for bit.

- **Physics.** Box3D guarantees it, given the same creation order. `PhysicsWorld` creates bodies, shapes and joints in scene order, and must keep doing so. Contact and sensor events come out of Box3D in a deterministic order.
- **Animation.** Each character writes only its own components; events stay on each `Animator`; problems are reported in the gather step, in scene order.
- **Compiling.** Commits happen in database order, so the compile result, the import records and the log are the same in every run.
- **What it does not cover.** Determinism across machines and compilers (Box3D documents its compiler flags for that), and anything gameplay or scripts do in an order of their own.

## Testing

Catch2 tests in `tests/Core/`:

- **Parallel-for coverage:** every index visited exactly once (a per-index atomic counter), for counts of 0, 1, fewer than the workers, and large, with several grain sizes, on pools of 0, 1 and 4 threads.
- **Groups:** jobs that start jobs and wait for them, nested three deep, on pools of 0 and 1 threads (where helping is the only way forward: a missing help would deadlock). Many tiny jobs repeated many times, as a stress test that shakes out races in the deques and the sleep/wake path.
- **Exceptions:** the first exception rethrown from `Wait`, the group's other jobs still run, `Async` futures carry exceptions, and a group destroyed without `Wait` does not throw.
- **Shutdown:** a pool destroyed with background jobs queued: running jobs finish, queued ones are abandoned and their futures report `broken_promise`; jobs see their owner's stop token.
- **Deadlocks** show as hangs, which Catch2 cannot time out, so the job tests get a CTest `TIMEOUT` property.
- **Determinism:** Box3D: a pile of bodies stepped a few hundred times with pools of 0, 1 and 8 threads, every body's final transform compared exactly. Animation: a scene of characters with graphs, layers and IK posed with pools of 0 and 8 threads, every pose compared exactly.

ThreadSanitizer would catch races these tests miss, but MSVC has no ThreadSanitizer, and neither does clang-cl on Windows. If the engine gains a Linux build, its CI should run the job tests under TSan.

## Rollout

Each step builds, passes its tests and is reviewed and committed on its own.

1. **The scheduler.** `JobPool`, `JobGroup`, `ParallelFor` and `Async` in `Core`, the tests above, Tracy thread names and the wait zone, and [JobSystem.md](JobSystem.md) describing the design. Done (2026-11-21), taking the recommendation for every open decision below. Where it differed from the plan:
   - **No program makes pools yet.** Passing pools into `World`, `AnimationSystem` and `PhysicsWorld` before anything uses them would add constructor parameters that do nothing; the frame pool is wired in with its first consumer, in step 2.
   - **No `Jobs queued` plot.** Tracy identifies a plot by its name's address, which must stay valid for as long as the profiler shows it, so a name built from each pool's name does not fit `PKZL_PROFILE_PLOT`. A plot can be added for the frame pool alone, with a literal name, if queue lengths turn out to be worth watching.
   - **`ParallelFor` catches exceptions per range**, so a thread whose range threw carries on with the next, and every range runs whatever throws, as the group's jobs do.
2. **The first consumer: Box3D's task hooks.** Done (2026-11-21); see [Threading](Physics.md#threading) in Physics.md. The editor and `PikzelRun` make a frame pool and give it to the `World`, which gives it to `PhysicsWorld`. Where it differed from the plan:
   - **Box3D uses at most 8 threads.** More made steps slower, on a CPU with 8 performance and 16 efficiency cores, as each solver stage waits for its slowest thread. On 8 threads a step took 2.4 times less time than on one, close to Box3D's own scheduler on the same scene.
   - **The frame pool's size costs physics a little.** With the editor's 31 workers, free workers pick up Box3D's tasks on efficiency cores too, and a step took 2.2 to 3.0 ms, varying from run to run, rather than 1.9 to 2.2 ms. Sizing the pool to the performance cores is left until animation, which gains from every core, has been measured.
   - **Spinning before sleeping was tried and taken out.** A first measurement, taken while a test suite ran alongside it, suggested waking sleeping workers cost Box3D most of its gain, and workers were made to spin for 50 µs before sleeping. Measured again on a quiet machine, spinning made no difference at 7 workers and, for longer spins, made large pools slower, so the scheduler is as step 1 left it.
   - **The stress scene is a hidden test** (`"Physics stepping speed with and without workers"`) rather than a scene in a project, so that anyone can rerun the measurement.

   Recommended first because it is the smallest change (two functions and a few lines of setup, with no change to `PhysicsWorld`'s interface), because Box3D is a demanding, well-tested client of fork/join (hundreds of tasks a step, spinning solver workers, nested waits) that will exercise the scheduler harder than our own code would, because its determinism is documented and testable, and because ragdolls, next on the roadmap, add the most physics load. Measured in a stress scene (a few hundred stacked bodies) with Tracy, before and after. `World.h`'s and `AnimationSystem.h`'s comments, which name animation as the first consumer, are updated.
3. **Animation.** Done (2026-11-21); see [Threading](Animation.md#threading) in Animation.md. `AnimationSystem` takes the frame pool from `World` (and the editor's clip viewer and ModelViewer give it theirs), and `Update` gathers, evaluates in a `ParallelFor` and finishes as planned, with a test posing sixty characters (clips, layered graphs with a mask, IK) bit for bit alike on pools of 0, 1, 3 and 8 workers. Where it differed from the plan:
   - **Graph clips and masks are resolved in the gather step**, kept on each graph player for the evaluate step to read, rather than being per-range scratch: looking them up fills the shared caches. Clip inputs are copied to the instance there too, as they decide which clips are looked up; the other inputs are copied in the evaluate step. Only the joint-local pose, crossed events and IK targets are per-range scratch.
   - **`Evaluate` is a static member**, so that it cannot reach the caches, and takes the scene as `const`, whose accessors never create storage.
   - **No messages are collected from the evaluate step**, as nothing it calls logs: every report comes from the gather step, in scene order.
   - **Ranges are four characters long** (see Animation.md).
   - **Measured.** With 1,000 characters of 65 joints, an update took 1.9 ms on one thread and 0.42 to 0.57 ms with 15 or 31 workers, about four times faster, limited by the serial rest pose pass and gather step (about 0.3 ms together). Spinning for 200 µs before sleeping was tried again, since animation forks once per update and pays a worker's whole wake-up, and made no difference beyond noise, so the scheduler is unchanged. (A first measurement, taken while the machine was slower throughout, suggested wake-ups of 0.5 ms or more limited the gain to under twice; it did not hold up on a quiet machine.) On this evidence the frame pool's size, which step 2 left until animation was measured, can stay at one worker per hardware thread but one: animation gains nothing past 15 workers, but loses nothing either.
   - **The rest pose pass stays serial.** At about 0.13 ms for 1,000 skeletons it is, with the gather step, what limits the gain beyond a dozen threads; it could be folded into the evaluate step for animated skeletons if crowds that large matter.
4. **Asset loading.** Done (2026-11-21); see [Threading](AssetSystem.md#threading) in AssetSystem.md. `AssetManager` takes the background pool, its loader threads are gone, and each `Load` runs a job holding the slot's `weak_ptr`, the directory and the manager's stop token by value. The editor, `PikzelRun`, ModelViewer and the tests make a background pool of two workers before their manager. Where it differed from the plan:
   - **A stopped load fails its slot** rather than returning quietly, as the loader threads' destructor did for loads still queued: handles may outlive the manager, and `Wait` on a slot left loading would never return. A test destroys a manager with sixteen loads queued behind a blocked worker.
   - **With a pool of no workers, `Load` loads at once**, on the calling thread, as `Async` does. A group's jobs on such a pool run only when something waits for the group, and nothing does until the manager is destroyed, so a handle's `Wait` would otherwise block forever.
   - **The `Assets queued` plot stays**, counting the manager's loads that have not started, rather than the pool's queue: a literal name for one counter, which fits `PKZL_PROFILE_PLOT` (see step 1). It is counted only in profiling builds.
   - **The manager waits in its group's destructor**, not with `Wait`, so that a load's exception (there should be none: a load reports its errors through its slot) is logged rather than thrown from a destructor.
5. **Asset compiling.** Done (2026-11-21); see [Compiling in parallel](AssetSystem.md#compiling-in-parallel) in AssetSystem.md. `ImportSource` (a static member, taking a copy of the source and the directories) and `CommitSource` replace `CompileSource`; `CompileStale` and `CompileAll` import in a `ParallelFor` with ranges of one source and commit in the database's order. They take the pool as an argument rather than the database holding one, as many users of the database (most tests, `PikzelRun`) never compile. `PikzelAssetCompiler` compiles on a pool of `GetFrameThreadCount()` workers named "Compile worker"; the editor on its background pool, still blocking. Where it differed from the plan:
   - **Imports' own messages are held back.** Committing in order orders the "Compiled" and "Failed" lines, but importers log warnings from deep inside (a graph's diagnostics, a clip setting with no clip), which would interleave. A `Log::Capture`, done in the logger so that every sink is held back alike, keeps what the importing thread logs, and the commit replays it. A test compiles nine models (each logging a warning), a broken model and a panorama on pools of 0, 1, 4 and 8 workers and compares results, logs and records.
   - **The FBX importer's image warnings** were logged on the parallel algorithm's threads, in an order that varied even before this step, and out of the capture's reach; they are collected per image and logged after the loop.
   - **No nested `ParallelFor` for textures.** The importers already decode a model's images in parallel, with `std::execution::par`; moving that onto the pool means passing it into the importers, which waits until a profile shows the standard library's threads and the pool's competing.
   - **Measured.** `PikzelAssetCompiler --force` on a copy of the sample project (40 sources, 224 MB: FBX and glTF characters with their textures, panoramas, graphs, masks, materials), release build, on a CPU with 8 performance and 16 efficiency cores: 6.8 s with no workers, 3.4 s with 1, 2.6 s with 2, and 1.8 to 2.1 s with 7, 15 or 31, about 3.5 times faster. Beyond 7 workers the largest models, imported one per job, decide the time.

   Non-blocking compiling in the editor is the next step: the editor would run the compile with `Async`, keep drawing, and commit between frames, and the database would refuse edits (new settings, a saved mask or material) to sources being compiled.

## Not in this plan

- **Fibers** (see [Fibers](#fibers)).
- **Overlapping frame steps, and pipelining simulation against rendering.**
- **Multithreaded command recording in the renderer.** It needs a command allocator per thread and per frame in flight, and the renderer is not CPU-bound yet; when it is, it is a parallel-for over passes on the frame pool.
- **Lock-free deques**, unless profiling shows the locks matter.
- **Job priorities** within a pool.
- **A task graph framework.**
- **Pinning threads to cores**, and NUMA awareness.
- **Running gameplay systems or scripts in parallel.** Scripts are main-thread by design.
- **Stepping character movers in parallel.** They query the world one at a time before each step; they could become a parallel-for later.
- **A parallel `Scene::Each`.** Consumers gather the items they need into a list first, which is where shared state gets resolved anyway.

## Open decisions

Each with a recommendation. Step 1 was built on the recommendations for 1 to 4 (2026-11-21), and steps 2 to 5 on 5 to 9, except that background threads keep normal priority (5); they can still change in review.

1. **Our own scheduler or enkiTS?** Recommended: our own, for its educational value and small scope, keeping enkiTS as the fallback behind the same API.
2. **Locked or lock-free deques?** Recommended: per-worker `std::deque`s behind a `std::mutex`, with work stealing; lock-free only if Tracy shows contention.
3. **Job type?** Recommended: `std::move_only_function<void()>`, not a custom fixed-size callable.
4. **Does a `JobGroup`'s destructor wait?** Recommended: yes, so that jobs can never outlive the locals they capture. The alternative, asserting that `Wait` was called, catches the mistake only in debug builds.
5. **Thread counts and priority.** Recommended: frame pool `hardware_concurrency − 1` workers (the main thread makes up the last core); background pool 2 workers, with lowered OS thread priority. Lowering priority is platform code (`SetThreadPriority`, `pthread_setschedparam`); without it, the background pool's oversubscription is small, so it could be left out at first. Left out so far: `JobPoolSettings` has no priority, and the background pool's two workers run at normal priority.
6. **First consumer: physics or animation?** Recommended: Box3D's task hooks, for the reasons in [Rollout](#rollout).
7. **Who owns the pools?** Recommended: each program, passing them by reference, with no global or engine aggregate until there are more shared services.
8. **Where does compiling run in the editor?** Recommended: on the background pool, blocking at first, non-blocking as a later step. The alternative is to borrow the frame pool while the editor is blocked anyway, which compiles faster on a busy machine but mixes long, I/O-bound jobs into the pool frame waits help with.
9. **Does `ScriptBuilder` move onto the pool?** Recommended: no, it keeps `std::async` (see [Script builds](#script-builds)).
