<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/branding/wordmark-inverse.svg">
    <img src="docs/branding/wordmark.svg" alt="Pikzel" height="96">
  </picture>
</h1>

A modular, high-performance game engine built from scratch in modern C++.

## Overview

Pikzel is a general-purpose game engine designed with a particular emphasis on real-time rendering, animation, inverse kinematics, physics and AI.

The project aims to provide a clean, modular and extensible foundation for game development, combining established third-party technologies with custom-built engine systems.

Rather than attempting to replicate the feature set of large commercial engines, the focus is on a well-designed architecture, performance, flexibility and high-quality core systems.

**This project is currently in early development.** Architecture, technology choices and implementation details are subject to change.  A much earlier and simpler incarnation of this project can be found in the [1.x branch](https://github.com/0xworks/Pikzel/tree/1.x)

## Design Goals

- **Modular architecture** - independently developed and usable engine subsystems with clearly defined interfaces.
- **Performance** - efficient use of modern CPU and GPU capabilities, with multithreading where appropriate.
- **Modern rendering** - cross-platform graphics abstraction with support for contemporary rendering techniques.
- **Advanced animation** - first-class support for skeletal animation, blending, procedural animation and animation graphs.
- **Inverse kinematics** - flexible constraint-based IK and skeletal manipulation.
- **Physics** - integrated real-time rigid-body physics and collision detection.
- **AI** - extensible character behaviour, decision-making and navigation systems.
- **Extensible scripting** - C# scripting integrated with the native C++ runtime.
- **Integrated tooling** - a dedicated editor for scene management, asset creation and debugging.

## Learning and Code Quality

This project is intended not only to be a functional game engine, but also a useful resource for developers interested in understanding modern C++ game engine design and development.

The goal is to strike a balance between technical depth and approachability. The engine should demonstrate real-world techniques and sound engineering practices without becoming unnecessarily complicated or relying on layers of abstraction that obscure how things work.

Guiding principles include:

- **Readable, understandable code** - favour clarity and straightforward implementations over cleverness or unnecessary complexity.
- **Practical engineering** - implement genuine engine systems rather than overly simplified demonstrations.
- **Transparent design decisions** - document significant architectural choices, including the reasoning behind them and relevant trade-offs.
- **Focused abstractions** - introduce abstractions where they solve real problems, not simply to anticipate hypothetical future requirements.
- **Independent subsystems** - keep major engine systems sufficiently self-contained that they can be studied and understood individually.
- **Modern C++ practices** - demonstrate effective use of the language and standard library, including ownership, resource management, concurrency and performance considerations.

The intention is to make the codebase accessible to developers who already have a reasonable understanding of C++ and want to deepen their knowledge of game engine development. It is not intended as a beginner programming tutorial, nor as an exercise in maximising architectural sophistication.

## AI-Assisted Development

AI tools are used throughout the development of this project, including code generation, implementation assistance, research, debugging and exploring alternative approaches.

The architectural direction, technology choices and overall design decisions remain my responsibility as the project author. AI-generated code is reviewed, evaluated and tested before being incorporated into the codebase.

AI is treated as a development tool rather than an autonomous engineer. Its suggestions are not automatically accepted, and particular care is taken to ensure that implementations are technically sound, maintainable and consistent with the project's architectural principles.

The use of AI is also an opportunity to explore how these tools can be applied effectively to a substantial modern C++ software project, including their strengths, limitations and the engineering judgement still required to use them well.

## Technology Stack

The project is built around the following technologies.

| Technology | Purpose |
|---|---|
| C++23 | Primary implementation language |
| CMake | Build system |
| NVIDIA NRI | Graphics API abstraction |
| Slang | Shader language and compiler |
| EnTT | Entity Component System |
| nlohmann/json | Scene files |
| RTM | Real-time mathematics |
| Box3D | Physics simulation |
| GLFW | Windowing and input |
| Dear ImGui | Editor interface |
| ImGuizmo | Editor transform gizmos |
| imgui-node-editor (thedmd) | Editor node graph presentation |
| nativefiledialog-extended | Editor file dialogs |
| Noto Sans, Cascadia Mono | Editor fonts |
| .NET / C# | Managed scripting |
| miniaudio | Audio backend |
| fastgltf | glTF asset importing |
| ufbx | FBX asset importing |
| stb_image | PNG, JPEG and TGA decoding |
| dds-ktx | DDS texture reading |
| MikkTSpace | Tangent generation for normal maps |
| meshoptimizer | Mesh optimisation |
| KTX-Software | Texture processing |
| spdlog | Logging |
| Tracy | Profiling |
| Catch2 | Unit testing |

Additional libraries and technologies may be introduced as development progresses.

## Architecture

The engine is organised around three major components.

### Runtime

The runtime contains the systems required to execute a game independently of the editor.

Planned subsystems include:

- Scene and entity management
- Rendering
- Physics
- Animation and IK
- AI and character systems
- Scripting
- Audio
- Resource management

### Editor

The editor, PikzelEd, provides development and authoring tools built using Dear ImGui. It currently has a dockable layout with a scene viewport with transform gizmos, an entity hierarchy, a properties panel, an asset browser with thumbnails, a prefab editor, a material editor, a clip viewer, a bone mask editor, a ragdoll editor and an animation graph editor, with undo and redo throughout, and works on a project of source assets that it compiles as they change (see [docs/Editor.md](docs/Editor.md)). Prefabs are made from entities in the hierarchy, placed by dragging them into the scene, and edited in a panel of their own beside it; their instances keep their own changes as overrides, which can be applied to the prefab or reverted.

Planned functionality includes:

- Physics, animation and AI debug views
- Moving assets between folders
- Performance profiling

### Asset Compiler

A separate asset-processing pipeline converts source assets into runtime-ready resources (see [docs/AssetSystem.md](docs/AssetSystem.md)). Sources carry their ids and import settings in `.meta` files, and compile into binary assets that load in the background without parsing. Sources compile in parallel on the engine's job system; the editor compiles a project in the background as it changes, and keeps drawing with the old assets until the compile is done. `PikzelAssetCompiler` does the same from the command line:

```bash
build/windows-x64-debug/bin/PikzelAssetCompiler path/to/MyGame [--force]
```

glTF and FBX models, including skeletons and animation clips with root motion extraction, and standalone image textures are supported today. Texture compression, mesh optimisation and animation compression are planned.

## Rendering

The renderer is built on NVIDIA NRI, with Vulkan always available and D3D12 optional, and Slang shaders (see [docs/Renderer.md](docs/Renderer.md) and [docs/SceneRenderer.md](docs/SceneRenderer.md)). Materials follow the [OpenPBR](https://academysoftwarefoundation.github.io/OpenPBR/) surface model: base and specular layers with F82-tint metals and multiple-scattering compensation, and optional coat, fuzz, thin film, anisotropy and transmission (see [docs/Lighting.md](docs/Lighting.md) and [docs/OpenPbrPlan.md](docs/OpenPbrPlan.md)). glTF materials are mapped onto OpenPBR on import, and materials of a project's own are edited in the editor and can override a mesh's material per instance. Lighting is in physical units, with image-based lighting from HDR environments, cascaded and local light shadows, and a camera exposure. The scene is drawn into an HDR target, optionally multisampled with alpha to coverage for cut-out materials, and finished by bloom and tone mapping.

Cameras can expose automatically, metering the rendered image with a luminance histogram and adapting to changes of light as the eye does. Still to come: subsurface scattering, reflection probes, clustered lighting for many lights, GPU-driven rendering, and ray tracing.

## Animation and IK

Animation is a major focus of the engine, and is a custom system rather than a third-party one (see [docs/Animation.md](docs/Animation.md)). It has skeletal animation and GPU skinning, clips with root motion and events, blending, layers and bone masks, blend spaces, state machines and animation graphs authored in the editor, played by characters and debugged live, and sockets that attach objects to joints. Clips made for one skeleton play on another through retargeting, which matches joints by name and corrects for differences in orientation and proportion; graph IK chains, bone masks and sockets follow the same joint map. IK has two-bone, aim, FABRIK, CCD and damped least squares solvers, the last two within swing and twist joint limits shared with ragdolls and DLS with several weighted constraints, usable on their own or as animation graph nodes, and foot placement plants characters' feet on slopes and steps (see [docs/IK.md](docs/IK.md)). Jiggle bones add spring-driven secondary motion to tails, ears and ponytails, kept out of the body by colliders. Characters are posed in parallel on the engine's job system, with the same results on any number of threads. A character can hand its pose to a ragdoll and blend back to animation afterwards, choosing a get-up clip by which way it lies, or keep animating with a powered ragdoll that reels under hits and recovers (see [Physics](#physics)).

Still to come:

- Retarget profiles (hand-edited joint maps and rest pose correction)
- Animation compression
- Procedural animation
- Balance for powered ragdolls, so a character staggers a step before it falls
- Motion matching

Animation graphs are built on the engine's node graph framework (see [docs/NodeGraph.md](docs/NodeGraph.md)), whose editor uses thedmd's imgui-node-editor.

## Physics

Physics uses Box3D, behind the engine's own components and interface (see [docs/Physics.md](docs/Physics.md)). Entities get primitive colliders, fitted to their models, as static scenery or as dynamic and kinematic rigid bodies, simulated at a fixed time step and drawn interpolated between steps. Collision layers say what touches what, sensors report what enters and leaves them, and gameplay is told of contacts and hits. Bodies can be connected by joints, which can break. Gameplay can cast rays and spheres and find overlaps. Characters walk on Box3D's character movers: root motion and gameplay say where a character wants to go, and the mover resolves it against the world, sliding along walls, climbing steps and slopes, falling off ledges and pushing crates. A kinematic character goes exactly where it is told; a dynamic one is a body with mass, knocked aside by heavy things and carried by moving platforms.

Characters have ragdolls, fitted automatically to their skeletons and adjusted in the editor. While animated, a ragdoll's bodies follow the pose, so casts report which bone they hit; switched on, it goes limp keeping its limbs' momentum, slowed by soft limits and drawn towards a relaxed pose, and blends back to animation when switched off. Gameplay and scripts push individual bones and set off blasts. A powered ragdoll keeps animating, with the bones a bone mask chooses (an upper body, say) driven towards the animated pose by joint springs: hit, it gives and pulls back into the animation, and hit too hard, it falls and goes limp.

Steps are spread across the engine's job system. Still to come: mesh and convex hull colliders from models, and balance for powered ragdolls.

## Audio

Audio plays through miniaudio's output device and a mixer of the engine's own, which runs on the audio thread without locks or allocation and is fed by the game through lock-free queues (see [docs/Audio.md](docs/Audio.md)). WAV, FLAC and MP3 files compile into clips at the mixer's rate, and Audio Emitter components play them, overlapping, with their volume and pitch, pausing with the game. Spatial emitters are heard by the scene's Audio Listener: attenuated by an inverse distance law that reaches silence at their maximum distance, panned by an equal-power law, and doppler-shifted by velocities measured from their movement. Voices out of earshot go virtual, keeping time without being mixed, and past the voice limit the lowest-priority, quietest voice is stolen. Still to come: streaming, buses, and sound graphs.

## Scripting

The engine hosts the .NET runtime for C# scripting, through Microsoft's hosting APIs (nethost and hostfxr) and a small native/managed layer of its own (see [docs/Scripting.md](docs/Scripting.md)). The engine and its managed assembly exchange tables of typed function pointers; only plain data crosses between them, and exceptions never do. A project keeps its C# scripts in a `Scripts` folder, which the editor builds with `dotnet build` and loads into a collectible `AssemblyLoadContext`. A `Script` component names a script class; while the game plays, each such entity gets an instance with `OnCreate`, `OnUpdate` and `OnDestroy`, run by one gameplay system in a single batched call per frame, and scripts reach the engine through `Entity` (stable, versioned handles), typed wrappers for the engine's components (`Get<T>()`, `Add<T>()` and so on, generated from its component registry), input actions, cameras and the clock. They drive rigid bodies, joints, characters and ragdolls, run ray, sphere and overlap queries without allocating, and are told of sensor, contact, hit and joint break events in one batched call after the physics step, along with their Animator's clip events and states entered and exited. Scripts are rebuilt and reloaded while the game plays, keeping their fields, and the fields a script exposes are edited in the properties panel and saved with the scene. `PikzelRun` plays a scene headlessly, with scripted key presses:

```bash
build/windows-x64-debug/bin/PikzelRun path/to/MyGame Level.pkscene --frames 600 --hold W:0-600
```

Still to come: components defined by a game's own scripts.

## Development Philosophy

A few principles guide development:

- Prefer simple, maintainable solutions over unnecessary abstraction.
- Use the C++ standard library wherever appropriate.
- Avoid unnecessary third-party dependencies.
- Keep engine subsystems independent.
- Separate editor functionality from runtime functionality.
- Profile before optimising.
- Build incrementally, keeping the engine compilable and testable throughout development.


## Building

Requirements:

- CMake 3.30 or later
- Ninja
- A C++23 compiler (currently developed with MSVC from Visual Studio 2026)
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

Linux presets (`linux-debug`, `linux-release`) are also defined. Building the editor on Linux needs the D-Bus development package (`libdbus-1-dev` or your distribution's equivalent), which its file dialogs use to talk to the desktop.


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


### Repository Layout

| Path | Contents |
|---|---|
| `src/Pikzel/` | Engine runtime library, one folder per subsystem (`Core/`, `Platform/`, `Renderer/`, ...) |
| `src/PikzelEd/` | The editor |
| `src/PikzelImGui/` | Dear ImGui integration, theme and widgets shared by the editor and other tools |
| `tools/` | Command-line tools, such as the asset compiler |
| `examples/` | Small programs, each demonstrating one part of the engine |
| `tests/` | Unit tests |
| `cmake/` | Shared CMake modules: compiler options, third-party dependencies and shader compilation |
| `docs/` | Design notes for engine subsystems (start with [`docs/Renderer.md`](docs/Renderer.md), [`docs/AssetImport.md`](docs/AssetImport.md), [`docs/AssetSystem.md`](docs/AssetSystem.md), [`docs/Lighting.md`](docs/Lighting.md), [`docs/OpenPbrPlan.md`](docs/OpenPbrPlan.md), [`docs/Scene.md`](docs/Scene.md), [`docs/SceneSerialization.md`](docs/SceneSerialization.md), [`docs/ComponentReflection.md`](docs/ComponentReflection.md), [`docs/NodeGraph.md`](docs/NodeGraph.md), [`docs/SceneRenderer.md`](docs/SceneRenderer.md), [`docs/Animation.md`](docs/Animation.md), [`docs/IK.md`](docs/IK.md), [`docs/Input.md`](docs/Input.md), [`docs/Gameplay.md`](docs/Gameplay.md), [`docs/Physics.md`](docs/Physics.md), [`docs/Audio.md`](docs/Audio.md), [`docs/Scripting.md`](docs/Scripting.md), [`docs/Editor.md`](docs/Editor.md), [`docs/Profiling.md`](docs/Profiling.md) and [`docs/JobSystem.md`](docs/JobSystem.md)) |


## Project Status

<em>Early development / Initial architecture</em>

The foundations (core, rendering, scene, editor, assets, node graphs) are in place, animation, IK, physics (now with ragdolls) and scripting are well under way, audio has begun, and AI, particles and networking are yet to start. Ticked items are done; the rest are planned, roughly in order within each area.

### Core and Platform

- [x] Logging (spdlog with `std::format`)
- [x] Filesystem helpers, binary streams, GUIDs and typed ids
- [x] Component reflection and field serialization
- [x] Windowing and input (GLFW)
- [x] Unit test framework (Catch2)
- [x] Job system
- [x] Profiling (Tracy): CPU zones, GPU pass timings and frame marks, compiled out unless enabled
- [ ] Memory allocation strategy (`std::pmr` where it helps)

### Rendering

- [x] NRI device, swap chain, command lists, pipelines and descriptors
- [x] Vulkan backend, with optional D3D12 selectable at run time
- [x] Slang shader compilation (SPIR-V and DXIL)
- [x] Buffers, textures, samplers, depth, mipmaps and cube maps
- [x] Physically based shading with normal mapping
- [x] OpenPBR materials: base, specular, coat, fuzz, thin film and anisotropy
- [x] Transmission (refraction through the scene behind)
- [x] HDR environments and image-based lighting
- [x] Directional shadows (stabilised cascades) and local light shadows
- [x] Scene renderer driven by the ECS
- [x] GPU skinning (compute)
- [x] HDR render target, tone mapping and bloom
- [x] Automatic exposure (luminance histogram, eye adaptation)
- [x] Multisampling, with alpha to coverage for cut-out materials
- [x] Procedural grid patterns in materials
- [ ] Subsurface scattering
- [ ] Shader reflection to generate or verify pipeline layouts
- [ ] Memory sub-allocation and asynchronous uploads
- [ ] Clustered lighting for many lights
- [ ] Instancing and GPU-driven rendering
- [ ] Ray tracing, denoising and upscaling

### Scene and ECS

- [x] Scene and entity wrappers over EnTT
- [x] Transform hierarchy
- [x] Versioned scene serialization
- [x] Model instantiation into entities
- [x] Play mode on a copy of the scene
- [x] Runtime-owned frame loop (`World`), shared by the editor and future player, with pause and frame stepping
- [x] Game cameras, switched with a camera stack, shown in play mode
- [x] Gameplay systems in C++, run by the world before animation and after root motion
- [x] Third person player character and orbit camera, driven by input and root motion
- [x] Built-in primitive meshes
- [x] Scenes as assets, with ids and recorded dependencies
- [x] Prefabs, with overrides and a prefab editor
- [ ] Nested prefabs and prefab variants

### Asset Pipeline

- [x] Project layout with `.meta` files, asset ids and import settings
- [x] Compiled binary assets, with staleness checks
- [x] glTF import (meshes, materials, lights, skins, animations)
- [x] FBX import
- [x] Asynchronous loading with typed handles and caching
- [x] Command-line asset compiler
- [ ] Texture compression (KTX-Software)
- [ ] Mesh optimisation (meshoptimizer)
- [x] Standalone texture sources
- [x] Parallel compiling, on the job system
- [x] Background compiling in the editor
- [ ] Unloading unused assets
- [ ] Packaging for shipping

### Editor

- [x] Dockable layout: viewport, hierarchy, properties, asset browser, console
- [x] Editor camera (orbit and fly)
- [x] Transform gizmos, GPU picking and selection outlines
- [x] Camera frustums and a preview of the selected camera
- [x] Undo and redo
- [x] Hierarchy editing
- [x] Project launcher and project settings
- [x] Import settings editing and reimport
- [x] Clip viewer: scrubbing, frame stepping and event editing
- [x] Bone mask editor
- [x] Material editor and per-instance material overrides
- [x] Ragdoll editor: fitting, bone, shape and limit editing, relaxed pose from a clip
- [x] Asset preview editors, and gizmos for jiggle and ragdoll colliders
- [ ] Unsaved-change tracking
- [ ] Viewport icons for lights and other mesh-less entities
- [x] Asset thumbnails, renaming and deleting assets
- [ ] Moving assets between folders
- [ ] Multiple viewports
- [ ] Physics, animation and AI debug views
- [ ] Profiler view

### Node Graph Framework

- [x] Graph data model, node registry and validation
- [x] Serialization with versioned migrations
- [x] Compiling graphs to a runtime form (math graph example)
- [x] Graph editor (imgui-node-editor), with undo
- [x] Animation graph nodes and compiler
- [ ] Further graph kinds (behaviour trees, materials, visual scripting)

### Animation

- [x] Skeletons and skinned meshes
- [x] Animation clips and playback
- [x] Root motion extraction
- [x] Animation events
- [x] Blending and additive animation
- [x] Layers and masks
- [x] Blend spaces
- [x] State machines
- [x] Animation graphs
- [x] Live animation graph debugging
- [x] Sockets (objects following joints)
- [x] Retargeting (name-matched joint maps, clips, IK chains, masks and sockets)
- [ ] Retarget profiles
- [ ] Animating non-joint nodes
- [ ] Morph targets
- [x] Multithreaded evaluation
- [ ] Animation compression
- [ ] Motion matching

### Inverse Kinematics

- [x] Two-bone IK with pole vectors
- [x] Look-at and aim constraints
- [x] FABRIK
- [x] IK in the animation graph
- [x] CCD
- [x] Jacobian / damped least squares solver
- [x] Joint limits
- [x] Multiple weighted constraints
- [x] Foot placement, including multi-legged rigs
- [x] Jiggle bones (spring-driven secondary motion, with colliders)
- [ ] Other procedural animation

### Physics

- [x] Physics engine choice (Box3D)
- [x] Rigid bodies and primitive colliders, fitted to models
- [x] Fixed time step with interpolation
- [x] Collision queries (raycasts, sphere casts, overlaps)
- [x] Character controller, kinematic or dynamic, driven by root motion
- [x] Collision layers, sensors, contact and hit events
- [x] Joints, with breaking
- [ ] Mesh and convex hull colliders from models
- [x] Ragdolls, fitted to skeletons, with soft limits, a relaxed pose and blending to and from animation
- [x] Powered ragdolls (physics-driven animation), with bone masks, hit reactions and falling
- [x] Multithreaded stepping

### Scripting

- [x] CoreCLR hosting
- [x] Native/managed interop layer
- [x] Game script assemblies, built by the editor
- [x] Script components and lifecycle
- [x] Entity, transform, input and time API
- [x] Physics API
- [x] Physics events
- [x] Ragdoll API (switching, powering, pushing bones, blasts, bone hits)
- [x] Exceptions contained at the boundary, and per script
- [x] Hot reload
- [x] Script fields in the editor
- [x] Typed component access
- [x] Fixed update, time scaling and joint overrides for procedural animation
- [x] Debug drawing
- [x] Animation events
- [ ] Game-defined components

### AI

- [ ] Finite state machines
- [ ] Behaviour trees
- [ ] Utility AI
- [ ] Navigation meshes and pathfinding
- [ ] Perception
- [ ] Goal-oriented action planning

### Audio

- [x] Audio playback (miniaudio; see [docs/Audio.md](docs/Audio.md))
- [x] Audio assets
- [x] Spatial audio (attenuation, panning, doppler)
- [x] Virtual voices and voice stealing
- [ ] Streaming
- [ ] Buses and the mixer panel
- [ ] Sound graphs

### Particles

- [ ] Particle emitters (spawning, lifetime, forces, colour and size over life)
- [ ] GPU simulation and rendering (compute)
- [ ] Sorting, soft particles and lit particles
- [ ] Collision with the scene
- [ ] Particle effect assets and editor

### Networking and Multiplayer

- [ ] Transport (reliable and unreliable messages over UDP)
- [ ] Dedicated and listen servers (on the headless runtime)
- [ ] Entity and component replication
- [ ] Client-side prediction and server reconciliation
- [ ] Interpolation of remote entities and lag compensation
- [ ] Remote procedure calls from gameplay and scripts


## License

This project is licensed under the MIT License.

You are free to use, modify, distribute and incorporate the engine into personal or commercial projects, subject to the terms of the MIT License.

See the LICENSE file for the full licence text.

Third-party dependencies retain their respective licences and copyright notices.
