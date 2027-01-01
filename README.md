<div align="right">
  
[![Windows](https://github.com/0xworks/Pikzel/actions/workflows/windows.yml/badge.svg)](https://github.com/0xworks/Pikzel/actions/workflows/windows.yml) [![Linux](https://github.com/0xworks/Pikzel/actions/workflows/linux.yml/badge.svg)](https://github.com/0xworks/Pikzel/actions/workflows/linux.yml)
</div>
<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/branding/wordmark-inverse.svg">
    <img src="docs/branding/wordmark.svg" alt="Pikzel" height="96">
  </picture>
</h1>

A general-purpose game engine built from scratch in modern C++, with a particular focus on animation, inverse kinematics, physics and rendering.

**Pikzel is in active development.** The editor, asset pipeline, renderer, animation, IK, physics and C# scripting all work today, and projects can be packaged as standalone games. There is no stable release yet: APIs and file formats can still change, and some areas (particles, networking) have not been started. See the [project status](docs/DesignGoals.md#project-status) for details, and the [limitations](docs/Limitations.md) for what it cannot do today. An earlier, much simpler incarnation lives in the [1.x branch](https://github.com/0xworks/Pikzel/tree/1.x).

## What makes it different

Large engines are products and many hobby engines are feature lists. Pikzel aims to be both a capable engine and a codebase worth studying:

- **Built to be read.** The engine is meant to teach how real engine systems are designed, so the [docs](docs/) explain *why* each design was chosen and what the alternatives were, not just what the code does. It targets developers who know C++ and want to learn engine development: it is neither a beginner tutorial nor an exercise in architectural sophistication.
- **Real systems, plainly written.** Job system, GPU synchronisation, ECS, animation graphs, IK solvers, ragdolls and a CoreCLR host are implemented properly, but without layers of abstraction that hide how they work.
- **No global state.** No singletons, global event bus or static-initialisation registration. Registries and services are ordinary objects, created and passed explicitly, so a program, a tool or a test decides exactly what it contains.
- **Strict layering.** The runtime never depends on the editor and runs headless, with no window or graphics device. Core depends on nothing above it. The node graph framework's data model and runtime are independent of the editor that draws them.
- **Animation and IK first.** A custom animation system (graphs, state machines, blend spaces, retargeting, root motion) and IK (two-bone, FABRIK, CCD, damped least squares, foot placement), integrated with physics through ragdolls and powered ragdolls.
- **Less common technology choices.**
  - [NVIDIA NRI](https://github.com/NVIDIA-RTX/NRI) for graphics: a thin layer that keeps Vulkan's and D3D12's explicit model (barriers, descriptors, queues) without writing every backend twice, and has extensions for modern upscalers.
  - [Slang](https://shader-slang.org/) for shaders: one modern language, with modules and generics, compiled to both SPIR-V and DXIL, and with a reflection API that can check CPU and GPU data layouts against each other.
  - [Box3D](https://github.com/erincatto/box3d) for physics, chosen over Jolt because its small, fast solver is the same design as Box2D v3, which its author explains in talks and on his blog, so it can be learned from (see [docs/Physics.md](docs/Physics.md#why-box3d)).
  - [RTM](https://github.com/nfrechette/rtm) used directly for CPU math: it is SIMD-first and well designed, and engine wrapper types would only be one more layer to learn; conversion to GPU layouts is explicit, at the renderer's boundary.
  - C# scripting through Microsoft's own CoreCLR hosting APIs and a small native/managed layer of the engine's own, rather than a third-party hosting library: the boundary is narrow, typed at compile time, and short enough to read in full (see [docs/Scripting.md](docs/Scripting.md#why-not-coral)).
- **Standard C++23 idioms.** `std::unique_ptr` ownership, `std::format`, and the standard library rather than engine-specific replacements. Failures such as a corrupt asset or a lost graphics device throw exceptions, caught where the engine can recover or report them (see [docs/DesignGoals.md](docs/DesignGoals.md#why-exceptions)).
- **Built with AI assistance, under human direction.** AI tools are used throughout, but architecture and design decisions are the author's, and every change is reviewed and tested before it is merged.

See [docs/DesignGoals.md](docs/DesignGoals.md) for the full design goals, technology stack, what each subsystem does today, and the roadmap.

## Building

Requirements:

- CMake 3.30 or later
- Ninja
- A C++23 compiler: MSVC from Visual Studio 2026 (used for development), or GCC 15 or later on Linux
- A GPU and driver with Vulkan support, to run the rendering examples (or D3D12 support, see below)
- The [.NET 10 SDK](https://dotnet.microsoft.com/download) or later, for C# scripting (programs need the .NET 10 runtime or later to run)
- Optionally, the [Vulkan SDK](https://vulkan.lunarg.com/), for the Vulkan validation layers used in debug builds

Third-party dependencies are fetched automatically by CMake during the first configure (see `cmake/Dependencies.cmake`).

On Windows, run these from a Visual Studio x64 developer prompt (or just open the project root folder in Visual Studio, VS Code, CLion, etc. The IDE should pick up the presets automatically):

```bash
cmake --preset windows-x64-debug
```

```bash
cmake --build --preset windows-x64-debug
```

On Linux, use the `linux-debug` or `linux-release` preset (or `linux-sanitize`, see [Sanitizers](#sanitizers)). The windowing library and the editor's file dialogs need some development packages. On Ubuntu 26.04 these, with the compiler and tools, are:

```bash
sudo apt install g++ cmake ninja-build git dotnet-sdk-10.0 libdbus-1-dev libwayland-dev wayland-protocols libxkbcommon-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
```


#### D3D12 (optional, Windows only)

The renderer always supports Vulkan. To also build D3D12 support, configure with `PKZL_ENABLE_D3D12=ON`.

```bash
cmake --preset windows-x64-debug -DPKZL_ENABLE_D3D12=ON
```

```bash
cmake --build --preset windows-x64-debug
```

This downloads the DirectX Shader Compiler (and NRI's Agility SDK package) and compiles every shader to DXIL as well as SPIR-V. D3D12 validation in debug builds needs the Windows "Graphics Tools" optional feature. See [`docs/Renderer.md`](docs/Renderer.md#graphics-apis) for details.

The graphics API is then chosen at run time, and the rendering examples take `--d3d12`:

```bash
build/windows-x64-debug/bin/HelloTriangle --d3d12
```


#### Precompiled headers

The larger targets (the engine, the editor, the ImGui layer and the tests) use precompiled headers for the standard library and the large third-party headers. This roughly halves a full rebuild. It is on by default (`PKZL_USE_PCH`). Every source file still includes what it uses, so configure with `PKZL_USE_PCH=OFF` to check that a change hasn't come to rely on the precompiled header. See [`cmake/PrecompiledHeaders.cmake`](cmake/PrecompiledHeaders.cmake) for what is included and why.


#### Profiling (Tracy)

The engine is instrumented for the [Tracy](https://github.com/wolfpld/tracy) profiler: CPU zones for the frame's steps, GPU timings for the renderer's passes, and frame marks. It is off by default (`PKZL_ENABLE_PROFILING`), and the instrumentation then compiles to nothing. The profile presets turn it on in an optimised build:

```bash
cmake --preset windows-x64-profile
```

```bash
cmake --build --preset windows-x64-profile
```

This also builds the Tracy profiler, from the same source so that the versions match, into `build/windows-x64-profile/bin/tracy-profiler.exe`, with the `tracy-capture` and `tracy-csvexport` command-line tools beside it. Run a program from that folder, start the profiler beside it and connect. See [`docs/Profiling.md`](docs/Profiling.md) for what is instrumented and how.


#### Tests

Unit tests use [Catch2](https://github.com/catchorg/Catch2) and are built by default (`PKZL_BUILD_TESTS`). Run them with:

```bash
ctest --preset windows-x64-debug
```


#### Sanitizers

The `linux-sanitize` preset builds with AddressSanitizer and UndefinedBehaviorSanitizer (`PKZL_ENABLE_SANITIZERS`), which check a program as it runs for memory errors, such as reading past the end of an array, and for undefined behaviour, such as signed overflow. A report ends the program with an error, so it fails a test:

```bash
cmake --preset linux-sanitize
```

```bash
cmake --build --preset linux-sanitize
```

```bash
ctest --preset linux-sanitize
```

See [`cmake/CompilerOptions.cmake`](cmake/CompilerOptions.cmake) for what is checked. On Windows, the preset can be used from WSL.


#### Continuous integration

Pushes to `dev` that change more than Markdown files start these builds on GitHub Actions, each from a clean checkout and each running all the tests (see [`.github/workflows/`](.github/workflows/)):

| Build | Windows | Linux |
|---|---|---|
| Debug | `windows-x64-debug` | `linux-debug` |
| Release: optimised, with assertions compiled out | `windows-x64-release` | `linux-release` |
| Sanitizers | | `linux-sanitize` |

They can also be started by hand from the repository's Actions page. The runners have no GPU. On Linux the rendering tests run on Mesa's software Vulkan driver instead, but on Windows they skip, so still run the tests locally after changing the renderer. D3D12 builds are not covered. Compiled files are kept between runs with [ccache](https://ccache.dev), separately for each build, so a run recompiles only what its changes affect. The builds have no debug information, except for the line numbers in the sanitizers' reports.


### Repository Layout

| Path | Contents |
|---|---|
| `src/Pikzel/` | Engine runtime library, one folder per subsystem (`Core/`, `Platform/`, `Renderer/`, ...) |
| `src/PikzelAssetPipeline/` | Importing, processing and compiling source assets, and packaging games; used by the editor and tools, never by a game |
| `src/PikzelEd/` | The editor |
| `src/PikzelPlayer/` | The player, which plays a project as a game without the editor |
| `src/PikzelImGui/` | Dear ImGui integration, theme and widgets shared by the editor and other tools |
| `tools/` | Command-line tools, such as the asset compiler and the game packager |
| `examples/` | Small programs, each demonstrating one part of the engine |
| `tests/` | Unit tests |
| `cmake/` | Shared CMake modules: compiler options, third-party dependencies and shader compilation |
| `docs/` | Design notes for each subsystem (start with [`docs/DesignGoals.md`](docs/DesignGoals.md)) |



## Contributing

Clear bug reports are the most useful help. Pikzel is a one-person project, so pull requests are unlikely to be accepted: please read [CONTRIBUTING.md](CONTRIBUTING.md) before writing any code.


## License

This project is licensed under the MIT License.

You are free to use, modify, distribute and incorporate the engine into personal or commercial projects, subject to the terms of the MIT License.

See the LICENSE file for the full licence text.

The Pikzel name and logo are not part of that licence, but you are welcome to keep them in the games you ship and in copies and forks of the engine, and to use them to say that something is made with Pikzel (see [docs/branding](docs/branding/README.md#licence)).

Third-party dependencies retain their respective licences and copyright notices.
