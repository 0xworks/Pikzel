# Scripting

Pikzel runs C# scripts on the .NET runtime, hosted inside the engine process. This document covers the foundation that everything else in scripting is built on (how the engine starts .NET and loads its managed assembly, and how native and managed code call each other), then game scripts: how a project's C# is built and loaded, and how scripts run on entities and reach the engine. The physics API, hot reload, script fields in the editor and access to components come in later phases (see [Phases](#phases)).

The native side is in `src/Pikzel/Scripting/`: `ScriptHost` starts .NET and owns the connection, `ScriptInterop.h` defines everything that crosses the boundary, `ScriptApi` is the engine API scripts call, and `ScriptSystem` runs scripts as a gameplay system. The managed side is the `Pikzel.Managed` assembly in `src/Pikzel.Managed/`, whose `Interop` directory mirrors `ScriptInterop.h` and runs scripts (`ScriptRuntime`), and whose public classes (`Script`, `Entity`, `Input`, `Time`, `Log`) are the C# API.

## Hosting .NET

A native program can start .NET in two ways:

- **hostfxr**, the hosting layer that `dotnet app.dll` itself uses. It finds an installed runtime that satisfies the app's `runtimeconfig.json`, applies roll-forward rules, resolves dependencies from its `deps.json`, and starts CoreCLR. Microsoft documents it as the way to host .NET in a native application ([Write a custom .NET host](https://learn.microsoft.com/dotnet/core/tutorials/netcore-hosting)).
- **coreclr directly**, through `coreclr_initialize` and `coreclr_create_delegate`. The host must find the runtime directory itself, and pass in the full list of framework assemblies (the "trusted platform assemblies"). In return it can run a runtime shipped beside the game rather than one installed on the machine.

Pikzel uses hostfxr. Choosing a runtime version and listing the framework's assemblies is exactly what hostfxr already does, correctly and in the same way as every other .NET application, and the hand-written version would be a lot of code that teaches little about game engines. hostfxr also gives the engine `load_assembly_and_get_function_pointer`, which loads an assembly into its own `AssemblyLoadContext` and returns a pointer to a method in it. If games ever need to ship with a private copy of the runtime, hostfxr supports that too (a self-contained app's runtimeconfig), so the choice does not close that door.

### The sequence

`ScriptHost`'s constructor (`Scripting/ScriptHost.cpp`) goes through these steps, each of which throws a `std::runtime_error` with a readable reason if it fails:

