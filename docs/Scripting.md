# Scripting

Pikzel runs C# scripts on the .NET runtime, hosted inside the engine process. This document covers the foundation that everything else in scripting is built on (how the engine starts .NET and loads its managed assembly, and how native and managed code call each other), then game scripts: how a project's C# is built and loaded, how scripts run on entities and reach the engine, how they use physics and are told what it did, how they are rebuilt and reloaded while the game plays, and how their fields are set in the editor and saved with the scene. Access to components comes in a later phase (see [Phases](#phases)).

The native side is in `src/Pikzel/Scripting/`: `ScriptHost` starts .NET and owns the connection, `ScriptInterop.h` defines everything that crosses the boundary, `ScriptApi` is the engine API scripts call, `ScriptSystem` runs scripts as a gameplay system, and `ScriptBuilder` builds a project's scripts and notices when they change. The managed side is the `Pikzel.Managed` assembly in `src/Pikzel.Managed/`, whose `Interop` directory mirrors `ScriptInterop.h` and runs scripts (`ScriptRuntime`), and whose public classes (`Script`, `Entity`, `Input`, `Time`, `Cameras`, `DebugDraw`, `Color`, `Log`, and in `Physics/` the physics API) are the C# API. `ScriptPhysicsApi.cpp` holds the engine functions behind the physics API, and `ScriptSkeletonApi.cpp` those behind procedural animation.

## Hosting .NET

A native program can start .NET in two ways:

- **hostfxr**, the hosting layer that `dotnet app.dll` itself uses. It finds an installed runtime that satisfies the app's `runtimeconfig.json`, applies roll-forward rules, resolves dependencies from its `deps.json`, and starts CoreCLR. Microsoft documents it as the way to host .NET in a native application ([Write a custom .NET host](https://learn.microsoft.com/dotnet/core/tutorials/netcore-hosting)).
- **coreclr directly**, through `coreclr_initialize` and `coreclr_create_delegate`. The host must find the runtime directory itself, and pass in the full list of framework assemblies (the "trusted platform assemblies"). In return it can run a runtime shipped beside the game rather than one installed on the machine.

