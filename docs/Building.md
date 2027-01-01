# Building

The [README](../README.md#building) has what you need to install, and the commands for a first build. This is the rest: optional features, other kinds of build, tests, and what the build machines do. Run the commands from the repository's root.

## Presets

A preset is a named set of options in [`CMakePresets.json`](../CMakePresets.json). Each builds into a folder of its own, `build/<preset>`, so they can live side by side.

| Kind | Windows | Linux |
|---|---|---|
| Debug, with assertions | `windows-x64-debug` | `linux-debug` |
| Release: optimised, with assertions compiled out | `windows-x64-release` | `linux-release` |
| [Profile](#profiling-tracy): optimised, with the Tracy profiler | `windows-x64-profile` | `linux-profile` |
| [Sanitizers](#sanitizers) | | `linux-sanitize` |

## Tests

Unit tests use [Catch2](https://github.com/catchorg/Catch2) and are built by default (`PKZL_BUILD_TESTS`). Run them with:

```bash
ctest --preset windows-x64-debug
```

## D3D12 (optional, Windows only)

The renderer always supports Vulkan. To also build D3D12 support, configure with `PKZL_ENABLE_D3D12=ON`.

```bash
cmake --preset windows-x64-debug -DPKZL_ENABLE_D3D12=ON
```

```bash
cmake --build --preset windows-x64-debug
```

This downloads the DirectX Shader Compiler (and NRI's Agility SDK package) and compiles every shader to DXIL as well as SPIR-V. D3D12 validation in debug builds needs the Windows "Graphics Tools" optional feature. See [`docs/Renderer.md`](Renderer.md#graphics-apis) for details.

The graphics API is then chosen at run time, and the rendering examples take `--d3d12`:

```bash
build/windows-x64-debug/bin/HelloTriangle --d3d12
```

## Precompiled headers

The larger targets (the engine, the editor, the ImGui layer and the tests) use precompiled headers for the standard library and the large third-party headers. This roughly halves a full rebuild. It is on by default (`PKZL_USE_PCH`). Every source file still includes what it uses, so configure with `PKZL_USE_PCH=OFF` to check that a change hasn't come to rely on the precompiled header. See [`cmake/PrecompiledHeaders.cmake`](../cmake/PrecompiledHeaders.cmake) for what is included and why.

## Profiling (Tracy)

The engine is instrumented for the [Tracy](https://github.com/wolfpld/tracy) profiler: CPU zones for the frame's steps, GPU timings for the renderer's passes, and frame marks. It is off by default (`PKZL_ENABLE_PROFILING`), and the instrumentation then compiles to nothing. The profile presets turn it on in an optimised build:

```bash
cmake --preset windows-x64-profile
```

```bash
cmake --build --preset windows-x64-profile
```

This also builds the Tracy profiler, from the same source so that the versions match, into `build/windows-x64-profile/bin/tracy-profiler.exe`, with the `tracy-capture` and `tracy-csvexport` command-line tools beside it. Run a program from that folder, start the profiler beside it and connect. See [`docs/Profiling.md`](Profiling.md) for what is instrumented and how.

## Sanitizers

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

See [`cmake/CompilerOptions.cmake`](../cmake/CompilerOptions.cmake) for what is checked. On Windows, the preset can be used from WSL.

## Continuous integration

Pushes to `dev` that change more than Markdown files start these builds on GitHub Actions, each from a clean checkout and each running all the tests (see [`.github/workflows/`](../.github/workflows/)):

| Build | Windows | Linux |
|---|---|---|
| Debug | `windows-x64-debug` | `linux-debug` |
| Release: optimised, with assertions compiled out | `windows-x64-release` | `linux-release` |
| Sanitizers | | `linux-sanitize` |

They can also be started by hand from the repository's Actions page. The runners have no GPU. On Linux the rendering tests run on Mesa's software Vulkan driver instead, but on Windows they skip, so still run the tests locally after changing the renderer. D3D12 builds are not covered. Compiled files are kept between runs with [ccache](https://ccache.dev), separately for each build, so a run recompiles only what its changes affect. The builds have no debug information, except for the line numbers in the sanitizers' reports.