1. **Check the files.** `Pikzel.Managed.dll` and `Pikzel.Managed.runtimeconfig.json` must be in the assembly directory: by default `Managed`, next to the executable. hostfxr would report a missing file too, but only as a generic status code.
2. **Find hostfxr with nethost.** `get_hostfxr_path` looks at `DOTNET_ROOT`, then the default install location (and on Windows, where the installer recorded it). The library it names is loaded with `LoadLibraryW` or `dlopen`, and its four functions looked up.
3. **Start the runtime.** `hostfxr_initialize_for_runtime_config` reads the runtimeconfig, chooses a runtime and returns a host context. `hostfxr_get_runtime_delegate` with `hdt_load_assembly_and_get_function_pointer` starts the runtime and returns its assembly loader. The context is then closed; the runtime keeps running.
4. **Load the assembly and find `Initialize`.** `load_assembly_and_get_function_pointer` is given the assembly's path, the type `Pikzel.Interop.Bootstrap, Pikzel.Managed` and the method `Initialize`. Passing `UNMANAGEDCALLERSONLY_METHOD` says the method is marked `[UnmanagedCallersOnly]`, so its pointer can be called directly with a native signature, with no delegate type needed to describe it.
5. **Check layouts and exchange function tables.** The engine calls `Initialize` with a description of its layouts and a table of its own functions, and `Initialize` checks the layouts and fills in a table of managed ones (see [The boundary](#the-boundary)).

This is the only lookup by name. From here on, every call in either direction goes through a typed function pointer from one of the two tables.

While these run, hostfxr's error messages (which say, for example, which runtime versions it found and which it wanted) are sent to the engine's log with `hostfxr_set_error_writer`, so they show in the editor's console rather than on a stderr nobody sees. Status codes are turned into names and explanations (`GetHostErrorName`), from the list in dotnet/runtime's `host_error_codes.h`: a failure reads `0x80008096 FrameworkMissingFailure: no compatible .NET runtime is installed (Pikzel needs .NET 10 or later)`, not `-2147450730`.

### Lifetime

**CoreCLR cannot be unloaded.** Once started, the runtime and hostfxr stay loaded until the process exits. Destroying a `ScriptHost` calls the managed `Shutdown`, which clears the managed side's table of engine functions and releases any game scripts, but the runtime itself keeps running. A later `ScriptHost` finds it already started (hostfxr reports `Success_HostAlreadyInitialized`) and initialises the managed side again. Unloading *scripts*, as opposed to the runtime, is possible and is how hot reload will work (phase 4).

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

- **The API is narrow and fixed.** Coral is general: native code can find any type by name, create instances, and call methods and get or set fields and properties by name, with arguments described at run time. Pikzel's scripting API is a deliberate list of engine functions with stable entity handles, not arbitrary objects, so that generality would go unused. Even the planned access to components, though generated, is typed C# over a fixed set of native functions, not lookup by name (see [Component access](#component-access-planned)).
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

The editor builds the scripts by running `dotnet build` (`RunProcess`, in `Platform/Process.h`) when it opens a project, when its window regains the focus, and when play starts, each time only if something changed: it keeps a fingerprint of the sources' names, sizes and times, and of the engine's own assembly, from the last successful build. It builds the Debug configuration, into `Library/Scripts/bin/Debug` (see [Keeping Scripts clean](#keeping-scripts-clean)): unoptimised, so that Visual Studio attached to the editor with managed debugging can step through scripts, and exceptions' stack traces keep every frame. It passes `--disable-build-servers`, as CMake does for the engine's assembly, for the same reason: a compiler server left running would hold the output pipe open. Each error and warning MSBuild prints is logged as a message of its own, so the console shows them one per line. If the build fails, play does not start.

Building out of process, with the SDK's own `dotnet`, is the honest choice: it is exactly what a developer's IDE does, NuGet packages and project references work, and the engine contains no compiler. Compiling in-process with Roslyn would avoid starting a process, but would mean shipping Roslyn and reimplementing what MSBuild does with packages and references.

### Loading into a collectible context

`ScriptHost::LoadGameAssembly` loads the built assembly into an `AssemblyLoadContext` of its own, created collectible (`Interop/GameLoadContext.cs`). A collectible context, and every assembly in it, is freed by the garbage collector once nothing refers into it and `Unload` has been called. That is what hot reload (phase 4) is built on, and doing it from the start means phase 4 adds reloading during play, not a new way of loading. Three details matter:

- **One `Pikzel.Managed`.** The context's `Load` resolves the game's reference to `Pikzel.Managed` to the copy the engine already loaded. Two copies would mean two `Pikzel.Script` types: the engine would not recognise the game's classes as scripts. Every other dependency (NuGet packages, other projects) is resolved by an `AssemblyDependencyResolver` from the game's `deps.json`, as .NET resolves an application's, and framework assemblies fall through to the default context.
- **Loaded from memory.** The assembly (and its `.pdb`, for line numbers in stack traces) is read into memory and loaded from there, not from the file. A file loaded by path stays locked on Windows, and the next `dotnet build` could not replace it.
- **References stay in one place.** Everything on the managed side that refers to the game's code (the table of script classes, the instances) is in `ScriptRuntime`. Releasing a game assembly clears both and calls `Unload`. Loading a new assembly between plays already releases the old one; what phase 4 adds is doing it during play, preserving state, and waiting for the unload to finish.

Script classes are found when the assembly loads: every public, non-abstract subclass of `Pikzel.Script` with a parameterless constructor, by full name. The managed side reports them to the engine as plain data, one UTF-8 name per call to a native callback passed in (`ManagedApi::getScriptClasses`), and the editor's properties panel offers them for a `Script` component's class.

### Editing scripts

The editor shows scripts but does not edit them. It opens them in the user's code editor instead, chosen in Scripts > Code Editor (`CodeEditorSettings`, in `PikzelEd/CodeEditor.h`, saved with the editor's own settings, since the choice belongs to the machine rather than the project):

- **System Default** opens the file with whatever the operating system associates with `.cs` (`OpenWithDefaultApplication`, in `Platform/Process.h`: `ShellExecute` on Windows, `xdg-open` or `open` elsewhere). It cannot be told a line.
- **Visual Studio Code** is sent a `vscode://file/<path>:<line>:<column>` URL, which its installer registers. That avoids depending on `code` being on the `PATH` (on Windows it is a `.cmd` script, which `CreateProcess` cannot run directly), and it goes to the line and column.
- **Visual Studio** is found with `vswhere`, which every installation since 2017 puts in a fixed place, and given `/edit <file>`, which opens the file in a running instance rather than starting another. `devenv` has no dependable way to be told a line from its command line, so files open at the top. Open Project gives it the solution in `Library/Scripts` (see [Keeping Scripts clean](#keeping-scripts-clean)).
- **Custom** runs a program with arguments of the user's own, in which `{file}`, `{line}`, `{column}`, `{folder}`, `{project}` and `{solution}` are replaced. The arguments are split into words before the placeholders are replaced, so a path with spaces stays one argument without the user having to quote it. This covers Rider (`--line {line} --column {column} {file}`, and `{solution}` to open the project), Sublime Text (`{file}:{line}:{column}`) and most others.

What the editor adds is getting to the right file:

- **The scripts panel** (`ScriptsPanel`) lists the `.cs` files in `Scripts` and the classes each declares. Double-clicking a file or class opens it. Classes the built assembly reports as script classes are shown normally; other classes, such as helpers, are muted. **New Script** writes a class deriving from `Pikzel.Script` from a template, in the project's `RootNamespace`, opens it, and builds the scripts so that it can be chosen for a `Script` component straight away. A project without scripts is given its `Scripts` folder first. **Open Project** opens the whole C# project.
- **Edit Script** on a `Script` component opens the file that declares its class, at the declaration.
- **Compiler errors in the console** are links. MSBuild writes them as `X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected`, and the console recognises any message that starts with an absolute path followed by `(line[,column]):`, so clicking one opens the file at the error. The format is the one compilers have shared for decades, so other tools' errors logged the same way become links too.

To find which file declares a class, `ScriptProject::FindClasses` reads the sources as text, looking for `namespace X` and `class Y` outside comments. That is a heuristic: a class name inside a multi-line string would fool it, and nested namespaces are taken as the innermost one alone. It was preferred to the two exact alternatives because it needs neither a build nor more machinery. The compiler knows exactly where each class is, but asking it means Roslyn in the editor. The `.pdb` written with each build also knows, through the sequence points of each class's methods, which `System.Reflection.Metadata` could read on the managed side; that is exact for any class with a method body, and would be the way to go if the heuristic proves inadequate. Since an unmatched full name falls back to the same short name in any namespace, a renamed namespace still finds its classes.

#### Why not edit scripts inside the editor

An embedded text editor (such as ImGuiColorTextEdit) would let scripts be edited without switching windows, but it would be a much weaker C# editor than the IDEs people already use: no completion, no navigation, no refactoring, no debugger. Godot, whose built-in script editor is made for GDScript, recommends an external IDE for C# for the same reason, and Unity and Unreal have never had a code editor of their own. The script project is an ordinary `.csproj` so that any IDE works with it unchanged, and the editor's part is to make the jump to it, and back to the error, a single click.

## Scripts on entities

### The Script component

A `Script` component (`Scripting/ScriptSystem.h`) names a script class by its full name, `Sandbox.SpinningPickup`. It is a component like any other: registered with the `ComponentRegistry`, saved with the scene, and edited in the properties panel, where the class is chosen from a list (`FieldHint::ScriptClass`). A class name that no longer exists, after a rename, is kept and shown as missing, so it can be put right.

#### One script per entity

An entity has at most one `Script`, as it has at most one of any component type. The alternative, a list of scripts per entity, was considered:

- **It fits the ECS.** A component type appears once per entity in the ECS, and the scene, the serializer, undo and the properties panel all rely on that. A list of scripts would be the one component that is really many, each needing an identity of its own (for undo, for stable references, and for phase 5's fields), and its own handling in each tool.
- **The hierarchy already groups behaviour.** Two behaviours on one object go on child entities, one script each, or into one script that does both. A child entity costs little, shows in the hierarchy by name, and can be moved, disabled and inspected on its own.
- **Lookups stay trivial.** "This entity's script" is one table lookup by handle, on both sides of the boundary.

If games turn out to need several, it can change later; going from one to many is easier than the reverse.

### The lifecycle

The managed base class, `Pikzel.Script` (`src/Pikzel.Managed/Script.cs`), has three virtual methods and an `Entity`:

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
- `OnUpdate(deltaTime)` runs every frame the game runs, in the World's gameplay step: after input, before animation and physics (see [Scene.md](Scene.md#the-world-running-a-scene)). An instance created this frame also updates this frame, after its `OnCreate`.
- `OnDestroy` runs once, when the entity or its `Script` goes, its class changes, or play stops. When the entity was destroyed during the last frame, it is already gone, and the engine API treats its handle as stale.

`Entity` is a readonly field, not a property, set by the base constructor from the entity being created. A field because `Entity` is a struct: C# does not allow setting a property of a struct returned by a property (`Entity.Translation = ...` would not compile), only of one in a field or variable.

Scripts run only while the world simulates: in play mode, never while the editor edits the scene, and not while play is paused (a step runs one frame). The `ScriptSystem` is a gameplay system like any other (see [Gameplay.md](Gameplay.md)), and the world simply does not run gameplay otherwise, so "scripts never run in edit mode" needs no check of its own. The editor adds it after the engine's own gameplay systems, as a game adds its systems.

Play stopping, and a scene being replaced, reset the world's gameplay systems (`GameplaySystem::Reset`), and the script system's reset destroys every instance. The world resets its systems *before* it replaces the scene, and the editor ends play before it puts the edited scene back, so `OnDestroy` runs against the scene the scripts played in.

### Where instances live

Script instances are managed objects, kept on the managed side in a table keyed by entity handle (`ScriptRuntime`). The engine keeps only which entities it has asked to have an instance, and of which class. It holds no `GCHandle`s.

The alternative is the one many engines use: the native side holds a `GCHandle` per instance, in the component or beside it, and passes it back on every call. That works, but:

- **Unloading needs every reference gone.** A collectible context is only freed when nothing refers into it. A `GCHandle` held by native code is a reference the garbage collector cannot see past; each one must be freed, at the right moment, by code on the other side of the boundary. With the table on the managed side, clearing one dictionary drops every reference, and phase 4's reload is about one class, not about native bookkeeping.
- **The component stays a plain value.** A `Script` component holding a handle would no longer be a value that can be copied, saved, undone and restored: copying it would alias an instance, and restoring a snapshot would bring back a freed handle. As it is, the editor's play snapshot and undo treat it like any other component.
- **Entity handles are already the identity.** Scripts are found by entity, which is what the engine passes anyway.

The cost is a dictionary lookup per instance per frame, which is small next to the call itself, and is paid on the managed side, where the batch is processed.

### Batching

The `ScriptSystem` works out each frame's changes on the native side, where the scene is:

- **destroyed**: entities whose instance should go (the entity has gone, or its `Script` has, or names another class);
- **created**: entities with a `Script` naming a class, and no instance yet;
- **updated**: every entity with an instance, in the scene's order.

It then makes **one** call into managed code for the whole frame, `ManagedApi::updateScripts`, with the three lists as arrays of handles (and class names for the created ones), the frame's delta time and the time since play started (`ScriptUpdate` in `ScriptInterop.h`). The managed side calls `OnDestroy`, then `OnCreate`, then `OnUpdate`, for each in its list.

Why one call rather than one per script per event? Each native-to-managed call has a fixed cost on top of the work it does: the `[UnmanagedCallersOnly]` entry stub switches the thread from native to managed mode (a GC transition, which also has to check whether a collection is waiting), and back on return, and the call cannot be inlined across the boundary. For a script whose `OnUpdate` moves something, that overhead is a large part of the total. Batching pays it once a frame instead of once per script, so a thousand scripts cost one transition, not a thousand. It also keeps the engine's side simple: the engine never holds per-script state, only lists of entities, and the order in which things happen within a frame is decided in one place, the loop in `ScriptRuntime.UpdateScripts`. Calls the other way, from a script into the engine (reading a transform, say), switch GC mode too, but they are cheaper (the thread is already known to the runtime, so there is no entry frame to set up) and they are the script's actual work, so they are made individually.

The frame's lists are kept by the system and reused, so a steady frame allocates nothing on the native side. A frame with no scripts makes no call at all. `ScriptSystem::GetStatistics` counts the calls, and a test checks that two hundred scripts take one.

### Exceptions in scripts

An exception thrown by a script's constructor, `OnCreate`, `OnUpdate` or `OnDestroy` is the script's problem, not the engine's. It is caught where `ScriptRuntime` calls the method, logged with the script's class, its entity's name and the stack trace, and that instance is disabled: it gets no further calls, `OnDestroy` included, until play starts again. Every other script carries on. Failing the whole batch, or disabling every script, would turn one bug into a game that stops working, and hide which script was at fault. An entity naming a class the scripts do not have is reported once, and gets no instance.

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

Every native API function takes a `ScriptContext*` first: the scene and input actions the scripts are running against, and the session, made on the stack by the script system for the duration of one `updateScripts` call (`Scripting/ScriptApi.h`). Managed code keeps the pointer only while it is inside that call, and passes it back with every call to the engine. The functions therefore need no global state to find the scene, and the engine API simply cannot be used at any other time: called from a static constructor, a timer or another thread, it throws an `InvalidOperationException` in the script, rather than reaching a scene that may be mid-update or gone.

The table stays flat and explicit: each function does one thing, takes plain values and returns a result code, and the C# API in `Pikzel.Managed` (`Entity`, `Input`, `Time`) is a thin layer over it, written by hand. Component wrappers will be the exception: generated, over a few generic native functions (see [Component access](#component-access-planned)).

### The C# API

All in namespace `Pikzel`:

- **`Entity`**: `IsValid`, `IsNull`, `Name`, and `Entity.FindByName(name)`, which returns the first entity with that `Name`, or `Entity.Null`. Finding by name is a linear search over named entities: something to do once, in `OnCreate`, not every frame.
- **Transform**, on `Entity`: `Translation`, `Rotation`, `Scale` (local, relative to the parent) and `WorldTranslation`, `WorldRotation`, `WorldScale`, each get and set. World values are worked out when read, from the entity's and its ancestors' current transforms (`Scene::ComputeWorldTransform`), so they reflect changes made earlier in the same frame; setting one stores the local transform that gives it (`RelativeTransform`). Each property is a call to the engine, which reads or writes the whole transform, so a script that works with several parts reads them into locals first.
- **`Input`**: `IsDown`, `IsPressed`, `IsReleased`, `GetAxis` and `GetAxis2D` of an action by name, the same queries as the engine's `InputMap` (see [Input.md](Input.md)). The name is encoded to UTF-8 on the stack, so reading input every frame does not allocate.
- **`Time`**: `DeltaTime`, as passed to `OnUpdate`, and `ElapsedTime` since play started. Both are part of the frame's batch, so reading them costs no call.
- **`Log`**: `Info`, `Warn` and `Error`, to the engine's log and the editor's console.

### Math across the boundary

Scripts use `System.Numerics`: `Vector2`, `Vector3` and `Quaternion`. They are what every .NET developer knows, the JIT accelerates them with SIMD, and they need no dependency. The engine uses RTM. The two agree on what the numbers mean, and differ in how they are stored, so the boundary converts:

- **Layout.** `Vector3` is three packed floats, X, Y, Z: 12 bytes. `Quaternion` is four, X, Y, Z, W: 16 bytes, W being the scalar part. RTM's `vector4f` and `quatf` are 16-byte SIMD registers, `vector4f` with an unused W. So the boundary types in `ScriptInterop.h` (`ScriptVector3`, `ScriptQuaternion`, `ScriptTransform`) are packed floats in System.Numerics' layout, and the engine converts to and from RTM component by component (`ScriptApi.cpp`), never by copying bytes; Box3D's types are converted the same way, for the same reason (see `Physics/Box3DConversions.h`).
- **Verified, not assumed.** The C++ side has `static_assert`s for each type's size and the transform's offsets. The managed side measures `System.Numerics`' own field offsets when it starts (`InteropLayout.AreMathTypesPacked`), and `Initialize` compares every shared type's size, and the offsets that could differ, with the engine's (`InteropLayout`), refusing to start on any difference. A test sets a transform from C# and checks each component on the C++ side, and the other way round.
- **Conventions.** Both are right-handed, with +Y up, as the engine is (see [Renderer.md](Renderer.md)): a camera, or a character, faces -Z. Units are metres and radians. A quaternion's components are x, y, z, w in both, and both rotate a vector by q v q*. Scale applies first, then rotation, then translation.
- **Combining rotations.** This is where the two read differently. RTM's `quat_mul(a, b)` is "a, then b". `System.Numerics` names that `Quaternion.Concatenate(a, b)`; written with its `*` operator, the Hamilton product, the same rotation is `b * a`. So turning an entity about the world's up axis after its current rotation is `Quaternion.Concatenate(Entity.Rotation, turn)`. A test checks `Concatenate` against `quat_mul`.

Rotations are passed as they are, not normalised, so values round-trip exactly; scripts pass unit quaternions, as `System.Numerics`' rotation functions make. A transform with a NaN or infinity in it is refused and logged, rather than written into the scene.

### Component access (planned)

Not built yet; this is the design (phase 6 in [Phases](#phases)). Today a script reaches an entity's transform and name and nothing else of its components.

Scripts will reach components through typed C# wrappers, generated from the `ComponentRegistry` (see [ComponentReflection.md](ComponentReflection.md)) rather than written by hand:

```csharp
public class Runner : Script {
   Animator m_Animator;

   public override void OnCreate() {
      if (!Entity.TryGet(out m_Animator))
         Log.Warn("Runner needs an Animator");
   }

   public override void OnUpdate(float deltaTime) {
      m_Animator.Speed = Input.IsDown("Sprint") ? 1.5f : 1.0f; // generated property
      m_Animator.SetInput("Speed", currentSpeed);              // hand-written method
      if (Input.IsPressed("Jump"))
         m_Animator.FireTrigger("Jump");
   }
}
```

**Typed, not by name.** The alternative was a generic API over reflection, `entity.SetField("Animator", "speed", 1.5f)`, which covers every component with one mechanism. But it is checked only at run time, looks names up on every call, and makes every field of every component part of the scripting API. Typed wrappers are checked by the C# compiler, show up in an IDE's completion, and keep the API something the engine decides. Generic access by name suits editor and debugging tools better than gameplay code.

**The registry is the only source.** The registry already describes each component's fields, with their types, enum value names and whether they may be edited, and the serializer and the properties panel are built from it. The generator walks the same descriptions:

```
ComponentRegistry ──► generator ──► Components.g.cs   typed C# wrappers, generated
        │
        └──► native field functions, one pair per FieldType, written once
```

- **The native side is generic, written once.** A get and a set function per supported `FieldType` (`GetFloatField(context, entity, component, field, float*)` and so on): each resolves the entity, reaches the component through the description's `tryGet` and the field through its access function, and checks the type. A new component needs no new native code.
- **The C# side is generated.** For each registered component, a struct with a typed property per field, each calling the matching native function with the component's and field's indices.
- **Indices are verified, not trusted.** The generated file carries a table of component, field and type names. At startup the engine resolves each to its indices in the registry once, and refuses to start scripts on any mismatch, as it does for the math types' layouts (see [Math across the boundary](#math-across-the-boundary)). Each access then passes two integers, with no names looked up per call.

The alternative was to generate a native function per field as well, as engines that bind by parsing C++ headers (with libclang, say) can. That saves one `switch` per access, but the generator would need each component's C++ type and headers, so a header parser or C++26 reflection, and leaves a large amount of generated C++ to compile. The registry already holds everything needed at run time.

**Getting a component.** `Entity` gains `Has<T>()`, `Get<T>()`, `TryGet<T>(out T)`, `Add<T>()` and `Remove<T>()`, generic in C# only: each passes the generated component index to a native function that calls the description's `has`, `add` or `remove`. `TryGet` makes one call to check; `Get` checks nothing, and an access to a component the entity lacks logs an error and gives the default, as a stale entity handle does (see [Entity handles](#entity-handles)).

**The wrapper holds the entity, not the component.** `Animator` is a struct holding the `Entity` it came from; it copies nothing and points at nothing. Every property reads or writes the live value through the engine. So it is safe to keep in a field from `OnCreate` on: if EnTT moves the component's storage, or the component is removed, the next access looks it up again and fails cleanly. A wrapper pointing at the component's memory would save the lookup, and be left dangling by either.

**Field types map directly.** `Bool`, `Float` and `Uint32` become `bool`, `float` and `uint`; `Vector3` and `Float3` become `Vector3`, `Quaternion` `Quaternion`; an `Enum` becomes a generated C# enum from its value names; an `Id` with `FieldHint::Entity` becomes `Entity`; a `Guid` with `FieldHint::Asset` an `AssetId`, a type the C# API does not have yet. Strings (which allocate), the maps and `List` are left out until a script needs them, as the field types themselves were added (see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)).

**What is exposed is chosen.** A field setting, `isScriptVisible`, true by default, leaves runtime state out; a field that is not `isEditable` gets a getter only.

**Generated data, hand-written behaviour.** Generation covers fields. What a component *does* stays written by hand, as `partial` additions to the generated struct. The Animator shows why both are needed: generated, it has `Speed`, `IsLooping`, `IsRootMotionApplied`, `Graph` and `Clip`, but what gameplay actually changes is the graph's inputs and triggers ([PlayerCharacter.cpp](../src/Pikzel/Gameplay/PlayerCharacter.cpp) sets `Inputs` and pushes to `Triggers`), which are maps the generator leaves out and runtime state it never sees. So the hand-written half adds:

```csharp
public partial struct Animator {
   public void SetInput(string name, float value) { ... }
   public void SetInput(string name, Vector3 value) { ... }
   public void SetInput(string name, Quaternion value) { ... }
   public void FireTrigger(string name) { ... }
   public void SetTarget(string name, Entity target) { ... }
}
```

with names encoded to UTF-8 on the stack, as `Input` does, so setting an input each frame does not allocate. The same holds beyond components: physics forces, queries and character movement (phase 3), and transforms, with their whole-transform reads and world space, stay hand-written.

**Side effects need no hooks.** A setter writes the component and nothing else. Systems that keep derived state already notice changes: physics compares each body with the components it was built from every step and rebuilds it when they differ (see [Physics.md](Physics.md)). That also means a script setting a collider's field every frame rebuilds its body every frame.

**Cost.** Each access is one call through a function pointer, an entity check, `tryGet`, and a switch and indirect call to reach the field: about what a transform property costs now. A script that touches many fields of one component each frame could later have a whole-component get and set, copying a generated struct.

**When it is generated.**

- **The engine's components**: a small tool target builds a registry as the editor does and writes `Components.g.cs` into `Pikzel.Managed`, as a build step before the managed project is built. The generated file is committed, so that it can be read without building, and a test regenerates it and fails if it differs.
- **A game's own components**: the editor already builds the game's script project, so it writes that project's bindings from its own registry first, with the same function.

### Threading

Everything here runs on the main thread, in the world's gameplay step, like the rest of gameplay. Scripts may start threads or tasks of their own, but the engine API is only usable from inside the frame's call: from anywhere else it throws (see [Calling the engine](#calling-the-engine)).

## Phases

Scripting is being built in six phases. This document covers the first two, and the design of the sixth.

1. **Hosting and the boundary** (done): starting .NET through hostfxr, the managed assembly, function tables in both directions, exception and string rules, logging from C#.
2. **Scripts on entities** (done): the game's script project, built by the editor and loaded into a collectible `AssemblyLoadContext`; a `Script` component naming a C# class; instances created and destroyed with their entities, with `OnCreate`, `OnUpdate` and `OnDestroy` from a gameplay system, in one batched call per frame; and the first engine API: entities by stable handle, transforms, input actions and time.
3. **Physics**: queries, forces and character movement from C#, and contact and trigger events delivered to scripts, in the same batched call.
4. **Hot reload**: reloading the game's scripts while playing, when they are rebuilt. The context is already collectible and all references into it are in `ScriptRuntime`, so this phase adds unloading between frames (when no script code is on the stack), waiting for the old context to be collected, and carrying instance state across.
5. **Editor integration**: a script's public fields shown in the properties panel, and saved with the scene.
6. **Component access**: typed C# wrappers for components, generated from the `ComponentRegistry`, with `Entity.Get<T>()` and its relatives, and hand-written methods where a component's behaviour needs them, starting with the Animator's inputs and triggers (see [Component access](#component-access-planned)). It depends on none of phases 3 to 5, so it may come before them.