Pikzel uses hostfxr. Choosing a runtime version and listing the framework's assemblies is exactly what hostfxr already does, correctly and in the same way as every other .NET application, and the hand-written version would be a lot of code that teaches little about game engines. hostfxr also gives the engine `load_assembly_and_get_function_pointer`, which loads an assembly into its own `AssemblyLoadContext` and returns a pointer to a method in it. hostfxr also runs a private copy of the runtime when it is given the copy's root, which is how a packaged game carries its own (see [Packaged .NET](Player.md#packaged-net) in Player.md).

hostfxr is for desktop systems. [Mobile.md](Mobile.md#c-on-mobile) covers what would replace it on a phone.

### The sequence

`ScriptHost`'s constructor (`Scripting/ScriptHost.cpp`) goes through these steps, each of which throws a `std::runtime_error` with a readable reason if it fails:

1. **Check the files.** `Pikzel.Managed.dll` and `Pikzel.Managed.runtimeconfig.json` must be in the assembly directory: by default `Managed`, next to the executable. hostfxr would report a missing file too, but only as a generic status code.
2. **Find hostfxr with nethost.** `get_hostfxr_path` looks at `DOTNET_ROOT`, then the default install location (and on Windows, where the installer recorded it). With a private copy of .NET (`ScriptHostSettings::dotnetRoot`), it looks only in that copy. The library it names is loaded with `LoadLibraryW` or `dlopen`, and its functions looked up.
3. **Start the runtime.** `hostfxr_initialize_for_runtime_config` reads the runtimeconfig, chooses a runtime (from the private copy, if there is one) and returns a host context. `hostfxr_get_runtime_delegate` with `hdt_load_assembly_and_get_function_pointer` starts the runtime and returns its assembly loader. The context is then closed; the runtime keeps running.
4. **Load the assembly and find `Initialize`.** `load_assembly_and_get_function_pointer` is given the assembly's path, the type `Pikzel.Interop.Bootstrap, Pikzel.Managed` and the method `Initialize`. Passing `UNMANAGEDCALLERSONLY_METHOD` says the method is marked `[UnmanagedCallersOnly]`, so its pointer can be called directly with a native signature, with no delegate type needed to describe it.
5. **Check layouts and exchange function tables.** The engine calls `Initialize` with a description of its layouts and a table of its own functions, and `Initialize` checks the layouts and fills in a table of managed ones (see [The boundary](#the-boundary)).

This is the only lookup by name. From here on, every call in either direction goes through a typed function pointer from one of the two tables.

While these run, hostfxr's error messages (which say, for example, which runtime versions it found and which it wanted) are sent to the engine's log with `hostfxr_set_error_writer`, so they show in the editor's console rather than on a stderr nobody sees. Status codes are turned into names and explanations (`GetHostErrorName`), from the list in dotnet/runtime's `host_error_codes.h`: a failure reads `0x80008096 FrameworkMissingFailure: no compatible .NET runtime is installed (Pikzel needs .NET 10 or later)`, not `-2147450730`.

### Lifetime

**CoreCLR cannot be unloaded.** Once started, the runtime and hostfxr stay loaded until the process exits. Destroying a `ScriptHost` calls the managed `Shutdown`, which clears the managed side's table of engine functions and releases any game scripts, but the runtime itself keeps running. A later `ScriptHost` finds it already started (hostfxr reports `Success_HostAlreadyInitialized`) and initialises the managed side again. Unloading *scripts*, as opposed to the runtime, is possible and is how hot reload works (see [Hot reload](#hot-reload)).

Only one `ScriptHost` may exist at a time, because the managed side keeps the engine's function table in a static field: the C# API (`Log.Info(...)`) is static, so there is no object to reach the engine through. That is the one piece of process-wide state on the managed side, and it mirrors the engine's logging, which is process-wide for the same reason (see `Core/Log.h`).

A `ScriptHost` is owned by the runtime, not the editor, and needs no window or graphics device, so it runs headless: the tests create one with nothing else.

### Getting nethost

nethost is the one piece of .NET linked into the engine. It is not a NuGet package or a source download: it ships in the .NET SDK's app host pack, as a static library with the hosting headers beside it:

```
<dotnet root>/packs/Microsoft.NETCore.App.Host.<rid>/<version>/runtimes/<rid>/native/
   libnethost.lib (libnethost.a)   nethost.h   hostfxr.h   coreclr_delegates.h
```

`cmake/Dotnet.cmake` finds `dotnet`, works out the runtime identifier (`win-x64`, `linux-arm64` and so on), takes the newest host pack installed, and wraps it as the imported target `Dotnet::nethost`. The newest pack is fine whichever runtime the scripts target: nethost only finds hostfxr, and hostfxr chooses the runtime from the runtimeconfig. The static library is used, rather than `nethost.dll`, so there is no DLL to copy next to every program.

The alternatives were to download the `Microsoft.NETCore.App.Host.<rid>` NuGet package at configure time, or to commit nethost to the repository. Neither saves anything: building the managed assembly needs the .NET SDK anyway, and the SDK already has the pack. So the .NET 10 SDK (or later) is a build requirement, and configuring fails with an explanation if it is missing.

### Building the managed assembly

`Pikzel.Managed.csproj` targets `net10.0`, the current long-term support release, with nullable reference types and unsafe code (for function pointers) enabled. Two settings matter to hosting:

- `EnableDynamicLoading` makes the build write a `runtimeconfig.json` for the class library, which hostfxr needs to choose a runtime. A library normally gets none, since it runs in its application's runtime; here, the engine has no runtimeconfig of its own.
- `RollForward` is `Major`: run on .NET 10 if it is installed, otherwise on the newest later version. The default would refuse to start on a machine with only .NET 11.

CMake builds it with `dotnet build`, as the `PikzelManaged` target (`pikzel_add_dotnet_project` in `cmake/Dotnet.cmake`), into `bin/Managed`, with its intermediate files in the build tree rather than beside the sources. The engine library depends on it, so building any program builds it. Two details of running `dotnet` from Ninja are handled there: `--disable-build-servers` stops dotnet leaving MSBuild and compiler processes running, which would hold Ninja's output pipes open; and a stamp file, rather than the DLL's timestamp, tells Ninja whether the build is up to date, because MSBuild does not rewrite an assembly whose inputs have not changed.

C# files use the engine's formatting (three-space indents, braces on the same line) with C#'s own naming conventions.

## The boundary

### Function tables

At startup the two sides swap tables of function pointers, defined twice: in C++ in `Scripting/ScriptInterop.h`, and in C# in `Pikzel.Managed/Interop/InteropTypes.cs`.

```cpp
// The engine functions managed code can call (an excerpt).
struct NativeApi {
   void (*log)(ScriptLogLevel level, const char* message, int32_t length);
   int32_t (*multiply)(int32_t a, int32_t b);
   int32_t (*getTransform)(ScriptContext* context, uint64_t entity, ScriptSpace space, ScriptTransform* transform);
   // ...
};
```

```csharp
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApi {
   public delegate* unmanaged<LogLevel, byte*, int, void> Log;
   public delegate* unmanaged<int, int, int> Multiply;
   public delegate* unmanaged<void*, ulong, ScriptSpace, TransformData*, int> GetTransform;
   // ...
}
```

`delegate* unmanaged<...>` is a C# function pointer to native code. The compiler checks every call against its signature, and the call compiles to a plain indirect call: no delegate object, no marshalling stub, no lookup. In the other direction, `ManagedApi` holds pointers to `[UnmanagedCallersOnly]` static methods, taken with `&Diagnostics.Add`. The runtime gives each such method a native entry stub that switches the thread into managed mode, so C++ calls it like any function pointer.

The two definitions of each table, and of each struct passed through them, must agree field for field. C++ cannot read the C# file, so the agreement is checked at run time instead: the engine passes an `InteropLayout` to `Initialize`, holding the `sizeof` of every shared type and the offsets most likely to differ, which `Initialize` compares with its own and returns `ScriptResult::LayoutMismatch` (before touching either table) if they differ, and `ScriptHost` throws. A size check catches a field added on one side only, which is the likely mistake; it would not catch two fields of the same type swapped, which is why each table is kept in the same order in both files, and the tests exercise every function.

`NativeApi` has logging, a trivial function for testing, and the engine API scripts use: entities, transforms and input actions (see [Calling the engine](#calling-the-engine)). `ManagedApi` has `Shutdown`; four diagnostic entry points (`Pikzel.Interop.Diagnostics`), one for each kind of call: a result returned from managed code, a call back into the engine, a string in both directions, and an exception; and three for game scripts: loading the game's assembly, listing its script classes, and running a frame of scripts.

To add a function: add the field to both definitions of the table, in the same position; write the function (native: a free function that catches everything; managed: an `[UnmanagedCallersOnly]` static method that catches everything); and set it where the table is filled in (`NativeFunctions` in `ScriptHost.cpp`, or `Bootstrap.Initialize`).

### Rules

**Only blittable types cross.** Fixed-size integers and floats, enums with an explicit `int32_t`/`int` underlying type, pointers, and structs made of those. They have the same bytes on both sides, so the runtime passes them as they are. The C# compiler rejects anything else in an `[UnmanagedCallersOnly]` method's signature, and `Pikzel.Managed` is marked `[DisableRuntimeMarshalling]`, so the runtime never inserts marshalling (with its hidden conversions, copies and allocations) into a call through a `delegate* unmanaged` either. `bool` is not used: C++'s is one byte, Win32's `BOOL` four, and it is clearer to pass an `int32_t` than to remember which rule applies.

**Strings are UTF-8, as a pointer and a length in bytes.** No terminating zero is needed, so a `std::string_view` passes straight through. The caller owns the memory, which is valid for the duration of the call; the callee copies what it keeps. The managed side converts with `Encoding.UTF8`, and pins its bytes with `fixed` while the engine reads them, so the garbage collector cannot move them mid-call.

**Exceptions never cross.** A C# exception reaching an `[UnmanagedCallersOnly]` method's native caller terminates the process, and so does a C++ exception unwinding through managed frames. So every managed entry point catches every exception, logs it (with its stack trace) through the engine's logger, and returns `ScriptResult::Exception`; `ScriptHost` turns that into an empty `std::optional` or `false`. Native functions called from managed code catch everything too. Results other than success or failure come back through out pointers.

**Calls are made on the main thread.** `ScriptHost` asserts that it is used from the thread that created it. Managed code may start threads of its own, and the engine's logging is thread safe, but the engine API is only usable from inside the frame's call to the scripts, on the main thread, as scene access is in C++.

### Why not Coral

[Coral](https://github.com/StudioCherno/Coral) is an MIT-licensed .NET host for game engines, and was considered. Pikzel has its own layer instead:

- **The API is narrow and fixed.** Coral is general: native code can find any type by name, create instances, and call methods and get or set fields and properties by name, with arguments described at run time. Pikzel's scripting API is a deliberate list of engine functions with stable entity handles, not arbitrary objects, so that generality would go unused. Even access to components, though generated, is typed C# over a fixed set of native functions, not lookup by name (see [Component access](#component-access)).
- **Calls are compile-time typed.** Coral matches methods by name and signature strings when it calls them. Here, both sides call through function pointers whose signatures the compilers check, the only name lookup is the one `Initialize`, and a mismatch between the two tables is caught at startup.
- **The boundary is visible.** This is a codebase to learn from. The whole boundary is two short files, mirroring each other, and the hosting sequence is one constructor. Someone reading it sees what crosses, how, and why.
- **Hot reload stays simple.** Unloading scripts means every reference into their `AssemblyLoadContext` must be gone. With a fixed table owned by the engine assembly, which is never unloaded, and scripts behind it, there is one place to get that right. A general layer that hands out handles to arbitrary managed objects makes that much harder to reason about.

Coral did point at one problem every host has to consider: it saves and restores the floating-point control state around managed calls. Whether Pikzel needs the same was measured rather than assumed (see below).

### Floating-point state

The SSE control register, MXCSR, holds a thread's rounding mode, flush-to-zero and denormals-are-zero flags, and exception masks. Engines and libraries sometimes change these for speed or reproducibility, and some .NET hosts (Coral among them) save and restore them around every managed call in case the runtime changes them.

Measured on x64 with .NET 10, with MXCSR set to round towards zero, flush-to-zero and denormals-are-zero (`0xffe0`):

| Point | MXCSR |
|---|---|
| Before starting | `0xffe0` |
| After loading hostfxr | `0xffe0` |
| After `hostfxr_initialize_for_runtime_config` and getting the delegate | `0x9fe0` |
| After loading the assembly and calling `Initialize` | `0x9fe0` |
| After managed calls, including one that throws and catches, once the runtime is running | unchanged |

Starting the runtime resets the rounding mode to round-to-nearest (it clears bits 13 and 14) and leaves the other flags alone. Calls into a running runtime change nothing. So `ScriptHost` saves the floating-point environment (`std::fegetenv`) before starting the runtime and restores it afterwards (`FloatingPointEnvironmentScope`), and does not guard individual calls, which would add cost to every call for no benefit. A test (`Managed code leaves the floating-point control state unchanged`) sets the same non-default state and checks it survives both startup and calls, so a runtime that behaves differently is caught.

Managed code runs under the engine thread's floating-point state. If the engine enables flush-to-zero, C# floating-point code flushes denormals too, like the engine's own C++.

### When .NET is missing

If no suitable runtime is installed, `ScriptHost` throws, and the message says what is missing and where to get it. hostfxr's own explanation, listing the runtimes it found, is in the log above it.

The scripting tests fail in that case rather than being skipped. Building the engine requires the .NET SDK, which includes the runtime, so a build machine without a runtime is broken, and a skipped test would hide it. The failure message names the problem.

## Game scripts

A game's own C# code lives in its project, not in the engine. This section is about how it gets from source files to running on entities.

### The script project

A project keeps its scripts in a `Scripts` folder beside `Assets`: an ordinary C# project, one `.csproj` with `.cs` files beside it, that any C# IDE can open. The editor creates it with a new project (`ScriptProject::Create`, in `PikzelEd/ScriptProject.h`), with an example script. It references the engine's `Pikzel.Managed.dll`, with `Private` set to false: the reference is for compiling against, and the game must not ship or load a copy of its own (see below).

Where `Pikzel.Managed.dll` is differs between machines and builds of the engine, so the `.csproj` does not say. It imports `Library/Scripts/Pikzel.props`, which the editor writes before each build with the path in a `PikzelManagedDirectory` property. `Library` is the project's machine-local, rebuildable folder (compiled assets live there too), so nothing machine-specific is committed, and an IDE picks the reference up from the same file once the editor has built the scripts once. The engine's test scripts (`tests/Scripting/TestScripts`) are set up the same way, with CMake passing the property instead.

#### Keeping Scripts clean

The `Scripts` folder holds only the `.csproj` and the `.cs` files, so that what is in it is exactly what people wrote and commit. Everything else goes in `Library/Scripts`:

- **Builds.** MSBuild puts a project's output in `bin` and its intermediate files in `obj` beside it, from `BaseOutputPath` and `BaseIntermediateOutputPath`, which the SDK's `Sdk.props` reads. To move them they must be set before that import, and `<Project Sdk="Microsoft.NET.Sdk">` imports `Sdk.props` before the project's first line, leaving only a `Directory.Build.props` file beside or above the project to set them in. The project instead imports the SDK explicitly, `<Import Project="Sdk.props" Sdk="Microsoft.NET.Sdk" />` after its own properties and `Sdk.targets` at the end, which MSBuild supports for exactly this, and stays one file. Builds then go to `Library/Scripts/bin/<Configuration>` and `Library/Scripts/obj/<Configuration>` (with `AppendTargetFrameworkToOutputPath` false, since there is only one target framework), whether the editor or an IDE runs them, so a Debug and a Release build sit side by side rather than replacing each other.
- **The IDE's own files.** Visual Studio keeps its state (`.vs`) beside the solution it opens, and given a `.csproj` it makes a solution beside that. So Open Project opens a solution the editor writes into `Library/Scripts` (`ScriptProject::PrepareSolution`), in the `.slnx` format, which is a few lines of XML naming the project by relative path. Writing it also writes `Pikzel.props`, so that the IDE finds the engine's assembly before the scripts have ever been built.

### Building

`ScriptBuilder` (`Scripting/ScriptBuilder.h`) builds the scripts by running `dotnet build` (`RunProcess`, in `Platform/Process.h`) on a background thread, so the editor stays responsive while it runs, and shows "Building scripts..." in its menu bar. The editor builds whenever the scripts change: it watches the Scripts folder (see [Noticing changes](#noticing-changes)), so saving a file in the IDE starts a build within half a second, while editing or while playing, and play waits for a build that is under way, or needed, before it starts. The build is the Debug configuration, into `Library/Scripts/bin/Debug` (see [Keeping Scripts clean](#keeping-scripts-clean)): unoptimised, so that Visual Studio attached to the editor with managed debugging can step through scripts, and exceptions' stack traces keep every frame. It passes `--disable-build-servers`, as CMake does for the engine's assembly, for the same reason: a compiler server left running would hold the output pipe open. Each error and warning MSBuild prints is logged as a message of its own, so the console shows them one per line, each a link to its file and line. A build that fails changes nothing: the scripts loaded before carry on, and play does not start until the errors are fixed. A game packaged to ship is built in Release instead, by `PikzelPackager` (`ScriptBuilder::BuildRelease`; see [Packaging](Player.md#packaging) in Player.md).

Building out of process, with the SDK's own `dotnet`, is the honest choice: it is exactly what a developer's IDE does, NuGet packages and project references work, and the engine contains no compiler. Compiling in-process with Roslyn would avoid starting a process, but would mean shipping Roslyn and reimplementing what MSBuild does with packages and references.

### Loading into a collectible context

`ScriptHost::LoadGameAssembly` loads the built assembly into an `AssemblyLoadContext` of its own, created collectible (`Interop/GameLoadContext.cs`). A collectible context, and every assembly in it, is freed by the garbage collector once nothing refers into it and `Unload` has been called. That is what hot reload is built on, and doing it from the start meant hot reload added reloading during play, not a new way of loading. Three details matter:

- **One `Pikzel.Managed`.** The context's `Load` resolves the game's reference to `Pikzel.Managed` to the copy the engine already loaded. Two copies would mean two `Pikzel.Script` types: the engine would not recognise the game's classes as scripts. Every other dependency (NuGet packages, other projects) is resolved by an `AssemblyDependencyResolver` from the game's `deps.json`, as .NET resolves an application's, and framework assemblies fall through to the default context.
- **Loaded from memory.** The assembly (and its `.pdb`, for line numbers in stack traces) is read into memory and loaded from there, not from the file. A file loaded by path stays locked on Windows, and the next `dotnet build` could not replace it.
- **References stay in one place.** Everything on the managed side that refers to the game's code (the table of script classes, the instances) is in `ScriptRuntime`. Releasing a game assembly clears both and calls `Unload`, and hot reload waits for the unload to finish (see [Hot reload](#hot-reload)).

Script classes are found when the assembly loads: every public, non-abstract subclass of `Pikzel.Script` with a parameterless constructor, by full name. The managed side reports them to the engine as plain data, one UTF-8 name per call to a native callback passed in (`ManagedApi::getScriptClasses`), and the editor's properties panel offers them for a `Script` component's class.

### Editing scripts

The editor shows scripts but does not edit them. It opens them in the user's code editor instead, chosen in Scripts > Code Editor (`CodeEditorSettings`, in `PikzelEd/CodeEditor.h`, saved with the editor's own settings, since the choice belongs to the machine rather than the project):

- **System Default** opens the file with whatever the operating system associates with `.cs` (`OpenWithDefaultApplication`, in `Platform/Process.h`: `ShellExecute` on Windows, `xdg-open` or `open` elsewhere). It cannot be told a line.
- **Visual Studio Code** is sent a `vscode://file/<path>:<line>:<column>` URL, which its installer registers. That avoids depending on `code` being on the `PATH` (on Windows it is a `.cmd` script, which `CreateProcess` cannot run directly), and it goes to the line and column.
- **Visual Studio** is found with `vswhere`, which every installation since 2017 puts in a fixed place, and given `/edit <file>`, which opens the file in a running instance rather than starting another. `devenv` has no dependable way to be told a line from its command line, so files open at the top. Open Project gives it the solution in `Library/Scripts` (see [Keeping Scripts clean](#keeping-scripts-clean)).
- **Custom** runs a program with arguments of the user's own, in which `{file}`, `{line}`, `{column}`, `{folder}`, `{project}` and `{solution}` are replaced. The arguments are split into words before the placeholders are replaced, so a path with spaces stays one argument without the user having to quote it. This covers Rider (`--line {line} --column {column} {file}`, and `{solution}` to open the project), Sublime Text (`{file}:{line}:{column}`) and most others.

What the editor adds is getting to the right file:

- **The scripts panel** (`ScriptsPanel`) lists the `.cs` files in `Scripts` and the classes each declares. Double-clicking a file or class opens it. Classes the built assembly reports as script classes are shown normally; other classes, such as helpers, are muted. **New Script** writes a class deriving from `Pikzel.Script` from a template, in the project's `RootNamespace`, and opens it; the editor notices the new file and builds it, so that the class can be chosen for a `Script` component a moment later. A project without scripts is given its `Scripts` folder first. **Open Project** opens the whole C# project.
- **Edit Script** on a `Script` component opens the file that declares its class, at the declaration.
- **Compiler errors in the console** are links. MSBuild writes them as `X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected`, and the console recognises any message that starts with an absolute path followed by `(line[,column]):`, so clicking one opens the file at the error. The format is the one compilers have shared for decades, so other tools' errors logged the same way become links too.

To find which file declares a class, `ScriptProject::FindClasses` reads the sources as text, looking for `namespace X` and `class Y` outside comments. That is a heuristic: a class name inside a multi-line string would fool it, and nested namespaces are taken as the innermost one alone. It was preferred to the two exact alternatives because it needs neither a build nor more machinery. The compiler knows exactly where each class is, but asking it means Roslyn in the editor. The `.pdb` written with each build also knows, through the sequence points of each class's methods, which `System.Reflection.Metadata` could read on the managed side; that is exact for any class with a method body, and would be the way to go if the heuristic proves inadequate. Since an unmatched full name falls back to the same short name in any namespace, a renamed namespace still finds its classes.

#### Why not edit scripts inside the editor

An embedded text editor (such as ImGuiColorTextEdit) would let scripts be edited without switching windows, but it would be a much weaker C# editor than the IDEs people already use: no completion, no navigation, no refactoring, no debugger. Godot, whose built-in script editor is made for GDScript, recommends an external IDE for C# for the same reason, and Unity and Unreal have never had a code editor of their own. The script project is an ordinary `.csproj` so that any IDE works with it unchanged, and the editor's part is to make the jump to it, and back to the error, a single click.

## Scripts on entities

### The Script component

A `Script` component (`Scripting/ScriptSystem.h`) names a script class by its full name, `MyGame.SpinningPickup`. It is a component like any other: registered with the `ComponentRegistry`, saved with the scene, and edited in the properties panel, where the class is chosen from a list (`FieldHint::ScriptClass`). A class name that no longer exists, after a rename, is kept and shown as missing, so it can be put right.

#### One script per entity

An entity has at most one `Script`, as it has at most one of any component type. The alternative, a list of scripts per entity, was considered:

- **It fits the ECS.** A component type appears once per entity in the ECS, and the scene, the serializer, undo and the properties panel all rely on that. A list of scripts would be the one component that is really many, each needing an identity of its own (for undo, for stable references, and for phase 5's fields), and its own handling in each tool.
- **The hierarchy already groups behaviour.** Two behaviours on one object go on child entities, one script each, or into one script that does both. A child entity costs little, shows in the hierarchy by name, and can be moved, disabled and inspected on its own.
- **Lookups stay trivial.** "This entity's script" is one table lookup by handle, on both sides of the boundary.

If games turn out to need several, it can change later; going from one to many is easier than the reverse.

### The lifecycle

The managed base class, `Pikzel.Script` (`src/Pikzel.Managed/Script.cs`), has three lifecycle methods and an `Entity` (and event handlers, described in [Physics events](#physics-events) and [Animation events](#animation-events)):

```csharp
public class Spinner : Script {
   protected override void OnCreate() => Log.Info($"Spinning {Entity.Name}");

   protected override void OnUpdate(float deltaTime) {
      Entity.Rotation = Quaternion.Concatenate(Entity.Rotation, Quaternion.CreateFromAxisAngle(Vector3.UnitY, deltaTime));
   }

   protected override void OnDestroy() => Log.Info("Done");
}
```

- `OnCreate` runs once, when play starts or when an entity gets its `Script` during play.
- `OnFixedUpdate(fixedDeltaTime)`, if a script overrides it, runs at a fixed rate, as many times each frame as there are steps due, before `OnUpdate`. See [Fixed steps](#fixed-steps).
- `OnUpdate(deltaTime)` runs every frame the game runs, in the World's gameplay step: after input, before animation and physics (see [Scene.md](Scene.md#the-world-running-a-scene)). An instance created this frame also updates this frame, after its `OnCreate`.
- `OnLateUpdate(deltaTime)` runs every frame after animation and physics have moved everything, and after the frame's event handlers, on the same instances as `OnUpdate`, in the same order. It is for what follows where things ended up, a camera following a character above all: from `OnUpdate`, the camera would follow where the character was before physics moved it, a frame behind, and as frame times vary, so does that gap, which shows as jitter. It is called from the same call into managed code that delivers the frame's events (see [Physics events](#physics-events)).
- `OnDestroy` runs once, when the entity or its `Script` goes, its class changes, or play stops. When the entity was destroyed during the last frame, it is already gone, and the engine API treats its handle as stale.

`Entity` is a readonly field, not a property, set by the base constructor from the entity being created. A field because `Entity` is a struct: C# does not allow setting a property of a struct returned by a property (`Entity.Translation = ...` would not compile), only of one in a field or variable.

Scripts run only while the world simulates: in play mode, never while the editor edits the scene, and not while play is paused (a step runs one frame). The `ScriptSystem` is a gameplay system like any other (see [Gameplay.md](Gameplay.md)), and the world simply does not run gameplay otherwise, so "scripts never run in edit mode" needs no check of its own. The editor adds it after the engine's own gameplay systems, as a game adds its systems.

Play stopping, and a scene being replaced, reset the world's gameplay systems (`GameplaySystem::Reset`), and the script system's reset destroys every instance. The world resets its systems *before* it replaces the scene, and the editor ends play before it puts the edited scene back, so `OnDestroy` runs against the scene the scripts played in.

### Where instances live

Script instances are managed objects, kept on the managed side in a table keyed by entity handle (`ScriptRuntime`). The engine keeps only which entities it has asked to have an instance, and of which class. It holds no `GCHandle`s.

The alternative is the one many engines use: the native side holds a `GCHandle` per instance, in the component or beside it, and passes it back on every call. That works, but:

- **Unloading needs every reference gone.** A collectible context is only freed when nothing refers into it. A `GCHandle` held by native code is a reference the garbage collector cannot see past; each one must be freed, at the right moment, by code on the other side of the boundary. With the table on the managed side, clearing one dictionary drops every reference, and hot reload is about one class, not about native bookkeeping.
- **The component stays a plain value.** A `Script` component holding a handle would no longer be a value that can be copied, saved, undone and restored: copying it would alias an instance, and restoring a snapshot would bring back a freed handle. As it is, the editor's play snapshot and undo treat it like any other component.
- **Entity handles are already the identity.** Scripts are found by entity, which is what the engine passes anyway.

The cost is a dictionary lookup per instance per frame, which is small next to the call itself, and is paid on the managed side, where the batch is processed.

### Finding other scripts

A script often needs another entity's script: a coin telling the player it was collected, a switch asking a door to open. `Entity.GetScript<T>()` returns the script on an entity if it is a `T` (its class, a base class, or an interface it implements), or null; `TryGetScript<T>(out T script)` and `HasScript<T>()` are the same lookup in the forms C# code usually wants:

```csharp
protected override void OnSensorEnter(Entity other) {
   if (other.TryGetScript(out PlayerController? player)) {
      player.Game?.CollectCoin(Entity);
   }
}
```

Since instances live in the managed table, this is a dictionary lookup by handle, with no call into the engine when there is no script, and one when there is: to check that the entity is still alive. That check matters in the window between an entity being destroyed and its instance's `OnDestroy`, which comes at the start of the next frame's batch; a destroyed entity's script is not found, as a stale handle finds nothing else. A handle from an earlier play finds nothing, since the session is part of the key. An instance disabled by an exception is not found either: it gets no more calls from the engine, and should get none from other scripts.

A script created this frame is in the table from just before its `OnCreate`, and the frame's instances are created in turn. In `OnCreate`, then, a script created later in the same frame is not there yet. Look others up when they are first needed, which is also the rule that suits hot reload.

**Hold the entity, not the script.** Hot reload replaces every instance with one of the rebuilt class. A script kept in another script's field would be the old object, no longer called by the engine and holding the old assembly in memory, so reload does not carry such a field over: it is null afterwards (see [Carrying state over](#carrying-state-over)). So keep the `Entity` and look the script up when it is needed, as a property such as a player script's `Game` (the game manager) can. The lookup costs a dictionary access and one engine call, small enough to make wherever it is wanted. The alternative, patching every field that refers to a script during a reload, would need reflection over every instance's fields and still miss references in locals, lambdas and collections; a rule that scripts follow is simpler and cannot half-work.

Why not a non-generic lookup by class name, or a component-style `Get<T>`? A class name is a string that a rename breaks silently, while a type argument is checked by the compiler. And scripts are not components: an entity has one `Script` component naming one class (see [One script per entity](#one-script-per-entity)), so asking for "the script, as a `T`" is all there is to ask.

### Batching

The `ScriptSystem` works out each frame's changes on the native side, where the scene is:

- **destroyed**: entities whose instance should go (the entity has gone, or its `Script` has, or names another class);
- **created**: entities with a `Script` naming a class, and no instance yet;
- **updated**: every entity with an instance, in the scene's order.

It then makes **one** call into managed code for the whole frame, `ManagedApi::updateScripts`, with the three lists as arrays of handles (and class names for the created ones), and the frame's clock: its delta time, scaled and unscaled, the time since play started, the time scale, and the fixed steps due (`ScriptUpdate` in `ScriptInterop.h`). The managed side calls `OnDestroy`, then `OnCreate`, then `OnFixedUpdate` for each step due, then `OnUpdate`, for each in its list.

Why one call rather than one per script per event? Each native-to-managed call has a fixed cost on top of the work it does: the `[UnmanagedCallersOnly]` entry stub switches the thread from native to managed mode (a GC transition, which also has to check whether a collection is waiting), and back on return, and the call cannot be inlined across the boundary. For a script whose `OnUpdate` moves something, that overhead is a large part of the total. Batching pays it once a frame instead of once per script, so a thousand scripts cost one transition, not a thousand. It also keeps the engine's side simple: the engine never holds per-script state, only lists of entities, and the order in which things happen within a frame is decided in one place, the loop in `ScriptRuntime.UpdateScripts`. Calls the other way, from a script into the engine (reading a transform, say), switch GC mode too, but they are cheaper (the thread is already known to the runtime, so there is no entry frame to set up) and they are the script's actual work, so they are made individually.

The frame's lists are kept by the system and reused, so a steady frame allocates nothing on the native side. A frame with no scripts makes no call at all. `ScriptSystem::GetStatistics` counts the calls, and a test checks that two hundred scripts take one.

### Fixed steps

`OnUpdate` runs once a frame with however long the frame took, which is right for most gameplay and wrong for two kinds of code: a simulation of a script's own (a Verlet rig, a spring, a custom integrator), whose stiffness and stability depend on the step length, and logic that must come out the same whatever the frame rate. Such code wants a fixed step, and before this, each script that needed one kept its own accumulator in `OnUpdate`.

`OnFixedUpdate(fixedDeltaTime)` is that loop, run by the engine. The world counts the steps due each frame, as physics counts its own: the frame's scaled time goes into an accumulator, every whole step that fits is due, and the remainder is carried over (see "The fixed step" in `Scene/World.h`). The script system passes the count in `ScriptUpdate`, and the managed side takes the steps in the same call as the rest of the frame: for each step, `OnFixedUpdate` on every instance in the update list's order, then, once all the steps are done, `OnUpdate` on each. Every script takes step *n* before any takes step *n + 1*, so simulations that read each other stay in step. A frame with no step due calls no `OnFixedUpdate`, and a frame with two calls each script's twice; either way it is still one call across the boundary, as [Batching](#batching) wants. A script that does not override `OnFixedUpdate` pays only for an empty virtual call per step.

**Where the steps live.** Physics already steps Box3D at a fixed rate, and the obvious design, Unity's, runs `FixedUpdate` inside that loop, just before each physics step. It is not done here, for two reasons. Physics runs after animation and root motion, and interleaves its steps with work of its own (forces gathered from gameplay, dynamic characters steered, events read after each step); calling back into gameplay part way through would mean bringing the physics world up to date with whatever the script changed between steps, which `PhysicsWorld::Update` does only once a frame. And a project choosing the rate its scripts run at should not change how its bodies, springs and ragdolls behave, which are tuned to physics' rate. So the fixed steps are a gameplay clock, kept by the world, and all of a frame's steps run in the gameplay step, with nothing else in the engine moving between them. By default the rate is physics' own, 60 a second, at which both clocks take the same number of steps every frame: both start empty when play starts, and accumulate the same scaled time.

What that means for a script: `OnFixedUpdate` is for state the script owns. Rigid bodies are not stepped between two `OnFixedUpdate` calls, and a force applied with `RigidBody.ApplyForce` is gathered until the frame's physics step and applied through every physics step of the frame, so applying it in each of two fixed steps doubles it: continuous forces belong in `OnUpdate`, once a frame.

**Input** is updated once a frame too, so every step in a frame reads the same, and a frame with no step due reads nothing. In `OnFixedUpdate`, `Input.IsPressed` therefore misses a press in a frame without a step, which at 120 frames a second and 60 steps is every other frame, and sees a press twice in a frame with two steps. Read presses, releases and delta actions in `OnUpdate`, and keep them until a step uses them:

```csharp
private bool _isJumpRequested;

protected override void OnUpdate(float deltaTime) {
   _isJumpRequested |= Input.IsPressed("Jump");
}

protected override void OnFixedUpdate(float fixedDeltaTime) {
   if (_isJumpRequested) {
      _isJumpRequested = false;
      // Jump.
   }
}
```

As a frame's steps come before its `OnUpdate`, the press is acted on in the next frame that has a step. What is held, `IsDown` or `GetAxis`, can be read in `OnFixedUpdate` directly.

**The rate** is the project's, `fixedUpdateRate` in its `Project.json`, in steps a second, between 1 and 1000 (see `Asset/ProjectSettings.h`); the editor and `PikzelRun` give it to the world (`World::SetFixedDeltaTime`). It is left out of the file while it is the default. There is no editor field for it yet. Scripts read it as `Time.FixedDeltaTime`, the length of a step in seconds, which is also `OnFixedUpdate`'s argument. Steps are not scaled by the time scale: a slower game takes fewer steps, of the same length, so a simulation behaves the same in slow motion, only slower.

**Drawing between steps.** Something a script moves in `OnFixedUpdate` moves in jumps: two steps in one frame, none in the next. `Time.FixedStepFraction` is how far the clock is into the next step, from 0 to 1, once the frame's steps are done, and a script that keeps the last two positions draws smoothly by placing what it moves between them, by that fraction, in `OnUpdate`, as physics does for dynamic bodies.

**A limit.** A frame takes at most `World::MaxFixedStepsPerFrame` (8) steps. More are due only at rates far above the frame rate; taking them all would make a slow frame slower, and the next slower still, until the game stops (the "spiral of death"). The time of the steps not taken is dropped, as the clock drops what is beyond `World::MaxDeltaTime`: the game slows down rather than stalls.

### Time scale

`Time.TimeScale` is how fast the game runs: 1 at normal speed, 0.1 at a tenth of it. A script sets it (`Time.TimeScale = 0.1f`) for slow motion, a hit-stop or a speed-up, and it scales everything that moves by the clock alike, because the world scales the clock once and every step reads the same delta: `OnUpdate`'s `deltaTime` and `Time.DeltaTime`, `Time.ElapsedTime`, how often fixed steps come, animation, physics, ragdolls and foot placement (see "Time scale" in `Scene/World.h`). Input is not scaled. `Time.UnscaledDeltaTime` is the frame before the scale, for what should keep its pace whatever the game's speed, such as a menu's animation. A scaled frame is still limited to `World::MaxDeltaTime`, so a large scale cannot make physics take an unbounded number of steps in one frame.

The scale is read through the frame's batch, like the rest of `Time`. Setting it is a call to the engine (`setTimeScale`), which stores it in the world through the `ScriptContext`; it takes effect from the next frame, as this frame's times have been worked out already, but reading it back in the same frame gives the new value. A negative or non-finite scale is refused, and logged. It goes back to 1 when play stops: it is runtime state, like the camera stack.

**Scale 0 is not pause.** At a scale of 0 the game still runs, with no time passing: scripts update, with a `deltaTime` of 0, so one can read input and set the scale back; animation holds; physics runs as while paused, catching up with anything moved. Pausing is the editor's (or a debugger's) and stops scripts too. Keeping them apart lets a game freeze itself, for a hit-stop or a menu, while the editor's pause still freezes everything, and a paused game resumes at the speed it had. A step of a paused world advances one frame of the game as it was running: `World::StepDeltaTime` times the scale.

### Quitting

`Application.Quit()` ends the game, such as from a menu's Quit button. It is a call to the engine (`requestQuit`), which sets a flag in the world through the `ScriptContext`, as `setTimeScale` sets the scale. Gameplay written in C++ sets the same flag through its context (`GameplayContext::isQuitRequested`).

The world does not end anything itself. It only remembers the request, and the program running it acts on it after the frame (`World::IsQuitRequested`; see "Quitting" in `Scene/World.h`). That is because what ending means depends on the program:

- `PikzelPlayer` closes, without drawing the frame the request came from.
- `PikzelRun` stops early, and logs the frame.
- The editor stops playing, as its Stop button does, and says so in a toast. Quitting the editor would be the wrong thing: a game's Quit button should be testable without losing the editing session.

The frame the request came from runs to its end, `OnLateUpdate` included, so the game ends in a consistent state. Scripts then get their `OnDestroy` as play ends, as they would for any other way of stopping. The request is runtime state: stopping play forgets it, so the next play starts afresh.

### Full screen

`Application.IsFullscreen` reads and changes whether the game fills the screen, for a settings menu's toggle. It works as quitting does, for the same reason: the window is the program's, not the world's. The world holds a flag (`GameplayContext::isFullscreen`, which `getFullscreen` and `setFullscreen` read and set through the `ScriptContext`). `PikzelPlayer` sets it from its window before each frame and, after the frame, makes the window match what gameplay left (`Window::SetFullscreen`). A change therefore reads back at once and shows from the next frame. The editor and `PikzelRun` leave the flag alone: the editor keeps its own window, so a game's toggle there changes only what the game reads back.

### Render quality

`Application.RenderQuality` reads and changes how well the game is drawn: `Low`, `Medium` or `High` (see [Quality presets](SceneRenderer.md#quality-presets)). It works as full screen does: the world holds the value (`GameplayContext::renderQuality`), and `PikzelPlayer` sets it before each frame and draws the frame with what gameplay left. The player keeps it from scene to scene, but not from one run to the next. It starts as a guess from the kind of GPU, so a game should save only what the player chose, not what it read. The editor and `PikzelRun` leave the value alone, so a change there only reads back.

### Changing scene

A script field of type `Scene` names a scene asset, picked in the properties panel from the project's scenes and saved as its id, as a `Prefab` field is. `Load()` asks for that scene to play in place of the one playing, such as from a level's Next button. It works as quitting does: `requestSceneLoad` stores the scene's id in the world (`GameplayContext::requestedScene`), and the program running it loads the scene after the frame (`World::GetRequestedScene`, then `World::SetScene`, which forgets the request with the rest of the runtime state; see "Changing scene" in `Scene/World.h`). Loading is left to the program because each finds scenes its own way:

- `PikzelPlayer` loads the compiled scene asset, as it loads the startup scene, behind its loading screen, and starts the new scene once its assets are on the GPU. A scene that cannot be loaded is logged, and the game goes on in the old one.
- `PikzelRun` loads the compiled asset between frames. A scene that cannot be loaded ends the run as a failure, as one that fails at the start does.
- The editor reads the scene's file, as it opens scenes, and plays it in the same world, while the document stays the scene being edited. Stop goes back to that scene as it was when Play was pressed (see "Play mode" in `PikzelEd/Editor.h`).

The frame the request came from runs to its end. Changing scene is a fresh start: every script of the old scene gets `OnDestroy` and the new scene's get `OnCreate`, physics, cameras and the time scale start again, and no entity carries over. Static fields do keep their values, as the scripts' assembly stays loaded, which is where a game keeps something between scenes, such as a score. To keep it after the game ends, save it (see [Saving data](#saving-data)).

### Saving data

`SaveData` keeps what a game remembers from one run to the next: best times, unlocked levels, settings. A save is a value of the game's own type, kept under a name:

```csharp
public record Settings(float Volume, bool IsFullscreen);

SaveData.Save("Settings", new Settings(0.8f, true));
if (SaveData.TryLoad<Settings>("Settings", out var settings)) {
   Application.IsFullscreen = settings.IsFullscreen;
}
```

`Exists` and `Delete` complete it. Each save is one JSON file, `<name>.json`, written with `System.Text.Json`: public properties and public fields, so records, plain classes of fields, structs, lists and dictionaries all save as they are. The files are indented, so they can be read and edited by hand while a game is being made.

**Why JSON, and why the game's own types.** The alternatives were a key-value store (`SetInt("Level", 3)`, as some engines offer) or a binary format. A key-value store makes the game take its data apart and put it back together by hand, and fits nothing bigger than a number or a string. A binary format is smaller and faster, but a save is a few kilobytes written at a checkpoint or from a menu, where neither matters, and a file that can be read is worth more while a game is being made. .NET already has a serializer, so the engine adds only where the files go and how they are written. A game that outgrows this (large worlds, versioned formats, cloud saves) can write its own files under `SaveData.Directory`.

**Where saves go.** The program running the game chooses, and tells the host (`ScriptHost::SetSaveDirectory`), because only it knows what kind of game it is running (see "Saves" in `Game/GameFiles.h`):

- A **packaged game** saves to the player's own data folder, under the game's name, beside its log: `%LOCALAPPDATA%\My Game\Saves` on Windows, `$XDG_DATA_HOME/My Game/Saves` (or `~/.local/share`) elsewhere. Not beside the game: a game installed under Program Files cannot write there, and an update replaces its folder.
- A **project**, played in the editor or with `PikzelRun`, saves to its own `Library/Saves`. Trying a game while making it then neither reads nor spoils the saves of a packaged copy of it, deleting `Library` starts afresh, and saves made while testing are never committed, as `Library` is ignored by version control.

Saves are not part of play mode: stopping play does not undo them, as they are files.

**Writing safely.** A save is written to `<name>.json.tmp`, flushed to the disk, and renamed over the old file, as the engine's `Filesystem::WriteFile` writes scenes. A crash or a full disk part way through leaves the last save whole rather than half written, and the flush means a power cut just after the rename cannot leave the name on a file whose contents never reached the disk.

**Failures.** A save that cannot be written (a full disk, a folder that cannot be written to) is logged, and `Save` returns false: the game goes on, and can tell the player. A save that cannot be read as the type asked for, because it was written by a later version of the game or edited by hand into nonsense, is logged, `TryLoad` returns false, and the file is left where it is, so the game can start afresh without losing it. Mistakes in the script throw: a name that is not 1 to 64 letters, digits, `-` and `_` (a name becomes a file name, so `../` or `C:` must not reach the file system), or a value `System.Text.Json` cannot write, such as one that refers to itself.

**On the boundary.** The calls are plain .NET file IO on the calling thread, with no call into the engine, so they work anywhere, a static constructor included. The engine's part is one function in the `ManagedApi` table, `setSaveDirectory`, which the host calls when the program tells it where saves go; a host starts with none, and saving is then refused. Saving a type of the game's own also needs care at hot reload: see [What keeps a context alive](#what-keeps-a-context-alive).

### Exceptions in scripts

An exception thrown by a script's constructor, `OnCreate`, `OnUpdate`, `OnLateUpdate` or `OnDestroy` is the script's problem, not the engine's. It is caught where `ScriptRuntime` calls the method, logged with the script's class, its entity's name and the stack trace, and that instance is disabled: it gets no further calls, `OnDestroy` included, until play starts again. Every other script carries on. Failing the whole batch, or disabling every script, would turn one bug into a game that stops working, and hide which script was at fault. An entity naming a class the scripts do not have is reported once, and gets no instance.

Exceptions still never cross the boundary (see [Rules](#rules)): `UpdateScripts` catches anything that escapes the per-script handling, and reports it as a failed call.

### Entity handles

A script refers to entities through `Pikzel.Entity`, a struct holding a 64-bit handle:

```
 63            32 31                     0
+---------------+------------------------+
|    session    |  Entity::GetHandle()   |
|               |  (12-bit version, 20-bit index)
+---------------+------------------------+
```

The low half is the engine's own handle, slot and version together, so a handle to a destroyed entity does not reach a new entity in the same slot (see `Scene/Entity.h`). The high half is the script system's session, which starts at 1 and changes each time it resets: when play stops, or the scene is replaced. Without it, an `Entity` kept in a static field from one play would be valid again in the next, where the slots are reused from scratch. Zero is the null handle, since no session is 0.

Every engine function that takes an entity resolves the handle first (`FromScriptHandle` in `Scripting/ScriptApi.h`). A stale handle is refused: the function returns false, or leaves its outputs as they were, and the engine logs it, once per handle, so a script that keeps using one does not flood the log. Nothing is ever done to another entity. Managed properties built on these (`Entity.Translation`, `Entity.Name`) return defaults: the identity transform, an empty name. `Entity.IsValid` asks without logging.

### Calling the engine

Every native API function takes a `ScriptContext*` first: the scene, input actions and physics world the scripts are running against, the session, and the script system's per-frame bookkeeping (handles already reported stale, entities waiting to be destroyed), made on the stack by the script system for the duration of one call into managed code, `updateScripts` or `deliverEvents` (`Scripting/ScriptApi.h`). Managed code keeps the pointer only while it is inside that call, and passes it back with every call to the engine. The functions therefore need no global state to find the scene, and the engine API simply cannot be used at any other time: called from a static constructor, a timer or another thread, it throws an `InvalidOperationException` in the script, rather than reaching a scene that may be mid-update or gone.

The table stays flat and explicit: each function does one thing, takes plain values and returns a result code, and the C# API in `Pikzel.Managed` (`Entity`, `Input`, `Time`, `Cameras`) is a thin layer over it, written by hand. Component wrappers are the exception: generated, over a few generic native functions (see [Component access](#component-access)).

### The C# API

All in namespace `Pikzel`:

- **`Entity`**: `IsValid`, `IsNull`, `Name`, `Destroy()`, `GetScript<T>()`, `TryGetScript<T>(out T)` and `HasScript<T>()` (see [Finding other scripts](#finding-other-scripts)), and `Entity.FindByName(name)`, which returns the first entity with that `Name`, or `Entity.Null`. Finding by name is a linear search over named entities: something to do once, in `OnCreate`, not every frame. `Destroy` is deferred to the end of the current batch (see [Destroying entities](#destroying-entities)).
- **Transform**, on `Entity`: `Translation`, `Rotation`, `Scale` (local, relative to the parent) and `WorldTranslation`, `WorldRotation`, `WorldScale`, each get and set. World values are worked out when read, from the entity's and its ancestors' current transforms (`Scene::ComputeWorldTransform`), so they reflect changes made earlier in the same frame; setting one stores the local transform that gives it (`RelativeTransform`). Each property is a call to the engine, which reads or writes the whole transform, so a script that works with several parts reads them into locals first.
- **`Input`**: `IsDown`, `IsPressed`, `IsReleased`, `GetAxis` and `GetAxis2D` of an action by name, the same queries as the engine's `InputMap` (see [Input.md](Input.md)), as of the current frame, so presses are read in `OnUpdate` rather than `OnFixedUpdate` (see [Fixed steps](#fixed-steps)). The name is encoded to UTF-8 on the stack, so reading input every frame does not allocate.
- **`Time`**: `DeltaTime`, as passed to `OnUpdate`, `UnscaledDeltaTime`, `ElapsedTime` since play started, `FixedDeltaTime` and `FixedStepFraction` (see [Fixed steps](#fixed-steps)), and `TimeScale`, which scripts also set (see [Time scale](#time-scale)). All are part of the frame's batch, so reading them costs no call; setting the scale is one.
- **`Cameras`**: `Active`, the camera the scene is seen from, and `Push(camera)` and `Remove(camera)`, the engine's camera stack (see `Scene/CameraSystem.h`): the most recently pushed camera still pushed is active, or the scene's primary camera when none is. A character steers by `Cameras.Active` rather than by a camera it was given, so it keeps working when a cutscene or a vehicle takes the view; a cutscene pushes its camera and removes it when it ends, without knowing what was active before. Removal is by entity, so requests can end in any order. It is a static class, beside `Time` and `Input`, rather than static members of the generated `Camera` struct: `Camera` is one entity's component, its lens and exposure, while the stack belongs to the world. Pushing an entity without a `Camera` is allowed, as in C++, where the stack passes over it until it has one, but is logged, since it is more often a mistake. Play stopping clears the stack.
- **`Log`**: `Info`, `Warn` and `Error`, to the engine's log and the editor's console.
- **`DebugDraw`**: `Line`, `Ray`, `Cross`, `Circle`, `Sphere` and `Box`, lines over the scene for one frame, in a `Color`. See [Debug drawing](#debug-drawing).
- **Components**: `Entity.Has<T>()`, `Get<T>()`, `TryGet<T>(out T)`, `Add<T>()` and `Remove<T>()`, with a generated struct for each engine component (`Light`, `Animator`, `Collider` and the rest) whose properties are its fields, and the Animator's graph inputs and triggers. See [Component access](#component-access).
- **Materials**: on the `MeshInstance` component, `SetMaterial(submesh, material)` and `GetMaterial(submesh)`. `Material` is a script field naming a material asset, as `Prefab` names a prefab. See [Swapping materials](#swapping-materials).
- **Physics**: `Entity.RigidBody`, `Entity.CharacterController`, the joints (`Entity.HingeJoint` and the rest), `Entity.Teleport`, and the static `Physics` queries. See [Physics from scripts](#physics-from-scripts).
- **Hierarchy**, on `Entity`: `Parent`, `SetParent(parent, keepWorldTransform)`, `GetChildren()` and `FindChild(name)`. See [Hierarchy, prefabs and sound](#hierarchy-prefabs-and-sound).
- **`Prefab`**: a script field naming a prefab asset, and `Instantiate`, which spawns it. See [Hierarchy, prefabs and sound](#hierarchy-prefabs-and-sound).
- **`Scene`**: a script field naming a scene asset, and `Load`, which plays it in place of the scene playing. See [Changing scene](#changing-scene).
- **`SaveData`**: `Save`, `TryLoad`, `Exists` and `Delete`, values of the game's own types kept between runs as JSON files. See [Saving data](#saving-data).
- **`Ui`** and **`UiCanvas`**: the game's user interface, drawn afresh each frame (immediate mode), typically in `OnLateUpdate`, on a canvas: `Ui.Screen`, which `Ui`'s static functions draw on. `Text` (in a `TextStyle`: font, size, colour, alignment, wrapping width and outline), `MeasureText`, `Rect`, `Image` and `ScreenSize`; `Button` (in a `ButtonStyle`), which returns whether it was clicked; the `Column` and `Row` layout stacks and `PushId`, used with `using`; and `WantsInput`, `IsCancelPressed`, `SetFocusIfNone` and `SetCursorVisible`. Buttons work with the mouse, and with the keys and gamepads through the `UI Navigate`, `UI Submit` and `UI Cancel` actions, which every project has. Elements are placed by an `Anchor` and an offset, in units of a 1080-unit-tall screen, or one after another in a stack. `Font` and `Texture` are script fields naming those assets, as `Prefab` names a prefab. Text is passed as UTF-8 on the stack, so drawing it does not allocate. See [RuntimeUI.md](RuntimeUI.md).
- **Sound**: on the `AudioEmitter` component, `Play()`, `PlayOneShot(clip, volume, pitch)`, `Stop()` and `IsPlaying`, the engine's `AudioSystem` requests (see [Audio.md](Audio.md)). `AudioClip` is a script field naming an audio clip asset, as `Prefab` names a prefab. `Audio.Master`, `Music`, `Effects`, `Voice` and `Interface` are the buses, each with a `Volume` and `IsMuted`, for an options screen: they multiply the project's mix, last from scene to scene, and reset when play stops (see [Audio.md](Audio.md#buses)).
- **Skeletons**: on the `SkeletonPose` component, `JointCount`, `FindJoint(name)`, `GetJointName(joint)`, and each joint's model space `JointTransform`, read and overridden one at a time or in a batch. See [Procedural animation](#procedural-animation).
- **Feet**: on the `FootPlacement` component, `SetFootTarget(leg, position, rotation, weight)` and `ClearFootTarget(leg)`, which plant a leg's foot (by its index in the component's legs) at an exact place in the world, for procedural stepping. Foot placement solves the leg against the real pose and ground, and lowers the body for a low foot (see "Gameplay targets" in [IK.md](IK.md)).

### Math across the boundary

Scripts use `System.Numerics`: `Vector2`, `Vector3` and `Quaternion`. They are what every .NET developer knows, the JIT accelerates them with SIMD, and they need no dependency. The engine uses RTM. The two agree on what the numbers mean, and differ in how they are stored, so the boundary converts:

- **Layout.** `Vector3` is three packed floats, X, Y, Z: 12 bytes. `Quaternion` is four, X, Y, Z, W: 16 bytes, W being the scalar part. RTM's `vector4f` and `quatf` are 16-byte SIMD registers, `vector4f` with an unused W. So the boundary types in `ScriptInterop.h` (`ScriptVector3`, `ScriptQuaternion`, `ScriptTransform`) are packed floats in System.Numerics' layout, and the engine converts to and from RTM component by component (`ScriptApi.cpp`), never by copying bytes; Box3D's types are converted the same way, for the same reason (see `Physics/Box3DConversions.h`).
- **Verified, not assumed.** The C++ side has `static_assert`s for each type's size and the transform's offsets. The managed side measures `System.Numerics`' own field offsets when it starts (`InteropLayout.AreMathTypesPacked`), and `Initialize` compares every shared type's size, and the offsets that could differ, with the engine's (`InteropLayout`), refusing to start on any difference. A test sets a transform from C# and checks each component on the C++ side, and the other way round.
- **Conventions.** Both are right-handed, with +Y up, as the engine is (see [Renderer.md](Renderer.md)): a camera, or a character, faces -Z. Units are metres and radians. A quaternion's components are x, y, z, w in both, and both rotate a vector by q v q*. Scale applies first, then rotation, then translation.
- **Combining rotations.** This is where the two read differently. RTM's `quat_mul(a, b)` is "a, then b". `System.Numerics` names that `Quaternion.Concatenate(a, b)`; written with its `*` operator, the Hamilton product, the same rotation is `b * a`. So turning an entity about the world's up axis after its current rotation is `Quaternion.Concatenate(Entity.Rotation, turn)`. A test checks `Concatenate` against `quat_mul`.

Rotations are passed as they are, not normalised, so values round-trip exactly; scripts pass unit quaternions, as `System.Numerics`' rotation functions make. A transform with a NaN or infinity in it is refused and logged, rather than written into the scene. Joint transforms are the exception: their rotations are normalised, as they go straight into skinning, where a quaternion a little off unit length scales the mesh, and a script integrating rotations itself drifts off it (see [Procedural animation](#procedural-animation)).

### Component access

Scripts reach components through typed C# wrappers, generated from the `ComponentRegistry` (see [ComponentReflection.md](ComponentReflection.md)) rather than written by hand:

```csharp
public class Runner : Script {
   private Animator _animator;

   protected override void OnCreate() {
      if (!Entity.TryGet(out _animator)) {
         Log.Warn("Runner needs an Animator");
      }
   }

   protected override void OnUpdate(float deltaTime) {
      _animator.Speed = Input.IsDown("Sprint") ? 1.5f : 1.0f; // generated property
      _animator.SetInput("Speed", _currentSpeed);              // hand-written method
      if (Input.IsPressed("Jump")) {
         _animator.FireTrigger("Jump");
      }
   }
}
```

A fuller test of the API is the C++ `PlayerCharacter` ([PlayerCharacter.cpp](../src/Pikzel/Gameplay/PlayerCharacter.cpp)) rewritten in C# as a `ThirdPersonPlayer` script, walking relative to the camera, turning, running, jumping and driving a locomotion graph's `Speed` input and `Jump` trigger, with root motion or without.

**Typed, not by name.** The alternative was a generic API over reflection, `entity.SetField("Animator", "speed", 1.5f)`, which covers every component with one mechanism. But it is checked only at run time, looks names up on every call, and makes every field of every component part of the scripting API. Typed wrappers are checked by the C# compiler, show up in an IDE's completion, and keep the API something the engine decides. Generic access by name suits editor and debugging tools better than gameplay code.

**The registry is the only source.** The registry already describes each component's fields, with their types, enum value names and whether they may be edited, and the serializer and the properties panel are built from it. The generator walks the same descriptions:

```
ComponentRegistry ──► GenerateScriptComponents ──► Components.g.cs   typed C# wrappers, generated
        │
        └──► native field functions, one pair per kind of value, written once (ScriptComponentApi.cpp)
```

- **The native side is generic, written once.** A get and a set function per kind of value (`getFloatField(context, entity, component, field, float*)` and so on, in `NativeApi`): each resolves the entity, reaches the component through the description's `tryGet` and the field through its access function, and checks that the field holds that kind of value. A new component needs no new native code.
- **The C# side is generated.** For each registered component with a field scripts see, a `readonly partial struct` with a typed property per field, each calling `ComponentAccess` with the component's and field's indices in the generated table (`src/Pikzel.Managed/Generated/Components.g.cs`, written by `GenerateScriptComponents` in `Scripting/ScriptComponentGenerator.cpp`). A component with nothing scripts see (`Name`, whose one field is a string, and `Script`) gets no struct.
- **Indices are verified, not trusted.** The generated file carries a table of every component, field and type name it was generated from, as JSON (`ComponentTable.Json`), which managed code hands the engine when scripting starts (`ManagedApi::getComponentTable`). The `ScriptSystem`, when it is made with a registry, resolves each name to that registry's description once (`ResolveScriptComponents`, `Scripting/ScriptComponents.h`), and each access then passes two integers, with no names looked up per call. A field that the table has and the registry does not, or has as another type, other enum values, or a different editability, makes the constructor throw, naming every mismatch, so scripting does not start (the editor then shows that C# scripting is unavailable), as it does for the math types' layouts (see [Math across the boundary](#math-across-the-boundary)). A *component* the registry lacks is not a mismatch: a program that does not register the gameplay components (a tool, a test) still runs scripts, and a script using one is told the program does not register it, once, as for any missing component.

The alternative was to generate a native function per field as well, as engines that bind by parsing C++ headers (with libclang, say) can. That saves one `switch` per access, but the generator would need each component's C++ type and headers, so a header parser or C++26 reflection, and leaves a large amount of generated C++ to compile. The registry already holds everything needed at run time.

**Getting a component.** `Entity` has `Has<T>()`, `Get<T>()`, `TryGet<T>(out T)`, `Add<T>()` and `Remove<T>()`, generic in C# only: each passes the generated component index to a native function that calls the description's `has`, `add` or `remove`. The wrappers implement `IComponent<T>`, whose static abstract members (`ComponentIndex`, `Create`) let the generic methods find a type's index and make one without reflection or boxing; they are internal, so only the generated structs implement it. `Has` and `TryGet` make one call to check, and do not log, since asking is not a mistake; `Get` checks nothing, and an access to a component the entity lacks logs an error, once per entity and component, and gives the default, as a stale entity handle does (see [Entity handles](#entity-handles)).

**Adding and removing.** These are safe, so they are included. The script runs inside the gameplay step, between systems, and nothing holds a pointer into component storage across a script call: the script system's own loop works from a list of entities it collected first, and every other system looks components up when it runs. EnTT moving storage when a component is added is therefore invisible, as it is when a C++ gameplay system adds one. Systems that keep derived state notice: physics builds a body for a collider added by a script at its next step, and removes the body of one removed. `Add<T>()` gives the component its default settings, and on an entity that already has a `T` keeps the one it has, returning it; `Remove<T>()` returns whether there was one to remove. A core component, which every entity has (`Transform`), can be neither added nor removed; trying is reported and ignored.

**The wrapper holds the entity, not the component.** `Animator` is a struct holding the `Entity` it came from; it copies nothing and points at nothing. Every property reads or writes the live value through the engine. So it is safe to keep in a field from `OnCreate` on: if EnTT moves the component's storage, or the component is removed, the next access looks it up again and fails cleanly. A wrapper pointing at the component's memory would save the lookup, and be left dangling by either.

**Field types map directly.** `Bool`, `Float` and `Uint32` become `bool`, `float` and `uint`; `Vector3` and `Float3` become `Vector3`, `Quaternion` `Quaternion`; an `Enum` becomes a generated C# enum named after the component and field (`LightType`, `RigidBodyType`), from its value names; an `Id` with `FieldHint::Entity` becomes `Entity`, converted between the field's `Id` and a script handle at the boundary; a `Guid` with `FieldHint::Asset` an `AssetId` (`Components/AssetId.cs`), a pair of 64-bit halves written as 32 hex digits, as the engine writes it. A Guid or Id without such a hint is left out, as only the hint says what C# type it should be. Strings (which allocate on every read), `OptionalFloat`, the maps and `List` are left out until a script needs them, as the field types themselves were added (see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)).

**What is exposed is chosen.** A field setting, `isScriptVisible`, true by default, leaves a field out; a field that is not `isEditable` (a joint's `CurrentAngle`, a `MeshInstance`'s `Mesh`) gets a getter only, so setting it does not compile. The native setter checks again, so a mismatched or hand-written caller is refused too. A setter also refuses a float that is not finite and an enum value the enum does not name, as the properties panel cannot produce either.

**Generated data, hand-written behaviour.** Generation covers fields. What a component *does* stays written by hand, as `partial` additions to the generated struct. The Animator shows why both are needed: generated, it has `Speed`, `IsLooping`, `IsRootMotionApplied`, `Graph` and `Clip`, but what gameplay actually changes is the graph's inputs and triggers ([PlayerCharacter.cpp](../src/Pikzel/Gameplay/PlayerCharacter.cpp) sets `Inputs` and pushes to `Triggers`), which are maps the generator leaves out and runtime state it never sees. So the hand-written half (`Components/Animator.cs`) adds:

```csharp
public readonly partial struct Animator {
   public void SetInput(string name, float value) { ... }   // and bool, Vector3, Quaternion
   public bool TryGetInput(string name, out float value) { ... }   // and Vector3, Quaternion
   public float GetCurve(string name) { ... }   // of the pose last made; 0 if it has none of that name
   public void FireTrigger(string name) { ... }
   public void SetTarget(string name, Entity target) { ... }
   public void SetTargetTransform(string name, Vector3 position, Quaternion rotation) { ... }   // a fixed place in the world instead; ClearTargetTransform removes it
   public void SetWarpTarget(string name, Vector3 position, Quaternion rotation) { ... }   // where the root, or the window's contact joint, lands
   public void ClearWarpTarget(string name) { ... }
}
```

over native functions that do what `PlayerCharacter` does to the component, with names encoded to UTF-8 on the stack, as `Input` does, so setting an input each frame does not allocate. As scripts run before animation in the frame, an input set or trigger fired in `OnUpdate` reaches the graph in the same frame's update. The same split holds for physics: the `RigidBody`, `CharacterController` and joint structs are generated with the components' settings, and the hand-written halves in `Physics/` add what the simulation does (see [Physics from scripts](#physics-from-scripts)). Transforms, with their whole-transform reads and world space, stay hand-written on `Entity`; the generated `Transform` struct has the same local fields, for symmetry with the other components.

**Side effects need no hooks.** A setter writes the component and nothing else. Systems that keep derived state already notice changes: physics compares each body with the components it was built from every step and rebuilds it when they differ (see [Physics.md](Physics.md)). That also means a script setting a collider's field every frame rebuilds its body every frame.

**Cost.** Each access is one call through a function pointer, an entity check, `tryGet`, and a type check and indirect call to reach the field: about what a transform property costs. A script that touches many fields of one component each frame could later have a whole-component get and set, copying a generated struct.

**When it is generated.** A small tool, `tools/PikzelScriptComponents`, registers the engine's components as the editor and `PikzelRun` do and writes `Components.g.cs`. The build runs it before building `Pikzel.Managed` (a custom command in `src/Pikzel.Managed/CMakeLists.txt`); the tool links the engine, so it is rebuilt, and runs again, whenever the engine changes, and a changed registration changes the C# API in the same build. It writes the file only when its contents differ, so an unchanged engine does not rebuild the managed assembly; the build tracks a stamp file rather than the output for the same reason. The executables that host scripts depend on `Pikzel.Managed`, rather than the engine library: the engine depending on the managed assembly, built by a tool that links the engine, would be a cycle.

The generated file is checked in rather than only built. It can be read, and reviewed in a diff when a component changes, without building; it lets `Pikzel.Managed` build with the tools turned off (`PKZL_BUILD_TOOLS`); and a test regenerates it from the engine's registry and fails if it differs from the checked-in file, so a component changed without rebuilding is caught.

**Not done yet.** A game's own components are not generated: a game that registers components of its own would need the editor, which already builds the game's script project, to write that project's wrappers from its own registry first, with the same function, and the ScriptSystem to resolve a second table. Nothing in the native side would change.

**Gaps found writing the C# character.** Rewriting the C++ `PlayerCharacter` as a script went through without new engine code, but showed what is still missing:

- **No active camera.** `PlayerCharacter` steers by the camera the `CameraSystem` renders through, which a script could not ask for, so `ThirdPersonPlayer` had a `Camera` field set in the editor. Scripts now have `Cameras.Active` (see [The C# API](#the-c-api)).
- **The graph is opaque.** A script can set an Animator's inputs, but cannot list the graph's inputs, read their defaults, see which state a state machine is in, or read the playing time (`Time` and `PlaybackRate` are runtime fields that are not registered). A misspelt input name is silently ignored, as it is in C++. (`SkeletonPose` had no fields scripts see either; its hand-written half now reads and overrides joints, see [Procedural animation](#procedural-animation).)
- **`Environment` hid `System.Environment`.** The generated `Pikzel.Environment` component clashed with `System.Environment` in a file with `using System;` and `using Pikzel;`. The component is now `SkyLight` (see [SceneRenderer.md](SceneRenderer.md#sky-light)).

### Swapping materials

`MeshInstance.SetMaterial(submesh, material)` draws one part of an entity's mesh with another material in place of the mesh's own, and `Material.Null` gives it back: a lamp that turns red, a crate that is highlighted. It writes the same per-instance override the properties panel does (`MeshInstance::Materials`, see [Materials](AssetSystem.md#materials)), so other entities with the same mesh are not changed. The component leaves the list out of its generated wrapper, as it does every `List`, so this is hand-written (`Components/MeshInstance.cs`).

**Loading.** The renderer does not draw a mesh until all of its materials are on the GPU, so that a model does not first appear in the wrong colours. Swapping in a material that has never been drawn would therefore make the mesh vanish for a few frames. The materials a script's fields name are known before it runs, so they are loaded early: the player and the editor pass `ListScriptMaterials(scene)` to `SceneRenderer::RequestMaterials` as a scene starts, and `ScriptSystem::GetCreatedMaterials()` each frame, for scripts spawned with a prefab. The script system says which materials, and the program that has both passes them on, so neither scripting nor the renderer knows the other. A material named only in code (`new Material(id)`) is not found this way.

**Whole materials only.** A script cannot change a material's colour, say. The material is shared by everything drawn with it, and a value per entity would need a buffer of per-draw data in the renderer, whose push constants are full. Swapping covers states (off, warning, alarm), but not a smooth fade between them.

### Debug drawing

`DebugDraw` draws lines over the scene, in world space, ignoring depth: where a ray was cast, what a character aims at, how far it looks. Each is one call to `drawLine`, which adds a `DebugLine` (`Renderer/DebugLine.h`) to a list the `ScriptSystem` keeps. The shapes (`Cross`, `Circle`, `Sphere`, `Box`) are made of lines on the managed side, so the native API stays one function.

A line lasts one frame. The script system clears the list as each frame's scripts start, so a script draws what it wants seen every frame, from `OnUpdate` or a physics event handler; event handlers run later in the same frame (in `LateUpdate`), so their lines are kept with `OnUpdate`'s. The alternative, lines with a duration, would need each line to carry a lifetime and the list to age them, and gives little over drawing the line again; a script that wants a line to stay can keep it and redraw it. While the game is paused scripts do not run, so the last frame's lines stay on screen, which is when they are most useful to look at. Stopping play clears them.

The script system only collects the lines (`ScriptSystem::GetDebugLines`); whoever shows the scene decides whether to draw them, by passing them to the renderer in `SceneView::debugLines`. The editor adds them to its viewport's other debug lines when the toolbar's *Scripts* view is on, which it is by default: a script only draws lines someone asked for. A game running headlessly never draws them, and pays only for the list.

A line with a coordinate or color that is not finite is refused, since the renderer would draw it as a streak across the screen, or not at all, with nothing to say why. A frame's lines are limited (`ScriptDebugLines::MaxLines`, 100,000), so a script drawing in a runaway loop logs a warning, once, rather than filling memory. Colors are linear, as the renderer's are, with alpha.

### Hierarchy, prefabs and sound

These are what a game needs to change its scene while it runs: pick an item up into a hand, fire a bullet, play a shot's sound at the muzzle.

**The hierarchy.** `Entity.Parent` is the entity's parent, or `Entity.Null` at the root. `SetParent(parent, keepWorldTransform = true)` moves the entity under another, or to the root when given `Entity.Null`. Keeping the world transform is the default, because the usual reason to reparent at run time is to attach something where it already is (an item into a hand, a passenger onto a platform), and that needs its local transform worked out again relative to the new parent (`RelativeTransform`), as the editor does when an entity is dragged in the hierarchy. With `false` the local transform is kept, so the entity jumps to the same offset from its new parent: what a script that places the entity itself straight afterwards wants. A move that would make the entity its own ancestor is refused and logged; the hierarchy stays a tree (see [Scene.md](Scene.md)). `GetChildren()` returns the direct children in the scene's order, and `FindChild(name)` the first direct child with that name, the way to reach a socket such as a gun's `Muzzle` without searching the whole scene.

`GetChildren` asks the engine to fill an array on the stack, 16 entries, and asks again with one big enough when there are more, so the common case allocates only the returned array.

**Spawning prefabs.** A script field of type `Prefab` names a prefab asset, picked in the properties panel from the project's prefabs and saved as the asset's id (see [Script fields](#script-fields)). `Instantiate(position, rotation, parent)` makes a copy of it in the running scene, its root placed at that world position and rotation and under the parent if one is given, and returns the root; `Instantiate(parent)` keeps the prefab's own transform, relative to the parent. The copy is an ordinary prefab instance, made by the same `InstantiatePrefab` the editor uses (see [Scene.md](Scene.md#prefabs)), so its scripts get `OnCreate` in the next frame, as any new entity's do, and its colliders and bodies are built by the next physics step.

Prefabs are loaded through a `PrefabLibrary` (`Scene/PrefabLibrary.h`) that the `ScriptSystem` owns: the first instantiation of a prefab loads it from the asset manager, and later ones reuse the parsed scene. The library is the one the editor uses to keep the versions its instances follow; it moved from the editor into the runtime when scripts needed it, rather than scripts having a second cache. It is cleared when play stops, so a prefab recompiled between plays is loaded again. Loading is synchronous, on the main thread, the first time: a game that spawns something large mid-play would want to load it earlier, which a script can do by spawning one copy in `OnCreate`. A prefab that cannot be loaded is logged once, and `Instantiate` returns `Entity.Null`, as it does for `Prefab.Null`.

A bullet is fired in the frame it is spawned: `Instantiate`, then set its `RigidBody.LinearVelocity`. Its body does not exist until the next physics step, so the physics world keeps velocities given to an entity with no body yet and gives them to the body when it is made (see "Moving dynamic bodies" in [Physics.md](Physics.md)).

Because a scene refers to the prefabs its scripts' fields name, they are among the scene's dependencies: the Script component lists its `Prefab`, `Font`, `Texture`, `Scene`, `AudioClip` and `Material` fields' ids through the component registry's asset reference visitor (`ComponentDescription::visitAssetReferences`), beside fields marked `FieldHint::Asset`. A prefab a scene's scripts use is therefore compiled with the scene, and a scene is recompiled when it changes (see [AssetSystem.md](AssetSystem.md)).

**Sound.** `AudioEmitter.Play()` starts the emitter's clip, overlapping any voice it is already playing, `PlayOneShot(clip, volume, pitch)` starts a voice of another clip from the emitter, `Stop()` fades out every voice it plays, and `IsPlaying` is whether one plays or has been asked for. A one-shot's volume and pitch multiply the emitter's, for that voice only, so one emitter on a character plays all of its footsteps, each a clip picked from an `AudioClip` list field at a slightly different pitch; it never loops, and an `AudioClip.Null` clip, or a negative volume or pitch, is logged and ignored. They are the `AudioSystem`'s own requests (see [Audio.md](Audio.md)), carried out at the end of the frame, so a sound played from a script is placed and attenuated like any other emitter. A one-shot sound at a point, such as a shot at a gun's muzzle, is an emitter on an entity there: a child of the gun, which follows it. Calling them on an entity with no AudioEmitter is logged once per entity, like other missing components, and where there is no audio device the requests are dropped.

### Threading

Everything here runs on the main thread, in the world's gameplay step, like the rest of gameplay. Scripts may start threads or tasks of their own, but the engine API is only usable from inside the frame's call: from anywhere else it throws (see [Calling the engine](#calling-the-engine)).

## Physics from scripts

Scripts reach the physics world through the same flat function table as everything else (`ScriptPhysicsApi.cpp` on the native side, `src/Pikzel.Managed/Physics/` on the managed side), and are told what happened in each frame's physics step through event handlers on `Script`. The C# API mirrors `PhysicsWorld` (see [Physics.md](Physics.md)): where the engine has no behaviour, neither do scripts.

### Bodies, characters and joints

Each is a small `readonly struct` holding the entity, got from a property on `Entity`. They hold no state of their own: every property is a call to the engine, made when it is read, so a struct kept in a field stays correct as the body changes. A `RigidBody` whose entity has no dynamic body reads zeros and ignores pushes, as `PhysicsWorld` does; a character or joint struct whose entity lacks the component does nothing, and logs that it is missing, once per entity and kind.

Each has `Exists`, which says whether the entity has the component (a `RigidBody`, a `CharacterController`, a joint of that kind) without logging when it does not: asking is not a mistake, using is. For a `RigidBody` that is the component, not the body: a collider without a `RigidBody` is a static body, which scripts have nothing to drive on, and a `RigidBody` exists from the frame it is added, before the physics step builds its body (when `SimulatedType` is still `None`).

- **`RigidBody`**: `SimulatedType` (`BodyType.None` before the body is built, on the first physics step after the entity gets its collider; `Type` is the component's setting, which the body follows from the next step), `Mass`, `LinearVelocity` and `AngularVelocity` (get and set), `ApplyForce`, `ApplyImpulse` (each at the centre of mass, or at a world point), `ApplyTorque` and `ApplyAngularImpulse`. Forces are accumulated over the frame and applied at each of the next physics update's fixed steps, so a force applied every frame is a steady force whatever the frame rate (see "Moving dynamic bodies" in [Physics.md](Physics.md)).
- **`Entity.Teleport(position)`** puts a body or character somewhere at rest, with no sweep: a respawn.
- **`CharacterController`**: `Move(displacement)` asks to move this frame, by moving the Transform, the way the engine's `PlayerCharacter` does, so physics sweeps the capsule there (kinematic) or takes the move as the velocity to reach (dynamic). `Jump(speed)` launches it if it is on the ground, and returns whether it did. `State` reads, in one call, what the last physics step found: `IsGrounded`, `HasGround`, `GroundNormal`, `GroundVelocity`, `VerticalSpeed` and `IsDynamic`; `VerticalSpeed` can also be set. The ground normal comes from the character's ground probe (`PhysicsWorld::InspectGroundProbe`). `IsSuspended` takes the character out of the physics world and puts it back (`PhysicsWorld::SetCharacterSuspended`): while suspended its capsule is gone, so it neither collides nor falls, and its Transform is left to whatever moves it. That is for moves that root motion carries where a capsule cannot follow, a climb up a wall or a vault over a rail: the script suspends the character and turns on the Animator's root motion for the move, and puts it back when the move ends, where it starts again at rest. A ragdoll suspends its character the same way, and puts it back when it stops simulating, so a script should not suspend a character whose ragdoll is on.
- **`Ragdoll`**: its generated `Mode` says who moves the bones: `RagdollMode.Animated`, `Powered` or `Falling` (see [The three modes](Physics.md#the-three-modes)). To make a character fall, set `Strength` (0 for limp) and then `Mode = RagdollMode.Falling`; to get it up, set `Mode` to `Animated` or `Powered`. The hand-written half pushes its bones: `ApplyImpulse(bone, impulse)` (through the bone's centre of mass, or a world point) and `ApplyAngularImpulse(bone, impulse)`, kept until the frame's physics step and given to the bones once they simulate, so a script can make a character fall and push it in the same `OnUpdate`, before its bodies are dynamic (see `RagdollSystem::ApplyImpulse`). `StartMoving(earlierPose, elapsed)` sets `Mode` to `Falling` at a speed the script chooses: the speed that takes the skeleton from `earlierPose` (every joint, in model space) to this frame's pose in `elapsed` seconds. It is for a script that poses a fall itself, with joint overrides, and then lets the ragdoll take over (see [Animation.md](Animation.md#starting-to-fall)). Bones are numbered as the ragdoll asset lists them, the number a hit gives (`PhysicsHit.Bone`); `BoneCount`, `FindBone(jointName)` and `GetBoneName(bone)` read the asset, and `TryGetBonePose` and `TryGetFacing` (on its back or front, for choosing a get-up) the bodies, while there are any. A typical use is a player script that goes limp on a key, when `OnContactHit` reports something heavy hitting it hard, or when a blast makes it fall, and gets up with a clip chosen by `TryGetFacing` (see [Animation.md](Animation.md#getting-up-blending-back)). A powered ragdoll needs nothing hand-written: the generated `Mode`, `Strength`, `HitStrength`, `RecoveryTime` and `KnockdownDistance` set it up, `ApplyImpulse` on a bone starts its hit reaction, and `Recovery`, `Deviation` and `IsKnockedDown` read it back (see [Animation.md](Animation.md#powered)). Shooting or shoving a character works that way, and a player script that can go limp sets `Mode` to `Animated` to get up, and to `Powered` once it is up.
- **`FootPlacement`** needs nothing hand-written either: its generated settings (ray lengths, limits, speeds, `Weight`) and read-only runtime state (`BodyOffset`, `BodyPitch`, `BodyRoll`, `GroundedLegCount`) are all a script uses. Its `Legs` list is not generated, as no list is; a script that needs each leg would need hand-written accessors, as the Animator's collections have. A player script typically eases `Weight` to nothing while `CharacterController.IsGrounded` is false, and back on landing (see [IK.md](IK.md#foot-placement)).
- **Joints**: `HingeJoint`, `SliderJoint`, `BallJoint`, `FixedJoint`, `DistanceJoint` and `WheelJoint`, with `Exists`, `IsBroken`, and each kind's motor, spring target and current reading: a hinge's `IsMotorEnabled`, `MotorSpeed`, `MaxMotorTorque`, `TargetAngle` and `CurrentAngle`, for example. Setting `IsBroken` to false mends a broken joint, as clearing it in the editor does; setting it to true breaks it, without an `OnJointBreak` (the script did it, and knows).

Each of these structs is the component's generated wrapper (see [Component access](#component-access)), with a hand-written half in `src/Pikzel.Managed/Physics/`. The generated half has the component's fields: a `RigidBody`'s `Type`, damping and `GravityScale`, a `CharacterController`'s shape and movement settings, and every joint setting and reading, with the `Current` readings read only. The hand-written half has what the simulation does: velocities, forces, `Move`, `Jump`, `State`. Joints need nothing hand-written beyond `Exists`. Settings are written to the component, and the physics world passes them to Box3D before its next step, as it does for an edit in the editor.

Before phase 6, the joint settings went through native functions of their own, taking the joint's kind and a field enum that the engine mapped to the component's member. The generic field functions replaced them: they reach the same members through the registry's descriptions, refuse a read-only field in the same way, and cover every other component's settings too, so the physics API keeps only what is not a field.

### Queries

`Physics.CastRay(origin, direction, maxDistance, out PhysicsHit hit, layerMask, ignored)`, `Physics.CastSphere(origin, radius, direction, maxDistance, out hit, layerMask, ignored)` and `Physics.CastCapsule(start, end, radius, direction, maxDistance, out hit, layerMask, ignored)` return whether something was hit, with the entity, point, normal and distance in a plain struct. A ragdoll's bodies are hit as their character, with the bone in `PhysicsHit.Bone` (-1 for anything else). `Physics.OverlapSphere(center, radius, Span<Entity> results, layerMask)` writes the entities it finds into the caller's span and returns how many there are, which may be more than the span holds: only that many are written.

Why a span rather than returning an array or a list? A query run every frame, such as a character looking for things to grab, would otherwise allocate every frame, and garbage made every frame is what makes a .NET game stutter when the collector runs. With a span the caller chooses the storage: `stackalloc Entity[16]`, or an array kept in a field, allocated once. The native side fills a vector it keeps for the purpose (`ScriptContext::queryResults`) and copies the handles out, so neither side allocates per call in steady use. `Entity` is exactly its 64-bit handle (checked when the host starts), so the native side writes handles straight into the span's memory, pinned for the call. Returning the full count lets a caller with too small a span notice, and try again with a larger one.

`Physics.GetSensorOverlaps(sensor, Span<Entity> results)` lists what is inside a sensor as of the last physics step, in the same way: everything it has told of entering and not yet of leaving, kinematic characters included (Box3D's sensors cannot see them, as they have no shape; the physics world finds the sensors each one is in as it moves it, and the query adds those). An entity destroyed since the step is left out, as it would be from events. A pressure plate asking whether the player is on it when a button is pressed is the typical use.

Layers are named in the project (see "Collision layers" in [Physics.md](Physics.md)); queries take masks, with all layers the default. `Physics.GetLayerMask("Player", "Enemy")` turns names into a mask, warning about a name the project does not have (which adds nothing to the mask), and `Physics.GetLayer(name)` gives one layer's index, or -1. Each name is a call to the engine, so a script resolves its masks once, in `OnCreate`, and keeps them in fields.

`ignored`, usually the script's own entity, is skipped, so a ray cast from inside a body does not hit that body. A stale handle there is ignored silently, as nothing can be hit by a destroyed entity anyway.

`Physics.Blast(center, radius, speed, spin, lift, layerMask, isSwitchingOn)` is not a query but sits with them: it throws the dynamic bodies within the radius outwards at once, and makes the characters with ragdolls that it reaches fall, with their `KnockdownStrength`, throwing them bone by bone, at the frame's physics step (`RagdollSystem::ApplyBlast`). It is the engine's, not a script helper, because it needs each bone's mass and the ragdolls' pending impulses, which only the `RagdollSystem` has.

### Physics events

`Script` has a virtual method for each kind of physics event:

```csharp
protected virtual void OnSensorEnter(Entity other);
protected virtual void OnSensorExit(Entity other);
protected virtual void OnContactBegin(Entity other);
protected virtual void OnContactEnd(Entity other);
protected virtual void OnContactHit(ContactHit hit);      // other, point, normal, approach speed
protected virtual void OnJointBreak(JointBreak jointBreak); // joint entity, connected body, kind
```

**Who is told.** Both sides of every event, if they have a script:

- A sensor event goes to the sensor's script, with the visitor as `other`, *and* to the visitor's, with the sensor as `other`. A coin wants to know that the player touched it; a player may equally want to know which zone it walked into. Telling only the sensor would force the second kind of script to be written backwards, as a script on every zone reporting to the player.
- A contact begin, end or hit goes to both entities' scripts. A hit's normal is given pointing from the receiver towards `other`, so each side reads it the same way; the approach speed is the same for both. Hits are contacts that closed faster than `PhysicsWorld::HitSpeedThreshold` (1 m/s).
- A joint break goes to the script of the entity with the joint, and to that of the body it connected, unless that is the world. `JointBreak.JointEntity` says which one has the joint, and `ConnectedBody` the other.

**When.** Events are delivered once a frame, after the physics step, in the gameplay systems' late update (see [Scene.md](Scene.md#the-world-running-a-scene)). So a frame runs every script's `OnUpdate`, then animation and physics, then the frame's events, and the next frame's `OnUpdate` sees what the handlers did. A handler sees the bodies where the step left them, and a change it makes (a velocity, a teleport, a destroyed coin) takes effect at the next step. Within a frame, events come by kind, sensor events first, then contact begins and ends, then hits, then joint breaks, and within each kind in the order physics reported them; each event goes to its first entity's script, then the second's. Physics reports every fixed step's events together, so a frame that took two steps delivers both steps' events.

**One call.** All of a frame's events, animation events too (see [Animation events](#animation-events)), go to managed code in one call, `ManagedApi::deliverEvents`, with arrays of plain `ScriptAnimationEvent` and `ScriptPhysicsEvent` records, each naming its receiver; the managed side looks up the receiver's instance and calls the handler. That keeps the reasoning of [Batching](#batching): a frame costs at most two transitions into managed code, one for the lifecycle and `OnUpdate` and one for events and `OnLateUpdate`, however many scripts and events there are. The second call is made even in a frame with no events, as every script's `OnLateUpdate` rides on it; once its events are delivered, it runs `OnLateUpdate` on the instances `OnUpdate` ran on, in the same order, so a late update sees what the handlers did. The events cannot ride in the first call, as phase 3 was first planned, because they do not exist yet when it is made: `OnUpdate` runs before physics steps. Delivering them in the next frame's call instead would save a transition, but would make every handler a frame late, and would have scripts react to a contact after their own `OnUpdate` had already acted as if it had not happened.

**Stale entities.** An event is built only for an entity with a script instance, and only while both its entities are alive. One whose entity was destroyed after the step (by a gameplay system, or a script) is dropped on the native side, so `other` is always a valid entity when a handler runs. A `JointBreak` with the world as its other side has a null `ConnectedBody`.

**No "stay" event.** There is no `OnSensorStay` called every frame for everything inside every sensor. A script that wants to know what is inside asks, with `Physics.GetSensorOverlaps`, when it wants to know: every frame if it must, or only when a button is pressed. A stay event would cost every sensor with a scripted visitor an event, and a handler call, every frame, whether or not anything listens, and would turn the one batched call of rare events into a steady stream; most sensors (pickups, kill zones, exits) only care about entering. A query also cannot fall out of step with the scene, as a script's own list kept from enter and exit events can when a visitor is destroyed or teleported away between them. Enter and exit stay events, for the moment something changes.

**Exceptions** in a handler are treated like those in `OnUpdate`: logged with the script's class, its entity and the handler's name, and that instance is disabled. The rest of the frame's events still go to every other script.

### Destroying entities

`Entity.Destroy()` destroys an entity, and everything below it in the hierarchy, at the end of the current call into managed code: once every script has had its `OnUpdate`, or every event handler has run. Destroying at once would pull an entity out from under scripts later in the same batch, which may still hold it (another coin's handler, told about the same contact) and would then see it vanish mid-frame, depending on the order scripts happen to run in. Deferred, every script in the batch sees the same world, and the destroyed entity's own script gets its `OnDestroy` in the next frame, as for any entity destroyed by the engine.

### Running a game headlessly

`PikzelRun` (`tools/PikzelRun`) plays a project's scene with no window, with input from the command line or a file, and records what happened:

```
PikzelRun <project directory> <scene> [--build] [--frames N] [--hold Key:start-end]... [--input script.txt]
          [--trace Entity:Component.field]... [--trace-file out.csv]
          [--screenshot frame:out.png]... [--size WxH] [--camera x,y,z:x,y,z]
          [--audio out.wav] [--watch]
```

It loads the project's settings, compiled assets and built scripts as the editor's Play does, through a `GameSession` (see [The world](Scene.md#the-world-running-a-scene) in Scene.md), and runs N frames of 1/60 s. The scene is named by its path in the `Assets` folder, and loaded as a game would load it: the compiled scene asset, through the asset manager (see [Scenes](AssetSystem.md#scenes) in AssetSystem.md). A scene changed since it was compiled plays as it was compiled, with a warning. A small game written entirely in C# can be played through this way: say, a character walked and jumped by a `PlayerController`, coins collected through sensors, lava that respawns the player by teleporting it, a pressure plate that drives a hinged door's motor, and an exit that logs the win, laid out so that holding W walks straight through:

```
PikzelRun MyProject Level.pkscene --frames 600 --hold W:0-600
```

`--build` compiles the assets that have changed and builds the scripts first, so that one command goes from an edit to its result. If anything fails to build, nothing is played and the program exits with 1: a run of the version before would look like a run of this one. Without it, the assets and scripts are used as they were last built.

**Input.** `--hold` holds a key. `--input` reads a file that can work every control, a line for each thing done, with the names a project's bindings have in `Project.json`:

```
# Frames   Control
0-240      gamepadAxis LeftY 1
60-90      mouseAxis MoveX 8
120        key Space
200        cursor 640 365
201        mouseButton Left
```

A range does not include its last frame, and one number is that frame alone, which is a tap. `mouseAxis` is an amount every frame. `cursor` is in the view's pixels, for clicking on the game's UI, so it depends on `--size` (1280x720 unless given), which the UI is laid out in even when nothing is drawn. It has an effect only while the game shows the cursor, as in the player. The format is in `InputScript.h`. It drives devices rather than input actions, so that a project's bindings, dead zones and scales are tested too.

**Tracing.** `--trace` records a value after every frame, and `--trace-file` says where the table goes, as CSV with a row for each frame. A value is named by its entity, component and field, as the scene file names them:

| `--trace` | Records |
|---|---|
| `Player:Transform.translation` | A component's field |
| `Player:WorldTransform.translation` | Where the entity is in the world (or its `rotation` or `scale`) |
| `Player:Animator.inputs.Speed` | One entry of a field that holds values by name |
| `Player:Script.Health` | A field the entity's script exposes, as it is now |

It answers what a temporary `Log.Info` in a script would, without changing the script. An entity may be named by its id instead, for one of several with the same name. It is looked for every frame, so it may be spawned part way through, or be in a scene the game changes to; its cells are empty meanwhile. A value that never appears in the whole run is most likely a mistake in a name, so it makes the program exit with 1. A script's private fields cannot be traced unless they are marked `[SerializeField]`.

**Screenshots.** `--screenshot 120:out.png` saves what the player would show after frame 120, with the game's UI: the same moment as the trace's row for that frame. `--camera 0,60,-10:0,0,-10` looks from the first point at the second instead of through the game's camera, such as straight down for a plan of a level. Pictures need a GPU, but no window; a run without them uses no graphics device. Two things differ from the player, so that a picture depends only on the frame it is of (see `ScreenshotRenderer.h`): everything is loaded before it is drawn, rather than streamed in, and automatic exposure is measured for each picture, rather than adapting from the frames before.

For example, to change a jump and see what it did:

```
PikzelRun MyProject Level.pkscene --build --frames 180 --hold W:0-180 --hold Space:60-62 --trace Player:WorldTransform.translation --trace-file jump.csv --screenshot 75:jump.png
```

`--audio` records the sound (see [Audio.md](Audio.md#headless-and-tests)).

`--watch` plays in real time, 60 frames a second, and watches and rebuilds the scripts as the editor does, hot reloading them between frames: a way to see a reload, and its log, without the editor.

### Known gaps

Found while writing test scenes in C# (a small game like the one above, and a player that goes limp as a ragdoll):

- **Kinematic characters pushed without limit.** A kinematic character pushed any dynamic body in its way as if infinitely heavy, so a hinged door held shut by its motor needed 200 kN m to resist a character walking into it. `CharacterController.MaxPushForce` now limits how hard it shoves (see "Pushing" in [Physics.md](Physics.md)), and such a door holds with 5 kN m.
- **A teleported body stayed asleep.** `Entity.Teleport` moved a dynamic body that had come to rest without waking it, so a ball teleported above the player hung in the air. Teleporting now wakes it (see "Teleporting" in [Physics.md](Physics.md)).
- **No clip time or length for scripts.** A script cannot read an Animator's `Time` or a clip's length, so a ragdoll player's get-up is a state machine whose clip states return to locomotion at their end, rather than a script switching the Animator's clip and waiting for it; the script only locks movement for a fixed `GetUpTime`. Scripts are now told of animation events (see [Animation events](#animation-events)), so a script can wait for an event placed at a clip's end, or for a state to be exited, instead; reading the time itself is still missing.
- **Thin floor sensors missed characters.** A character's capsule rides its step height above the ground, so a sensor lying flat on the floor never saw it. Sensors now see a capsule that reaches the character's feet (see "Sensors at floor level" in [Physics.md](Physics.md)), so a thin plate or kill plane works.

## Procedural animation

A script that animates a character itself (a rig of its own simulated in `OnFixedUpdate`, a look-at, a creature whose limbs follow a physics toy) needs to pose the skeleton's joints. Joints are not entities (see [Animation.md](Animation.md)), so this is done through the entity's `SkeletonPose`, by joint index, with a C# half written by hand (`src/Pikzel.Managed/Components/SkeletonPose.cs`) over six native functions (`ScriptSkeletonApi.cpp`):

```csharp
public class Nod : Script {
   private int _head = -1;

   protected override void OnUpdate(float deltaTime) {
      SkeletonPose skeleton = Entity.Get<SkeletonPose>();
      if (_head < 0) {
         _head = skeleton.FindJoint("Head"); // -1 until the skeleton has loaded
         return;
      }
      JointTransform head = skeleton.GetJointTransform(_head);
      head.Rotation = Quaternion.Concatenate(head.Rotation, Quaternion.CreateFromAxisAngle(Vector3.UnitX, 0.3f * MathF.Sin(Time.ElapsedTime)));
      skeleton.SetJointTransform(_head, head);
   }
}
```

- **Joints** are numbered as the skeleton lists them, parents first: `JointCount`, `FindJoint(name)` and `GetJointName(joint)`. A skeleton has no joints until its asset has loaded, a frame or two into play; until then `JointCount` is 0 and every joint is refused without a word, as a script cannot know when loading ends. A joint out of range once loaded is a mistake, and logged.
- **Transforms** are `JointTransform`s (translation, rotation, scale) in the skeleton's model space: the space of the entity with the `SkeletonPose`, as `SkeletonPose::ModelPose` holds them. Model space rather than world space because it is what the pose is stored in, and does not change as the character moves; a script working in world space takes its positions into the entity's space first. `JointTransform` has exactly `ScriptTransform`'s layout, and is passed by pointer, as `Entity`'s transforms are; `Initialize` checks that its size matches.
- **Reading** (`GetJointTransform`, or `GetJointTransforms(first, span)` for a run of joints in one call) gives a joint's override if it has one, so a script reads back what it set this frame, or else its place in the pose as last posed: during `OnUpdate`, last frame's final pose, after animation, ragdolls and foot placement.
- **Writing** (`SetJointTransform`, `SetJointTransforms(span)` for the whole skeleton from joint 0, or `SetJointTransforms(joints, transforms)` for some) overrides joints. A batch is checked whole first: a joint out of range, or a transform that is not finite or has a zero rotation, refuses all of it, rather than leaving a pose half set. Posing a skeleton of 60 joints from a simulation is one call, not 60. `ClearJointOverride(joint)` and `ClearJointOverrides()` give joints back to animation.

**Overrides, not writes into the pose.** Scripts run in the gameplay step, before animation (see [Scene.md](Scene.md#the-world-running-a-scene)), and the animation system starts each frame by putting every skeleton in its rest pose and playing its clips over it. A joint written straight into `ModelPose` from `OnUpdate` would be gone a moment later. The ragdoll system has the same problem, and solves it by writing after physics (`RagdollSystem::UpdateAfterPhysics`); scripts cannot, as they run once, before. So a script's writes are kept as overrides on the component, `SkeletonPose::JointOverrides`, one optional model space transform per joint, and the animation system sets them over the pose at the end of its update, once every Animator has posed its skeleton, and before sockets follow the joints (`AnimationSystem::ApplyJointOverrides`). That places them:

- **after animation**, so they win over clips and graphs, joint by joint: a script can override the head and leave the rest to the locomotion clip;
- **before physics**, so a ragdoll that is following the animation follows them too, and a simulated ragdoll, which replaces the animated pose, replaces them as well;
- **before foot placement**, which adjusts the final pose to the ground, overrides included.

A joint that is not overridden keeps its place *relative to its parent* in the animated pose, so it follows an overridden parent: override the upper arm and the forearm and hand come with it. That costs a pass over the skeleton in joint order, carrying along only the joints below an overridden one; the rest keep their model space transforms untouched. A model space override that left children where the clip put them would tear the mesh apart at every joint a script turned.

Overrides **last until cleared**, rather than for one frame. While the game is paused, scripts do not run but skeletons are still posed every frame, so an override that lasted one frame would snap a procedurally posed character back to its rest pose the moment the game paused. A script that drives a skeleton every frame simply sets it every frame; one that hands it back to its Animator clears it. Overrides are runtime state, not saved: the world clears them when play stops, and the animation system drops them if the skeleton changes under them (their count no longer matches its joints).

## Animation events

A clip's events (a footstep, a weapon released) and a graph's states entered and exited are listed on the Animator after each animation update (`Animator::Events`, see [Animation.md](Animation.md#events)). Scripts are told of them through one handler on `Script`:

```csharp
public class Footsteps : Script {
   protected override void OnAnimationEvent(AnimationEvent animationEvent) {
      if (animationEvent.Kind == AnimationEventKind.Clip && animationEvent.Name == "Footstep") {
         // Find the ground under the foot, choose a sound for it, kick up dust...
      }
   }
}
```

`AnimationEvent` has the `Kind` (`Clip`, `StateEntered` or `StateExited`), the `Name` (the clip event's, as authored in the clip viewer, or the state's, as named in the graph) and, for a clip event, the `Clip` it came from, which tells apart the same event in two clips a graph is blending. For a state entered, `TimeInState` is how much of the frame the state has already played, in seconds of game time.

**Taking over from root motion.** A move that moves the character by its clip's root motion rarely ends exactly at the end of a frame. An inertialized At End transition splits that frame (see [Animation.md](Animation.md#state-machines)): the clip plays to its end, and the state entered plays the rest. If that state has no root motion, the character stands still for the rest of the frame, up to a whole one, which at a sprint shows as a hitch. The handler for `StateEntered` can fill the gap, as it runs before the frame is drawn: `Entity.WorldTranslation += velocity * animationEvent.TimeInState`. That move comes after the frame's physics step, so the next step measures it together with the next frame's own. A suspended `CharacterController` resumes at the speed it was last measured at, so keep it suspended for a further frame at a steady velocity before putting it back.

**Why scripts, and not audio or effects directly.** An event says only what happened. What it means is the game's to decide: a footstep's sound depends on the ground under the foot, which only a physics query can tell, and on whether the character is sneaking; the same footstep may also raise dust and be heard by enemies. Handing events to gameplay keeps the audio system knowing nothing of animation, and gives one place where an event fans out to everything that reacts to it. Engines often add a shortcut for the commonest case, a component that plays a sound cue for an event by name, so that every character does not need a script for its footsteps. If Pikzel gets one, it belongs in gameplay, between animation and audio, not inside either.

**Who is told.** The script on the entity with the Animator. That entity is the character, the one root motion moves and tools and scripts look for (see [Animation.md](Animation.md#in-the-scene)), so it is where a script that reacts to the character's own animation belongs. An event is not sent anywhere else: a script elsewhere that wants a character's events reads them from a script on the character, as it would any other state of it.

**When.** With the frame's physics events, in the same call after the physics step (see [Physics events](#physics-events)), and before them, as animation ran first. A handler runs in the frame its Animator passed the event, after the pose is final, so a dust puff placed at the foot's joint lands where the foot is drawn. Events in the call come in the scene's order of Animators, and each Animator's in the order its update passed them. A clip that loops several times in a long frame passes its events once for each loop, as `Animator::Events` lists them, and a time set directly (scrubbing in the clip viewer) passes none.

**Names cross as text.** Each event's name is copied into one buffer for the call, and the records point into it by offset, not into the Animators: a handler may remove an Animator, or add a component that moves every Animator in the scene's storage, and the events still to be delivered must not point into memory that has moved. The managed side makes a `string` of each name, an allocation per event. A character passes a few events a second, so this costs nothing measurable; a cache of names already seen would remove it if profiling ever said otherwise.

**Exceptions** in the handler disable the script, as in `OnUpdate`, and the rest of the frame's events still go to every other script.

## Hot reload

Scripts are rebuilt and reloaded while the game plays: save a script in the IDE, and within a couple of seconds the running game is using the new code, with every script's fields as they were. In edit mode the same reload just updates the script classes the properties panel offers.

### The sequence

1. **Notice the change.** `ScriptBuilder::PollForChanges` looks at the Scripts folder at most four times a second (see [Noticing changes](#noticing-changes)).
2. **Build in the background.** `StartBuild` runs `dotnet build` on a thread of its own, and copies the output to a folder of its own (see [Loading a copy](#loading-a-copy)). The game carries on running the old scripts meanwhile.
3. **Take the result between frames.** The editor (and `PikzelRun --watch`) checks for a finished build at the top of its loop, before the frame's `World::Update`. A failed build is logged, and nothing else happens: the old scripts carry on.
4. **Reload.** `ScriptSystem::ReloadScripts` makes one call into managed code, `ManagedApi::loadGameAssembly`, with the new assembly's path and the list of every instance the system has asked for (`ScriptLoad`). On the managed side (`ScriptRuntime.LoadGameAssembly`):
   1. The new assembly is loaded into a new `GameLoadContext`, and its script classes found. If that fails, the call fails here, and nothing has changed.
   2. Each enabled instance gets `OnBeforeReload`, and its fields are saved as JSON text (`ScriptFields.Capture`).
   3. Every reference to the old assembly is dropped: the instance table, the class table, the context. The context is told to `Unload`.
   4. The engine's list is recreated from the new classes: constructor, fields restored (`ScriptFields.Restore`), `OnAfterReload`. An instance that had nothing saved (it had been disabled by an exception, or its class was missing before) is new instead, and gets `OnCreate`.
   5. Garbage collections run, waiting for finalisers, until a weak reference to the old context dies, or ten have run. If it is still alive, a warning says so, with the likely causes.
5. **Clean up.** The class list the editor offers is updated, and once the old context has gone, its copy of the build is deleted.

The reload counts as neither a destroy nor a create. `OnDestroy` and `OnCreate` are game events (a pickup awarding points as it goes, a spawner creating its children, a manager resetting the score), and running them for a code change would do those things again, and `OnCreate` would overwrite the state just carried over. Instead, `OnBeforeReload` and `OnAfterReload` are for what only a reload needs: stopping what would keep the old code alive, and setting up again whatever fields could not carry. Most scripts need neither. The entity is the same before and after, and so is the script system's session, so every `Entity` a script holds stays valid.

### Why only between frames

A reload never happens inside a call to the scripts, only between frames, when no script code is on the stack:

- **A running method keeps its assembly.** A frame of an old method on the stack is a reference into the old context, so it could not be freed, and when that method returned it would carry on running old code against new instances.
- **A batch must see one version.** Halfway through a frame's batch, some scripts would have run the old `OnUpdate` and some the new, and events would be delivered to instances that did not exist when the frame began.
- **It is the only safe time anyway.** The engine API needs the `ScriptContext` that only exists during a call into managed code. Between frames the reload makes its own call, with its own context, so `OnBeforeReload` and `OnAfterReload` can use the whole engine API, and entities they destroy go once the reload returns, as in any batch.

The build itself does not need to wait for anything: it only reads source files and writes into the project's Library, so it runs on its own thread while frames go on.

### What keeps a context alive

A collectible `AssemblyLoadContext` is freed only once nothing refers to anything in it: no object of one of its types, no `Type` or `MethodInfo` of them, no delegate to their methods, no frame of their methods on any thread's stack. `Unload` only says it may now be freed. On the engine's side, everything that refers to game code is in `ScriptRuntime`, and the reload clears it:

- the instances (the table, and nothing else holds them: the engine keeps entity handles, not `GCHandle`s, see [Where instances live](#where-instances-live));
- the class table, of `Type`s;
- the context itself;
- nothing else in `Pikzel.Managed` is static and refers to game types. The field encoder keeps only strings. `Entity.GetScript<T>` instantiated for a game type `T` is code that belongs to the game's context, and goes with it.

Two details of how .NET runs code matter. In unoptimised code (scripts are built Debug), the JIT keeps a local variable alive until its method returns, not just until its last use, so the method that saves and drops the old instances (`ReleaseGameScripts`) is a separate method, not inlined, and the waiting is done after it has returned. And the state is saved as text, not objects: a boxed enum of a game type, or a struct of one, would be a reference into the old context.

What can still keep it alive is in the scripts themselves:

- **Threads, tasks and timers** a script started and did not stop. A timer's callback, a `Task`'s continuation, or a thread's delegate refers to the script, which refers to its type. Stop them in `OnBeforeReload` (and in `OnDestroy`).
- **Handlers added to static events** outside the scripts' own code (`AppDomain.CurrentDomain.ProcessExit`, a library's static event). The event's owner, which is not unloaded, holds a delegate to the script. Remove them in `OnBeforeReload`.
- **`GCHandle`s** a script allocated and did not free.
- **A debugger** attached to the editor may hold onto code it has seen.

**Libraries' caches.** Some libraries outside the game's context cache what they learn about types in static fields. `System.Text.Json` keeps the code it generates to read and write each type's members, so a script that saved one of its own types (see [Saving data](#saving-data)) would leave it holding the old assembly. .NET's own hot reload has the same problem and an answer to it: an assembly names a class with `[MetadataUpdateHandler]`, whose static `ClearCache(Type[]?)` drops what it has cached about the types given, or every type for null, and the base class library declares one for each of its caches. Before waiting for the old context, `ScriptRuntime` calls every handler in the default context, with null. A test saves and loads a type of the old assembly's, and checks that it is still freed.

Static fields of the scripts' own classes do not count: they belong to the old assembly and go with it. If the context is still alive after ten collections, the reload has worked anyway, but the warning names these causes: the old assembly stays in memory, and if the cause is in every build, a copy more stays at each reload. A test script that keeps itself alive with a one-second `Task.Delay` checks the warning, and that the context is freed by a later reload once the timer has fired.

### Carrying state over

An instance's fields are carried to the new instance of its class when a field of the same name has a type with the same tag:

- **Which fields.** Every instance field declared by the script's class, and the classes between it and `Script`: public and private alike, including the hidden fields behind auto-properties. Not readonly fields, which the constructor sets, and the new constructor's value is right; not fields marked `[NonSerialized]`; not static fields.
- **Which types.** A closed set, as for components (see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)): `bool`, `int`, `uint`, `long`, `ulong`, `float`, `double`, `string`, `Vector2`, `Vector3`, `Vector4`, `Quaternion`, `Entity`, any enum (by name), the engine's views of an entity's physics, `RigidBody`, `CharacterController` and the joints, which are an `Entity` and nothing else, the asset references `Prefab`, `Font`, `Texture`, `Scene`, `AudioClip` and `Material`, and a list of any of these, as an array (`T[]`) or a `List<T>` (see [Lists](#lists)).
- **What changed.** A field that is new, or whose type changed (an `int` that is now a `float`), keeps what the new class's constructor gave it. A saved field the new class lacks is ignored. An enum value whose name has gone keeps the constructor's value too.
- **What is not carried.** Fields of other types (lists of lists, dictionaries, classes) start again from the constructor's value, and are pointed out in the log the first time, once each. A field holding another script is null afterwards, with a warning: carried over, it would be the old instance, holding the old assembly (see [Finding other scripts](#finding-other-scripts)). Hold the `Entity`, and look the script up.

Why every field, private ones included, and not only public fields and those marked to be saved, as an inspector would show? Because `OnCreate` does not run again. A script typically finds what it needs in `OnCreate` and keeps it in private fields, an entity, a body, a count; if those reset at each reload, nearly every script would need an `OnAfterReload` that redid its `OnCreate`, and a reload would be a restart. Carrying everything that can be carried makes a reload keep the game where it was, which is the point of it.

The saved state of one instance is a JSON object, field name to type tag and value:

```json
{
   "Speed":   { "type": "float",   "value": 2.5 },
   "_target": { "type": "Entity",  "value": 4294967297 },
   "Offset":  { "type": "Vector3", "value": [0, 1.5, 0] },
   "Mode":    { "type": "enum",    "value": "Chasing" }
}
```

It is JSON, like the scene files, and the encoder (`ScriptFields`) is separate from the reload, because script fields in the editor use the same format: a scene saves a narrower set of fields (public ones, and private ones marked for it) in it, with entities as Ids, so a scene file's script fields and a reload's are one format with one reader (see [Script fields](#script-fields)). The tag, rather than the C# type's name, decides whether a value still fits, so renaming an enum type keeps its values, and the format does not depend on how a game names its types. Floats that are not finite are written as strings (`"NaN"`), since JSON has no such numbers.

### Loading a copy

The build's output is copied to `Library/Scripts/Loaded/<n>`, and the copy is loaded, rather than the output itself. The game assembly is read into memory to load it, so its own file is never locked, but that is not enough:

- **Dependencies are locked.** NuGet packages and other projects the scripts use are loaded from their files, which Windows then locks: a build that had to replace one would fail while the game ran.
- **Dependencies are found late.** A dependency is loaded the first time code needs it, through the `deps.json` beside the assembly. If the output folder were rebuilt in the meantime, the running game could load a dependency from a newer build than its own.

The copy is the build the game runs, and nothing writes to it. The alternative was to build straight into a new folder each time (`dotnet build --output`). That avoids the copy, but the editor's builds would then no longer be the IDE's (an IDE builds into `bin/Debug`), and the IDE's and the editor's builds would no longer share the output that `PikzelRun` and debuggers look for. A copy of a few small files costs milliseconds. Old copies are deleted once their context has been freed (`ScriptBuilder::RemoveUnusedCopies`); one that is still loaded is left, and deleted by a later reload, or when the editor next starts.

### Noticing changes

The builder polls: every quarter of a second, it lists the Scripts folder and makes a fingerprint of every source file's name, size and time of last change (and of the engine's own assembly, since the scripts are built against it). A directory of scripts takes well under a millisecond to list. The operating systems' own change notifications (`ReadDirectoryChangesW`, inotify, FSEvents) would avoid even that, but are different on each platform, and need care with editors that save by writing a temporary file and renaming it; polling behaves the same whichever program saved the file.

A change starts a build once the fingerprint has stayed the same for a whole poll, so that an IDE saving several files at once starts one build, not one per file. The fingerprint is taken as a build starts, so a file saved during a build is noticed, and built next. A build that fails is not retried until the sources change again.

### Failures

- **A build fails.** Its errors are in the console, as links to their file and line, and the old scripts carry on. The menu bar says the scripts failed to build until a build succeeds.
- **The new assembly cannot be loaded.** Nothing has changed yet when that is found out (step 4.1), so the old scripts carry on, as for a failed build.
- **An instance throws** in its constructor, `OnAfterReload` or `OnCreate`. That instance is disabled, like one that throws in `OnUpdate`, and the rest carry on. One that throws in `OnBeforeReload` still has its fields carried over: it is being replaced anyway.
- **A class is gone** (deleted, or renamed). Its entities keep their `Script` component, naming the class, which the properties panel shows as missing, and they have no instance and get no calls. The reload logs a warning for each. When a later build has the class again, its entities get new instances, with `OnCreate`.
- **An instance was disabled** by an exception before the reload. It is recreated as new, with `OnCreate`: the usual reason to reload is to fix the exception, and its fields, left as they were when it threw, are not worth keeping.

### Known limitations

- **Static fields reset.** They belong to the old assembly, and the new one starts with its own. A game that keeps state in statics (a score, a singleton) loses it at each reload. Keep state in scripts' instance fields, which are carried, or on an entity.
- **Threads and tasks started by scripts are not stopped.** The engine does not know about them. They keep running old code, and keep the old assembly in memory (see [What keeps a context alive](#what-keeps-a-context-alive)). Stop them in `OnBeforeReload`.
- **Some fields are not carried.** Lists and arrays of the supported types are, but dictionaries, lists of lists and objects of the game's own classes start again from their initial values, and a reference to another script is null (see [Carrying state over](#carrying-state-over)). A script that keeps, say, a dictionary of the entities it has seen should rebuild it in `OnAfterReload`.
- **Only scripts reload.** The engine's own C# (`Pikzel.Managed`) and the engine itself cannot be reloaded while running.

### Testing

`tests/Scripting/ScriptReloadTests.cpp` reloads between two builds of one test assembly, made by CMake from `tests/Scripting/ReloadScripts/V1` and `V2` (both named `ReloadScripts`, as two builds of a game's scripts are): behaviour swaps without `OnDestroy` or `OnCreate`; fields of every supported type carry over, while changed, removed, new, readonly, `[NonSerialized]`, static and unsupported fields take their initial values; the old context is freed, even after a script threw; a script keeping it alive is reported; a deleted class's entities stop, and start again when it is back; `OnAfterReload` throwing disables only that script; and twenty reloads leave no more contexts in memory than one. `ScriptBuilder` is tested by building a small project in a temporary folder: it builds into a copy, notices a change, and a build with a syntax error reports it with its file and line, while the scripts loaded before keep running.

## Script fields

A script's tuning values are fields of its class, shown in the properties panel and saved with the scene, so one class can serve many entities set up differently: three coins spinning at three speeds, a door switch told which door it drives.

```csharp
public class Coin : Script {
   [Range(0.0f, 10.0f), Units("rad/s"), Tooltip("How fast it spins")]
   public float TurnSpeed = 3.0f;
}
```

### Which fields

Public instance fields, and private or protected ones marked `[SerializeField]` (an auto-property's hidden field is marked with `[field: SerializeField]`), of the class and the classes between it and `Script`, base classes first, each in the order it declares them. Not readonly or `const` fields, not static ones, not those marked `[NonSerialized]`. The types are hot reload's closed set (see [Carrying state over](#carrying-state-over)): numbers, `bool`, `string`, the vectors and `Quaternion`, enums, `Entity`, the physics views (`RigidBody`, `CharacterController` and the joints), and the asset references `Prefab`, `Font`, `Texture`, `Scene`, `AudioClip` and `Material`, saved as the asset's id, or `""` for none, and lists of any of those (see [Lists](#lists)). A public field of another type, a `Dictionary<string, int>` say, is not shown.

That is a narrower set than hot reload carries, on purpose. A reload keeps everything it can because it replaces a running instance. Fields in the editor are the script's settings, which its author chooses to expose, while its working state (an entity found in `OnCreate`, a timer) stays private and out of the scene file.

The attributes are in `ScriptAttributes.cs`. Three have Unity's names, which most C# game programmers already know:

- **`[SerializeField]`** exposes a private field. Public is exposed by default, rather than nothing until marked, because a script's public field is nearly always meant to be set, and marking each one would be noise.
- **`[Range(min, max)]`** limits a number to a range, which also tells whoever sets it what makes sense.
- **`[Tooltip(text)]`** is shown on hovering over the field's name, for what the name cannot say.

The fourth, **`[Units(text)]`**, is the engine's own: a unit shown after the value ("m/s", "rad", "N·m"), as the engine's components and a graph's inputs show theirs, for numbers and vectors. Unity has no equivalent, and puts units in tooltips, where they are seen only on hovering; a unit beside the number is read every time the value is. It only labels the value: nothing is converted, so the field holds its value in that unit.

`[NonSerialized]` is .NET's own, and already meant "not saved" to hot reload. Nothing else was added: headers, spacing and custom drawers are presentation, which can wait until scripts have enough fields to need them.

### Lists

A field that is an array or a `List<T>` of one of those types is a list: a level's routes, the waypoints of a patrol, the prefabs a spawner chooses from.

```csharp
public class TitleMenu : Script {
   public List<Scene> Routes = new();
   [Range(0.0f, 60.0f), Units("s")]
   public float[] MedalTimes = { 30.0f, 40.0f, 50.0f };
}
```

A list is saved under its elements' tag with `[]` after it, and its value is a JSON array of elements, each written as a single value of the type would be:

```json
"Routes": { "type": "Scene[]", "value": ["7f3c09a2e1b84d5f9a6c2e0b1d3f4a58", "a01b6c2d3e4f50617283940a1b2c3d4e"] }
```

The decisions:

- **Arrays and `List<T>` share a tag.** Which one a script uses is a choice of how it works with the list, not of what is saved, so a field changed from `Scene[]` to `List<Scene>` keeps its values, as a renamed local would.
- **One level only.** A list of lists, or of classes of fields, would need the editor to draw nested rows and the format to describe structure, which no game has asked for. Such a field is not shown, as before.
- **The whole list is one override.** Changing an element, adding one or removing one writes the whole list, and Reset returns it to the class's. The alternative, overriding element by element, would leave it unclear what a list should become when the class's default gains or loses an element, or what an override of element 3 means once element 1 is removed.
- **A list is read whole or not at all.** If any element cannot be read as the type (an enum value since renamed, say), the field keeps its default, and the saved list is shown as stale, as a single value would be. Applying the elements that still fit would silently shorten or reorder a list someone chose.
- **Attributes apply to the elements.** `[Range]` and `[Units]` on a list limit and label each element.
- **Null is empty.** A list field left null by the class is shown as an empty list. A list set in the editor is always made, even when empty.

The entities and assets in a list are references of the scene as single ones are: a list of entities is remapped when the entities are copied, and a list of prefabs or scenes makes them dependencies of the scene (see [Hierarchy, prefabs and sound](#hierarchy-prefabs-and-sound)).

On the native side a list is a `ScriptFieldValue` with `isList` set and its elements in `items`, and a `ScriptFieldDescription` with `isList` set, whose `type` is the elements' (`Scripting/ScriptFields.h`). The properties panel shows a list as a row with its length and Reset, then a row for each element, with the widget of the element's type and Remove, then Add, as the engine's own list fields are shown.

### Defaults

When the game's scripts are loaded, or reloaded, the managed side describes each class: for each exposed field, its name, type tag and default value, an enum's value names, and the attributes' range, units and tooltip, as JSON (`ScriptFields.Describe`). The default is read from an instance made for the purpose with the class's constructor, so field initialisers and assignments in the constructor both count. The engine keeps the descriptions (`ScriptHost::GetScriptClassDescriptions`), and the editor draws fields from them, needing nothing from .NET while it draws.

That instance has no entity, and is made outside any frame, so its constructor cannot use the engine. A constructor that tries (`Entity.FindByName` in a field initialiser, say) throws; the class's fields are then shown with their types' own defaults, 0, false or empty, and a warning names the class, once per load. The rule is the one for scripts in general: find things in `OnCreate`, where the engine is there to use.

### Only overrides are stored

A `Script` component holds, beside its class name, `Fields`: the values that differ from the class's defaults, as a JSON object in hot reload's format. In a scene file it is a nested object:

```json
"Script": {
   "className": "MyGame.DoorSwitch",
   "fields": {
      "Door": { "type": "HingeJoint", "value": "5c9a0000000c0013" },
      "OpenSpeed": { "type": "float", "value": 3 }
   }
}
```

A component with nothing set has no `fields` at all. The alternative was to save every field's value. Storing only overrides means:

- **A default changed in code reaches every entity that has not set the field.** Tuning `TurnSpeed` in the class changes every coin left at the default, as you would expect, rather than only coins placed afterwards. With every value saved, the scene would hold a copy of the old default for each entity, and the code's default would only matter to new ones.
- **The scene file says what was chosen.** A diff of a scene shows the values someone set, not every field of every script.
- **A component means something without .NET.** Saving and loading a scene does not need the scripts loaded: the overrides are kept as text.

The cost is that the editor must know the defaults to show the fields, which is why classes are described when they are loaded.

Each entry is written as hot reload writes it, with one difference: an entity, or a physics view of one, is saved as the entity's Id (16 hex digits, `""` for none), as scene files write entities everywhere else, not as the script handle a reload uses, which means nothing outside the running session. The managed side converts between the two through the engine (`getEntityId` and `findEntityById` in `NativeApi`). Scene files keep numbers as `float`s (see [SceneSerialization.md](SceneSerialization.md)), so a `double` field's override is saved to float precision, and one too large for a `float` as the largest `float`, with a warning. NaN and infinity are saved as they are, as the strings `"NaN"`, `"Infinity"` and `"-Infinity"`.

`Fields` uses a field type added for it, `JsonObject` (see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)): a string that the serializer writes as a nested JSON object rather than as quoted text, and leaves out when empty. The component registry knows nothing of scripts; the type is generic, for any component holding data whose shape only another system knows.

### Applying them

When an instance is created, the script system passes the component's `Fields` with the class name (`ScriptCreate`), and the managed side sets them after the constructor and before `OnCreate`, so `OnCreate` sees the scene's values (`ScriptFields.ApplyOverrides`). An entry is applied only if it still fits, by hot reload's rules: a field of that name, exposed, whose type has the same tag, and for an enum a value of that name. An entity Id that is not in the scene leaves the field null. Anything else leaves the field with its default.

Overrides are applied when an instance is created, and only then. A hot reload carries the running values over and does not apply them again: they were applied when the instance was made, and may have changed in play since. An instance that a reload creates (one that had been disabled, or whose class was missing) gets them as any new instance does.

### Stale values are kept

An entry that no longer fits is never dropped. If a field is renamed, removed, or changes type (an `int` that is now a `float`), or an enum value is renamed, the value stays in the component, and in the scene file, unused. The properties panel lists it after the class's fields, as saved, with the reason in its tooltip (no such field; it is a float now; no such value) and Remove, as it lists a value for an input the Animator's graph does not have. A component whose class is missing shows its values in the same way, until the class is back or someone removes them.

Why not drop them when the class changes? Because a class changes often while it is being written, and a rename undone, or a type changed back, would otherwise have reset the value on every entity without anyone noticing. Losing a value should be someone's decision, and keeping it costs a line in the panel. If the field comes back as it was, the value applies again.

### In the properties panel

Each exposed field gets a widget for its type: a checkbox, a drag for numbers (limited to `[Range]` when it has one, with its `[Units]` after the value), a text box, two to four numbers for the vectors, Euler angles in degrees for a `Quaternion`, as for a transform's rotation, a dropdown of an enum's values, and a picker for an `Entity`. A physics view's picker lists only the entities that have the component it needs: a `HingeJoint` field offers entities with a `HingeJoint`.

The fields are under a heading of their own, Script Fields, and laid out as a graph's inputs are on an Animator, since both are values that override defaults set elsewhere (`OverrideRows` in `PropertiesPanel.cpp` draws both): a value at its default is muted, and each row ends with Reset, enabled once the value is set, which removes the override. A `[Tooltip]` is shown on hovering over the field's name. Edits are recorded for undo as any component edit is (`EntityEditRecorder`).

The classes' descriptions are refreshed after each build, so a new field appears, and a removed one becomes stale, as soon as the scripts are rebuilt.

### While playing

While the game plays, the panel shows the selected entity's live values, read from its instance once a frame (`ScriptSystem::GetScriptFields`: one call into .NET, however many fields), rather than the scene's. Editing a field then does two things: it sets that one field on the running instance (`ScriptSystem::SetScriptField`), which the script sees on its next update, without `OnCreate` running again; and it writes the override into the component, as in edit mode.

That edit is discarded when play stops, as every change made while playing is: the editor restores the scene it saved when play began. It is the same simple rule for script fields as for a transform. Tuning a value while playing, then entering it again after stopping, is a small price for never having play mode's state leak into the scene by accident. A way to keep chosen values (copy while playing, paste after) can be added if it is missed.

Undo while playing restores the component's value but does not set it on the running instance, which carries on with the value it has until the next edit, or until play stops.

### Testing

`tests/Scripting/ScriptFieldTests.cpp`, with the scripts in `tests/Scripting/TestScripts/FieldTestScripts.cs`, checks: which fields are exposed, and how they are labelled; that every type's default is reported, lists included, including one set in the constructor, with `[Range]`, `[Units]` and `[Tooltip]`; how lists are tagged, written and read; that lists of numbers, enums, entities and strings are set before `OnCreate`, that one with an element that does not fit keeps its default, and that their entities and assets are visited as references of the scene; that a constructor using the engine is reported and leaves the types' defaults; that overrides of every kind (numbers, strings, enums, vectors, entities and physics views by Id) are set before `OnCreate`; that values which no longer fit leave their fields' defaults, while the component keeps them and the editor sees them as stale; that a scene saves only the overrides, as a nested object, and plays with them once loaded; that a default changed in code (between the reload tests' two builds) reaches entities that do not set it, while a retyped field's saved value is kept, and applies again when the type changes back; and that a playing instance's fields can be read and set, refusing a wrong type, an unknown field or an unknown enum value.

## Phases

Scripting was built in six phases, all done.

1. **Hosting and the boundary** (done): starting .NET through hostfxr, the managed assembly, function tables in both directions, exception and string rules, logging from C#.
2. **Scripts on entities** (done): the game's script project, built by the editor and loaded into a collectible `AssemblyLoadContext`; a `Script` component naming a C# class; instances created and destroyed with their entities, with `OnCreate`, `OnUpdate` and `OnDestroy` from a gameplay system, in one batched call per frame; and the first engine API: entities by stable handle, transforms, input actions and time.
3. **Physics** (done): bodies, forces, joints and character movement from C#; ray, sphere and overlap queries with layer masks, allocating nothing per call; sensor, contact, hit and joint break events delivered to both sides' scripts in one batched call after the physics step; deferred `Entity.Destroy`. See [Physics from scripts](#physics-from-scripts).
4. **Hot reload** (done): the Scripts folder watched and rebuilt in the background, into a copy that is loaded; the running assembly replaced between frames, with every instance's fields carried over in a JSON format phase 5 reuses, `OnBeforeReload` and `OnAfterReload`, and the old context's unload verified. See [Hot reload](#hot-reload).
5. **Editor integration** (done): a script's exposed fields (public, or `[SerializeField]`) described with their defaults when the scripts load, shown in the properties panel with a widget per type, `[Range]` and `[Tooltip]`, and saved with the scene as overrides only, in hot reload's field format; overrides set before `OnCreate`, stale values kept and shown, and live values read and set while playing. See [Script fields](#script-fields).
6. **Component access** (done): typed C# wrappers for the engine's components, generated from the `ComponentRegistry` by a build step and checked in, over one generic native get and set per kind of value; `Entity.Has<T>()`, `Get<T>()`, `TryGet<T>()`, `Add<T>()` and `Remove<T>()`; the table of names verified against the registry when scripting starts; the Animator's inputs, triggers and targets written by hand; the physics wrappers folded into the generated structs. Tested with a C# third-person character. A game's own components are not generated yet. See [Component access](#component-access).
7. **Time and procedural animation** (done, after the six phases): `OnFixedUpdate` at the project's fixed rate, stepped by the world and taken in the frame's one call; `Time.TimeScale`, scaling gameplay, fixed steps, animation and physics alike, apart from pause; and `SkeletonPose` joints read and overridden from scripts, applied after animation and before physics. See [Fixed steps](#fixed-steps), [Time scale](#time-scale) and [Procedural animation](#procedural-animation).
8. **Animation events** (done): clip events and states entered and exited, told to the script on the Animator's entity through `OnAnimationEvent`, in the same call as the frame's physics events. See [Animation events](#animation-events).
