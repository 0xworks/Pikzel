# Design and Goals

What Pikzel sets out to be, the principles behind it, what each part of the engine does today, and what is still to come. The [README](../README.md) gives the short version.

## Overview

Pikzel is a general-purpose game engine designed with a particular emphasis on real-time rendering, animation, inverse kinematics, physics and AI.

The project aims to provide a clean, modular and extensible foundation for game development, combining established third-party technologies with custom-built engine systems.

Pikzel aims to be both a capable engine and a codebase worth studying. Rather than attempting to replicate the feature set of large commercial engines, the focus is on a well-designed architecture, performance, flexibility and high-quality core systems.

**This project is in active development.** The main systems work today, but there is no stable release yet, and APIs and file formats can still change. See [Project Status](#project-status) for what is done and what is planned.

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
- **Practical engineering** - implement genuine engine systems rather than overly simplified demonstrations. The job system, GPU synchronisation, ECS, animation graphs, IK solvers, ragdolls and CoreCLR host are implemented properly, but without layers of abstraction that hide how they work.
- **Transparent design decisions** - document significant architectural choices, including the reasoning behind them and relevant trade-offs.
- **Focused abstractions** - introduce abstractions where they solve real problems, not simply to anticipate hypothetical future requirements.
- **Independent subsystems** - keep major engine systems sufficiently self-contained that they can be studied and understood individually.
- **Modern C++ practices** - demonstrate effective use of the language and standard library, including ownership, resource management, concurrency and performance considerations: `std::unique_ptr` ownership, `std::format`, and the standard library rather than engine-specific replacements.

The intention is to make the codebase accessible to developers who already have a reasonable understanding of C++ and want to deepen their knowledge of game engine development. It is not intended as a beginner programming tutorial, nor as an exercise in maximising architectural sophistication.

### Why exceptions

Many game engines are built with exceptions disabled. Pikzel uses them, for failures that the code which finds them cannot deal with: a corrupt asset, a scene file that does not parse, a graphics device that is lost.

- **The code that finds a failure is rarely the code that can handle it.** A truncated file is noticed deep in a binary reader, but it is the asset manager that knows to log it, mark that one asset as failed and carry on. An exception takes the error there, with its message, without every function in between having to pass it on.
- **Constructors can fail.** With RAII, an object that exists is ready to use. Without exceptions, a constructor that cannot create its GPU buffer has to leave a half-made object behind, and every class needs a separate `Init` and a state in which it must not be used.
- **The standard library uses them.** So does C++ code built on it. Turning them off means giving up parts of the library, or having its failures end the program.

The usual objections, and how they apply here:

- **Speed.** On 64-bit platforms, entering a `try` block costs no instructions: the compiler emits tables, which are read only when something is thrown. The cost is a larger executable, and some optimisations lost around calls that might throw. Throwing itself is slow, which does not matter for a file that failed to load, but would in a loop that runs every frame. So exceptions are for failures, not for results a caller should expect in normal running.
- **Consoles and existing code.** Large engines often have toolchains to support, and millions of lines not written to be exception safe. Pikzel has neither.
- **Hidden control flow.** This is a real cost: a call does not show that it may throw. RAII makes it safe, since whatever is unwound is released, and catching at a few clear boundaries makes it possible to follow.

  Those boundaries include:
  - **Assets.** A failed load or upload is logged, and that asset marked as failed. The rest of the scene carries on. A lost device is passed on instead, since nothing can be drawn without it.
  - **Jobs.** An exception never escapes a worker thread. It is kept, and rethrown to whoever waits for the job (see [JobSystem.md](JobSystem.md#exceptions)).
  - **Scripts.** Exceptions never cross between C++ and C#. Each side catches its own (see [Scripting.md](Scripting.md#rules)).
  - **The program.** `main` catches what nothing else did, logs it and exits with an error.

Exceptions are not the only tool. Programmer errors are mostly assertions, which release builds leave out; some functions throw `std::invalid_argument` instead, where mismatched data should be caught in every build. Where failure is an ordinary answer, a function returns `std::optional` or `std::expected`, so that the caller has to look.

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
| stb_truetype | Font rasterising for the runtime UI |
| stb_dxt | Normal map compression (BC5) |
| bc7enc | Texture compression (BC7) |
| dds-ktx | DDS texture reading |
| MikkTSpace | Tangent generation for normal maps |
| meshoptimizer | Mesh optimisation |
| spdlog | Logging |
| Tracy | Profiling |
| Catch2 | Unit testing |

Additional libraries and technologies may be introduced as development progresses.

### Less common choices

- [NVIDIA NRI](https://github.com/NVIDIA-RTX/NRI) for graphics: a thin layer that keeps Vulkan's and D3D12's explicit model (barriers, descriptors, queues) without writing every backend twice, and has extensions for modern upscalers.
- [Slang](https://shader-slang.org/) for shaders: one modern language, with modules and generics, compiled to both SPIR-V and DXIL, and with a reflection API that can check CPU and GPU data layouts against each other.
- [Box3D](https://github.com/erincatto/box3d) for physics, chosen over Jolt because its small, fast solver is the same design as Box2D v3, which its author explains in talks and on his blog, so it can be learned from (see [docs/Physics.md](Physics.md#why-box3d)).
- [RTM](https://github.com/nfrechette/rtm) used directly for CPU math: it is SIMD-first and well designed, and engine wrapper types would only be one more layer to learn; conversion to GPU layouts is explicit, at the renderer's boundary.
- C# scripting through Microsoft's own CoreCLR hosting APIs and a small native/managed layer of the engine's own, rather than a third-party hosting library: the boundary is narrow, typed at compile time, and short enough to read in full (see [docs/Scripting.md](Scripting.md#why-not-coral)).

## Architecture

The engine is organised around three major components. Two rules hold throughout:

- **No global state.** No singletons, global event bus or static-initialisation registration. Registries and services are ordinary objects, created and passed explicitly, so a program, a tool or a test decides exactly what it contains.
- **Strict layering.** The runtime never depends on the editor and runs headless, with no window or graphics device. Core depends on nothing above it. The node graph framework's data model and runtime are independent of the editor that draws them.

In the repository, `src/` has a folder for each: `Pikzel` is the runtime, `PikzelEd` the editor and `PikzelAssetPipeline` the importing, compiling and packaging that the editor and the command-line tools share, and a game never uses. `PikzelPlayer` plays a project or a packaged game without the editor, and `PikzelImGui` is the theme and widgets that the editor shares with other tools. `examples/` has small programs, each showing one part of the engine.

### Runtime

The runtime contains the systems required to execute a game independently of the editor.

Its subsystems include:

- Scene and entity management
- Rendering
- Physics
- Animation and IK
- AI and character systems
- Scripting
- Audio
- User interface
- Resource management

### Editor

The editor, PikzelEd, provides development and authoring tools built using Dear ImGui. It currently has a dockable layout with a scene viewport with transform gizmos, an entity hierarchy, a properties panel, an asset browser with thumbnails, a prefab editor, a material editor, a clip viewer, a bone mask editor, a ragdoll editor and an animation graph editor, with undo and redo throughout, and works on a project of source assets that it compiles as they change (see [Editor.md](Editor.md)). Prefabs are made from entities in the hierarchy, placed by dragging them into the scene, and edited in a panel of their own beside it; their instances keep their own changes as overrides, which can be applied to the prefab or reverted.

Planned functionality includes:

- Physics, animation and AI debug views
- Moving assets between folders
- Performance profiling

### Asset Compiler

A separate asset-processing pipeline, the library `PikzelAssetPipeline`, converts source assets into runtime-ready resources (see [AssetSystem.md](AssetSystem.md)). The editor and the command-line tools link it; the runtime and the player do not. Sources carry their ids and import settings in `.meta` files, and compile into binary assets that load in the background without parsing. Sources compile in parallel on the engine's job system; the editor compiles a project in the background as it changes, and keeps drawing with the old assets until the compile is done. `PikzelAssetCompiler` does the same from the command line:

```bash
build/windows-x64-debug/bin/PikzelAssetCompiler path/to/MyGame [--force]
```

glTF and FBX models, including skeletons and animation clips with root motion extraction, and standalone image textures are supported today. Textures are compressed to BC7 and BC5, and meshes reordered to draw faster. Animation compression is planned.

## Rendering

The renderer is built on NVIDIA NRI, with Vulkan always available and D3D12 optional, and Slang shaders (see [Renderer.md](Renderer.md) and [SceneRenderer.md](SceneRenderer.md)). Materials follow the [OpenPBR](https://academysoftwarefoundation.github.io/OpenPBR/) surface model: base and specular layers with F82-tint metals and multiple-scattering compensation, and optional coat, fuzz, thin film, anisotropy and transmission (see [Lighting.md](Lighting.md) and [OpenPbrPlan.md](OpenPbrPlan.md)). glTF materials are mapped onto OpenPBR on import, and materials of a project's own are edited in the editor and can override a mesh's material per instance. Lighting is in physical units, with image-based lighting from HDR environments, cascaded and local light shadows, and a camera exposure. The scene is drawn into an HDR target, optionally multisampled with alpha to coverage for cut-out materials, and finished by bloom and tone mapping.

Cameras can expose automatically, metering the rendered image with a luminance histogram and adapting to changes of light as the eye does. Still to come: subsurface scattering, reflection probes, GPU-driven rendering, and ray tracing.

## Animation and IK

Animation is a major focus of the engine, and is a custom system rather than a third-party one (see [Animation.md](Animation.md)). It has skeletal animation and GPU skinning, clips with root motion and events, blending, layers and bone masks, blend spaces, state machines and animation graphs authored in the editor, played by characters and debugged live, and sockets that attach objects to joints. Clips made for one skeleton play on another through retargeting, which matches joints by name and corrects for differences in orientation and proportion; graph IK chains, bone masks and sockets follow the same joint map. IK has two-bone, aim, FABRIK, CCD and damped least squares solvers, the last two within swing and twist joint limits shared with ragdolls and DLS with several weighted constraints, usable on their own or as animation graph nodes, and foot placement plants characters' feet on slopes and steps (see [IK.md](IK.md)). Jiggle bones add spring-driven secondary motion to tails, ears and ponytails, kept out of the body by colliders. Characters are posed in parallel on the engine's job system, with the same results on any number of threads. A character can hand its pose to a ragdoll and blend back to animation afterwards, choosing a get-up clip by which way it lies, or keep animating with a powered ragdoll that reels under hits and recovers (see [Physics](#physics)).

Still to come:

- Retarget profiles (hand-edited joint maps and rest pose correction)
- Animation compression
- Procedural animation
- Balance for powered ragdolls, so a character staggers a step before it falls
- Motion matching

Animation graphs are built on the engine's node graph framework (see [NodeGraph.md](NodeGraph.md)), whose editor uses thedmd's imgui-node-editor.

## Physics

Physics uses Box3D, behind the engine's own components and interface (see [Physics.md](Physics.md)). Entities get primitive colliders, fitted to their models, or the convex hull or triangles of the models themselves, as static scenery or as dynamic and kinematic rigid bodies, simulated at a fixed time step and drawn interpolated between steps. Collision layers say what touches what, sensors report what enters and leaves them, and gameplay is told of contacts and hits. Bodies can be connected by joints, which can break. Gameplay can cast rays and spheres and find overlaps. Characters walk on Box3D's character movers: root motion and gameplay say where a character wants to go, and the mover resolves it against the world, sliding along walls, climbing steps and slopes, falling off ledges and pushing crates. A kinematic character goes exactly where it is told; a dynamic one is a body with mass, knocked aside by heavy things and carried by moving platforms.

Characters have ragdolls, fitted automatically to their skeletons and adjusted in the editor. While animated, a ragdoll's bodies follow the pose, so casts report which bone they hit; falling, it goes limp, at once or as its strength fades, keeping its limbs' momentum and slowed by soft limits, and it blends back to animation to get up. Gameplay and scripts push individual bones and set off blasts. A powered ragdoll keeps animating, with the bones a bone mask chooses (an upper body, say) driven towards the animated pose by joint springs: hit, it gives and pulls back into the animation, and hit too hard, it falls and goes limp.

Steps are spread across the engine's job system. Still to come: balance for powered ragdolls.

## Audio

Audio plays through miniaudio's output device and a mixer of the engine's own, which runs on the audio thread without locks or allocation and is fed by the game through lock-free queues (see [Audio.md](Audio.md)). WAV, FLAC and MP3 files compile into clips at the mixer's rate, and Audio Emitter components play them, overlapping, with their volume and pitch, pausing with the game. Spatial emitters are heard by the scene's Audio Listener: attenuated by an inverse distance law that reaches silence at their maximum distance, panned by an equal-power law, and doppler-shifted by velocities measured from their movement. Voices out of earshot go virtual, keeping time without being mixed, and past the voice limit the lowest-priority, quietest voice is stolen. Each emitter plays into a bus (music, effects, voice or interface), whose volume is the project's, set in the editor's mixer panel beside level meters and the voices playing, times the game's, for its options screen. Still to come: streaming and sound graphs.

## Scripting

The engine hosts the .NET runtime for C# scripting, through Microsoft's hosting APIs (nethost and hostfxr) and a small native/managed layer of its own (see [Scripting.md](Scripting.md)). The engine and its managed assembly exchange tables of typed function pointers; only plain data crosses between them, and exceptions never do. A project keeps its C# scripts in a `Scripts` folder, which the editor builds with `dotnet build` and loads into a collectible `AssemblyLoadContext`. A `Script` component names a script class; while the game plays, each such entity gets an instance with `OnCreate`, `OnUpdate` and `OnDestroy`, run by one gameplay system in a single batched call per frame, and scripts reach the engine through `Entity` (stable, versioned handles), typed wrappers for the engine's components (`Get<T>()`, `Add<T>()` and so on, generated from its component registry), input actions, cameras and the clock. They drive rigid bodies, joints, characters and ragdolls, run ray, sphere and overlap queries without allocating, and are told of sensor, contact, hit and joint break events in one batched call after the physics step, along with their Animator's clip events and states entered and exited. Scripts are rebuilt and reloaded while the game plays, keeping their fields, and the fields a script exposes are edited in the properties panel and saved with the scene. `PikzelRun` plays a scene without a window, with scripted input, and can record values and take screenshots (see [Running a game headlessly](Scripting.md#running-a-game-headlessly)):

```bash
build/windows-x64-debug/bin/PikzelRun path/to/MyGame Level.pkscene --frames 600 --hold W:0-600
```

`PikzelContent` changes and checks a project's scenes, prefabs, graphs and materials from the command line, for scripts, build machines and AI agents (see [ContentTool.md](ContentTool.md)).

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


## Project Status

<em>Active development, no stable release yet</em>

The foundations (core, rendering, scene, editor, assets, node graphs) are in place, animation, IK, physics (now with ragdolls) and scripting are well under way, audio and AI have begun, and particles and networking are yet to start. Ticked items are done; the rest are planned, roughly in order within each area.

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
- [x] Clustered lighting for many lights
- [ ] Instancing and GPU-driven rendering
- [x] Render scale and quality presets
- [ ] Ray tracing, denoising and temporal upscaling

### Scene and ECS

- [x] Scene and entity wrappers over EnTT
- [x] Transform hierarchy
- [x] Versioned scene serialization
- [x] Model instantiation into entities
- [x] Play mode on a copy of the scene
- [x] Runtime-owned frame loop (`World`), shared by the editor and the player, with pause and frame stepping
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
- [x] Texture compression (BC7 with bc7enc, BC5 with stb_dxt)
- [x] Mesh optimisation and levels of detail (meshoptimizer)
- [x] Standalone texture sources
- [x] Parallel compiling, on the job system
- [x] Background compiling in the editor
- [ ] Unloading unused assets
- [x] Standalone windowed player (`PikzelPlayer`, see [Player.md](Player.md))
- [x] Packaging for shipping (`PikzelPackager`, see [Packaging](Player.md#packaging))

### Editor

- [x] Dockable layout: viewport, hierarchy, properties, asset browser, console
- [x] Editor camera (orbit and fly), framing the selection
- [x] Transform gizmos, GPU picking and selection outlines
- [x] Camera frustums and a preview of the selected camera
- [x] Undo and redo
- [x] Hierarchy editing, ordering and search
- [x] Project launcher and project settings
- [x] Import settings editing and reimport
- [x] Clip viewer: scrubbing, frame stepping and event editing
- [x] Bone mask editor
- [x] Material editor and per-instance material overrides
- [x] Ragdoll editor: fitting, bone, shape and limit editing, relaxed pose from a clip
- [x] Asset preview editors, and gizmos for jiggle and ragdoll colliders
- [x] Unsaved-change tracking
- [x] Viewport icons for lights and other mesh-less entities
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
- [x] Animation curves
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
- [x] Foot planting from animation curves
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
- [x] Mesh and convex hull colliders from models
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
- [x] Sight (see [AI.md](AI.md))
- [x] Steering: flying to a goal, round what is in the way
- [ ] Hearing
- [ ] Goal-oriented action planning

### Audio

- [x] Audio playback (miniaudio; see [Audio.md](Audio.md))
- [x] Audio assets
- [x] Spatial audio (attenuation, panning, doppler)
- [x] Virtual voices and voice stealing
- [ ] Streaming
- [x] Buses and the mixer panel
- [ ] Sound graphs

### Runtime UI

- [x] HUD: distance-field fonts, text layout, anchored text and images (see [RuntimeUI.md](RuntimeUI.md))
- [x] Menus: buttons, layout stacks, gamepad and keyboard focus navigation
- [ ] Polish: 9-slice panels, toggles and sliders, world-space markers, editor UI debug view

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

