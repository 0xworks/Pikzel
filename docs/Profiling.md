# Profiling

The engine is instrumented for [Tracy](https://github.com/wolfpld/tracy), a frame profiler. An instrumented program records where each frame's time goes, on every thread and on the GPU, and streams it to the Tracy profiler, a separate program that shows it as a timeline, frame by frame, with statistics for every zone.

Profiling comes before optimising: a guess about what is slow is wrong often enough that measuring first is cheaper. The instrumentation went in before the job system and other performance work for that reason, so that those changes can be measured rather than assumed.

The code is in `src/Pikzel/Core/Profiler.h` (CPU zones, frame marks, thread names and plots) and `src/Pikzel/Renderer/GpuProfiler.h` (GPU zones).

## Building and connecting

Profiling is off by default. Turn it on with `PKZL_ENABLE_PROFILING`, most simply with one of the profile presets, which are the release presets (`RelWithDebInfo`) with profiling on:

```bash
cmake --preset windows-x64-profile
cmake --build --preset windows-x64-profile
```

(`linux-profile` on Linux.) Any build directory can also be configured with `-DPKZL_ENABLE_PROFILING=ON`, but profile an optimised build: a debug build's timings are dominated by unoptimised code and checks that a release build does not have, and point at the wrong things.

Then:

1. The Tracy profiler (the GUI) is built with the engine, from the same Tracy source, and put beside the programs as `bin/tracy-profiler` (`tracy-profiler.exe` on Windows). The client compiled into the engine and the profiler talk over a protocol that changes between releases, so their versions must match; building both from one source means they always do. The version, 0.15.0, is pinned in `cmake/Dependencies.cmake`. The profiler is built optimised and only once, as an external project with its own dependencies (see the comments there). Configure with `-DPKZL_BUILD_TRACY_PROFILER=OFF` to skip it (and the command-line tools below) and use a downloaded [v0.15.0 release](https://github.com/wolfpld/tracy/releases/tag/v0.15.0) instead; on Linux, building it needs the Wayland, EGL, xkbcommon and wayland-protocols development packages.
2. Run the program, for example `build/windows-x64-profile/bin/PikzelEd.exe`.
3. Start `bin/tracy-profiler` and connect to `127.0.0.1` (the program also appears in the list of discovered clients).

Nothing is recorded until the profiler connects (see "Overhead" below), so connect, then do whatever is to be measured. `PikzelRun` without `--watch` plays its frames as fast as it can and exits, usually before there is time to connect; run it with `--watch` to play in real time, or set the environment variable `TRACY_NO_EXIT=1`, which makes an instrumented program wait at exit until a profiler has connected and received everything.

Two of Tracy's command-line tools are built beside the profiler, by the same option:

- `tracy-capture` records a trace without the GUI and saves it to a file, which the profiler opens later: `tracy-capture -o trace.tracy -a 127.0.0.1 -s 10` connects to a running program and records ten seconds. It suits a machine with no display, such as a build machine running `PikzelRun`.
- `tracy-csvexport` prints a saved trace's zone statistics (count, total, mean, minimum, maximum) as CSV, or with `-g` every GPU zone, for scripts that compare runs.

Tracy samples call stacks and records context switches as well, if the program runs with administrator rights (on Linux, as root or with lowered `perf_event_paranoid`). That is optional; zones work without it.

## What is instrumented

Zones are placed where a frame's time is spent and where it is decided, not on every function. A zone costs a few nanoseconds, which is nothing on a pass that takes a millisecond but adds up on a function called thousands of times a frame, and a timeline of a thousand tiny zones is harder to read than one of the twenty that matter. When a zone turns out to be slow, finer zones inside it are added then, to find out why.

**Frames.** Every program with a main loop marks a frame each time round it (`PKZL_PROFILE_FRAME`): the editor and its project launcher, `PikzelRun` and the examples. The mark is at the top of the loop, so that a frame that ends early (a minimised window, a swap chain being recreated) still counts.

**The world's frame** (`World::Update`), with its steps (see `Scene/World.h`):

| Zone | What it covers |
|---|---|
| `Gameplay`, `Late gameplay` | The gameplay systems' updates, with `ScriptSystem::Update` and `LateUpdate` (the C# scripts) inside them |
| `AnimationSystem::Update` | Posing every skeleton: clips, blend trees, graphs, IK |
| `AnimationSystem::ApplyRootMotion` | Moving characters by their animation |
| `PhysicsWorld::Update` | Syncing the scene into Box3D, moving characters, and stepping the simulation |
| `Scene::UpdateWorldTransforms` | The transform hierarchy |

`World::SetScene` and `AnimationSystem::LoadAssets` show how long a scene takes to load.

**The swap chain.** `SwapChain::BeginFrame` contains a `Wait for frame` zone: the time the CPU spends waiting for the GPU to finish an earlier frame, or for the display (v-sync). It is the first thing to look at: if it is long, the frame is GPU-bound or v-sync-limited, and making the CPU side faster changes nothing. On a GPU that lowers its clock when it is not busy, as laptops' do, GPU zones grow to fill the time v-sync leaves, so turn v-sync off to see what the work really costs. Check the display's refresh rate too: a 4K display on an older cable or adapter may run at 30 Hz, and a game with v-sync then runs at 30 frames a second however little work it does.

**The scene renderer**, on the CPU: `BeginFrame` (with asset uploads, environment preparation and skinning), `Render`, `GatherDraws`, and a zone for each pass as it is recorded. Recording is usually cheap; these zones matter when a scene has many objects.

**GPU zones**, for the passes that do the GPU's work (see below): `Skinning`, `Cascade shadows`, `Local shadows`, `Opaque pass`, `Transparent pass` (with `Scene colour copy` inside it), `Bloom`, `Tone map` (with debug lines), `Entity IDs` (the editor's picking and selection outline) and `ImGui`.

**Assets.** Each asset load is a `Load asset` zone, labelled with the asset's type and id (shown when the zone is selected), on whichever background worker ran it, and an `Assets queued` plot shows how many of the manager's loads are waiting for a worker. Asset compiling (`AssetDatabase::Refresh`, `CompileStale`, `CompileAll`, and an `Import source` zone for each source, labelled with its path, on whichever thread imported it) shows what a project's import time is spent on. The background script build is a `Build scripts` zone, and `ScriptSystem::ReloadScripts` times a hot reload.

**Jobs.** The job system's worker threads are named after their pool and number ("Frame worker 3"), and a thread waiting for jobs (`JobGroup::Wait`, and so `ParallelFor`) shows a `Wait for jobs` zone: zones nested in it are jobs it ran while helping, and gaps are time it slept while other threads finished (see [JobSystem.md](JobSystem.md#profiling)).

## The macros

Instrumentation uses macros, which map one to one onto Tracy's:

| Macro | Tracy | Use |
|---|---|---|
| `PKZL_PROFILE_FRAME()` | `FrameMark` | Ends a frame |
| `PKZL_PROFILE_SCOPE(name)` | `ZoneScopedN` | A zone named by a string literal, to the end of the scope |
| `PKZL_PROFILE_FUNCTION()` | `ZoneScoped` | A zone named after the function |
| `PKZL_PROFILE_ZONE_TEXT(format, ...)` | `ZoneText` | Text attached to the scope's zone, formatted with `std::format` only while it is being recorded |
| `PKZL_PROFILE_THREAD_NAME(name)` | `tracy::SetThreadName` | Names the calling thread |
| `PKZL_PROFILE_PLOT(name, value)` | `TracyPlot` | A point on a graph shown alongside the timeline |
| `PKZL_PROFILE_GPU_SCOPE(commandList, name)` | | A GPU zone over the commands recorded to the end of the scope |

A scope holds one CPU zone and one GPU zone; for several in a row, each gets its own block. Only the macros the engine uses exist; others (locks, memory, messages) can be added the same way when there is a use for them.

AGENTS.md discourages thin wrappers around libraries, and these are thin. They are worth having for what they take away rather than what they add: without `PKZL_ENABLE_PROFILING`, each expands to nothing, Tracy's headers are not included, the arguments are not evaluated, and Tracy is neither downloaded nor linked. Instrumentation can then stay in the code for good, at no cost to a normal build. A zone also needs a static record of where it is (name, function, file and line) that Tracy refers to by address, and only a macro at the call site can make one.

## GPU zones

A CPU zone is timed as the code runs. GPU work cannot be timed that way: recording a command list only describes the work, which the GPU runs a frame or two later. So a GPU zone records commands that make the GPU write a timestamp as it reaches the start of the zone and another at its end. These are timestamp queries, slots in a query pool that the GPU fills in. When the frame has finished on the GPU, the timestamps are copied back and handed to Tracy, which places them on its CPU timeline.

Tracy has GPU integrations of its own for Vulkan and D3D12 (`TracyVulkan.hpp`, `TracyD3D12.hpp`), but they work with the native API's objects and calls, which NRI keeps out of the engine, and the engine would need both. NRI's timestamp queries work the same on both APIs, so `GpuProfiler` uses those, and gives the results to Tracy through the GPU functions of its C API, which is what Tracy's own integrations do underneath. That keeps the GPU profiler to one implementation of about 200 lines, in the engine's own terms:

1. When it is made, it asks NRI for a calibrated GPU timestamp and creates a Tracy GPU context with it. Tracy reads its CPU clock at that moment, which pins the GPU clock to the CPU timeline. The tick length comes from the device's timestamp frequency. Where the driver cannot calibrate (Vulkan needs `VK_KHR_calibrated_timestamps`, which some drivers for integrated GPUs lack), the GPU writes one timestamp in commands of its own, which the CPU waits for. Its zones then show slightly late against the CPU's, by the length of that wait, but their lengths are as accurate.
2. A zone writes a timestamp into the next free query and tells Tracy a zone began, with that query's ID; its end does the same with the next query.
3. At the end of the frame, the frame's queries are copied into a buffer the CPU can read.
4. When that frame-in-flight slot comes round again, the swap chain has waited for the GPU to finish it, so the timestamps are there to read. Each goes to Tracy with its query ID, and Tracy closes the zones.

Each frame in flight has its own query pool and readback buffer, so reading back one frame's timestamps never waits for the GPU, which is busy with the next.

The swap chain owns the GPU profiler and gives it to the command lists of its frames. Command lists recorded elsewhere (`GraphicsDevice::RunCommands`, for uploads and one-off work such as environment map baking) have none, and their zones do nothing.

Limits:

- The GPU and CPU clocks are matched once, at start-up. Over a long capture they can drift apart slightly, which shows as GPU zones sliding against the CPU timeline. Tracy's own integrations recalibrate periodically, and so could this, with `GetCalibratedTimestamps` and Tracy's calibration event.
- A frame has room for 128 GPU zones. Zones past that are not recorded, and a warning is logged once.
- A device without timestamp queries logs a warning and shows no GPU zones.

## Overhead

Three settings keep an instrumented build cheap when it is not being profiled (all set in `cmake/Dependencies.cmake`):

- **`TRACY_ON_DEMAND`.** Without it, Tracy records from the moment the program starts and buffers everything until a profiler connects, which, if none ever does, grows without limit. With it, nothing is recorded until a profiler connects, and each zone costs a check of a flag. GPU zones skip their timestamps too.
- **`TRACY_ONLY_LOCALHOST`.** The client listens only on the loopback interface. By default it would accept connections from, and announce itself to, the whole network. Set it to `OFF` in the build directory's cache to profile a program on another machine.
- **`TRACY_NO_CRASH_HANDLER`.** Tracy's crash handler catches access violations to send the last of the profile before a crash. The .NET runtime raises access violations deliberately, to turn null dereferences in C# into `NullReferenceException`s, and Tracy would take them for crashes and end the program.

While a profiler is connected, a CPU zone costs a few nanoseconds, and a GPU zone two timestamp writes on the GPU and two small events on the CPU. That is small next to the passes and steps that are instrumented, which is the point of instrumenting at that level.

An instrumented program also takes about half a second longer to start: Tracy calibrates its timer and loads the program's debug symbols (for call stacks) when it starts. That makes no difference to the editor, but the unit tests run each test case as a process of its own, so `ctest` takes several times as long in a profile build. Run the tests in a normal build.

`PKZL_ENABLE_PROFILING` is off by default, rather than on in debug builds, because an instrumented program runs a profiler thread and opens a socket, which a normal build has no use for, and debug timings mislead more than they help.

## Not done yet

- **Memory.** Tracy can track every allocation (`TracyAlloc`/`TracyFree`, usually from a replaced global `operator new`), and show allocations per frame and leaks. It is left out for now: replacing `operator new` affects every allocation in the program, including the third-party libraries', costs a call stack capture per allocation if call stacks are wanted, and needs care with allocations made before the profiler starts or freed after it stops. It is worth adding, opt-in, when memory use is being worked on, alongside the planned `std::pmr` allocators, which give natural points to report from.
- **Locks.** Tracy can show contention on mutexes (`TracyLockable`). The job pool's deques and the asset manager's cache are the locks that matter so far, and none has shown up in a profile.
- **Log messages.** spdlog could forward log lines to Tracy (`TracyMessage`), so that they appear on the timeline where they happened.
- **An editor view.** The editor could show frame and pass timings itself, without Tracy, from the same GPU timestamps (the "Profiler view" in the editor roadmap in [DesignGoals.md](DesignGoals.md#editor-1)).
