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

![A ball hits a man in a hoodie in the chest. He falls onto his back, lies still for a moment, then sits up and gets to his feet.](docs/images/FallAndGetUp.gif)

*Animation clips and IK, driven by a simple balance model (scripted in C#) that works out where he has to step to stay up. If he can't save himself, a physics ragdoll takes over, then blends back into animation as he gets up.*

**Pikzel is in active development.** The editor, asset pipeline, renderer, animation, IK, physics and C# scripting all work today, and projects can be packaged as standalone games. There is no stable release yet: APIs and file formats can still change, and some areas (particles, networking) have not been started. See the [project status](docs/DesignGoals.md#project-status) for details, and the [limitations](docs/Limitations.md) for what it cannot do today.

Pikzel is written in standard C++23, and uses NVIDIA NRI for graphics, Slang for shaders, Box3D for physics, RTM for maths and C# for scripts. See [why these were chosen](docs/DesignGoals.md#less-common-choices), and the rest of [DesignGoals.md](docs/DesignGoals.md) for the design goals, what each subsystem does today, and the roadmap.

## What makes it different

**Made for characters that react.** Powered ragdolls, foot placement, motion warping and inertialization are built in, on top of a full animation system with graphs, state machines, blend spaces, retargeting and several IK solvers. Game scripts in C# can drive the graphs, give the IK its targets, place the feet, set where a move ends, and push the ragdolls.

**Built to be learned from.** The code is kept simple enough for people to understand how it works, but not so simple that it's just toy examples. The [docs](docs/) explain *why* each design was chosen and what the alternatives were. It is for developers who know C++ and want to learn how engines are made.

## Building

Requirements:

- CMake 3.30 or later
- Ninja
- A C++23 compiler: MSVC from Visual Studio 2026 (used for development), or GCC 15 or later on Linux
- A GPU and driver with Vulkan support, to run the rendering examples (or D3D12 support, see [docs/Building.md](docs/Building.md#d3d12-optional-windows-only))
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

On Linux, use the `linux-debug` or `linux-release` preset. The windowing library and the editor's file dialogs need some development packages. On Ubuntu 26.04 these, with the compiler and tools, are:

```bash
sudo apt install g++ cmake ninja-build git dotnet-sdk-10.0 libdbus-1-dev libwayland-dev wayland-protocols libxkbcommon-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev
```

Each preset builds into `build/<preset>`, with the programs in its `bin` folder. See [docs/Building.md](docs/Building.md) for D3D12, tests, profiling, sanitizers and continuous integration.

## How it was made

**Built with AI assistance, under human direction.** AI tools are used throughout, but architecture and design decisions are the author's, and every change is reviewed and tested before it is merged.

## Contributing

Clear bug reports are the most useful help. Pikzel is a one-person project, so pull requests are unlikely to be accepted: please read [CONTRIBUTING.md](CONTRIBUTING.md) before writing any code.


## License

This project is licensed under the MIT License.

You are free to use, modify, distribute and incorporate the engine into personal or commercial projects, subject to the terms of the MIT License.

See the LICENSE file for the full licence text.

The Pikzel name and logo are not part of that licence, but you are welcome to keep them in the games you ship and in copies and forks of the engine, and to use them to say that something is made with Pikzel (see [docs/branding](docs/branding/README.md#licence)).

Third-party dependencies retain their respective licences and copyright notices.
