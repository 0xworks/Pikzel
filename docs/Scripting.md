# Scripting

Pikzel runs C# scripts on the .NET runtime, hosted inside the engine process. This document covers the foundation that everything else in scripting is built on: how the engine starts .NET and loads its managed assembly, and how native and managed code call each other. Script components, the entity and physics APIs, hot reload and editor support come in later phases (see [Phases](#phases)).

The native side is in `src/Pikzel/Scripting/`: `ScriptHost` starts .NET and owns the connection, and `ScriptInterop.h` defines everything that crosses the boundary. The managed side is the `Pikzel.Managed` assembly in `src/Pikzel.Managed/`, whose `Interop` directory mirrors `ScriptInterop.h`, and whose `Log` class is the first piece of the C# API.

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
5. **Exchange function tables.** The engine calls `Initialize` with a table of its own functions, and `Initialize` fills in a table of managed ones (see [The boundary](#the-boundary)).

This is the only lookup by name. From here on, every call in either direction goes through a typed function pointer from one of the two tables.

While these run, hostfxr's error messages (which say, for example, which runtime versions it found and which it wanted) are sent to the engine's log with `hostfxr_set_error_writer`, so they show in the editor's console rather than on a stderr nobody sees. Status codes are turned into names and explanations (`GetHostErrorName`), from the list in dotnet/runtime's `host_error_codes.h`: a failure reads `0x80008096 FrameworkMissingFailure: no compatible .NET runtime is installed (Pikzel needs .NET 10 or later)`, not `-2147450730`.

### Lifetime

**CoreCLR cannot be unloaded.** Once started, the runtime and hostfxr stay loaded until the process exits. Destroying a `ScriptHost` calls the managed `Shutdown`, which clears the managed side's table of engine functions, but the runtime itself keeps running. A later `ScriptHost` finds it already started (hostfxr reports `Success_HostAlreadyInitialized`) and initialises the managed side again. Unloading *scripts*, as opposed to the runtime, is possible and is how hot reload will work (phase 4).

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
// The engine functions managed code can call.
struct NativeApi {
   void (*log)(ScriptLogLevel level, const char* message, int32_t length);
   int32_t (*multiply)(int32_t a, int32_t b);
};
```

```csharp
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct NativeApi {
   public delegate* unmanaged<LogLevel, byte*, int, void> Log;
   public delegate* unmanaged<int, int, int> Multiply;
}
```

`delegate* unmanaged<...>` is a C# function pointer to native code. The compiler checks every call against its signature, and the call compiles to a plain indirect call: no delegate object, no marshalling stub, no lookup. In the other direction, `ManagedApi` holds pointers to `[UnmanagedCallersOnly]` static methods, taken with `&Diagnostics.Add`. The runtime gives each such method a native entry stub that switches the thread into managed mode, so C++ calls it like any function pointer.

The two definitions of each table must agree field for field. C++ cannot read the C# file, so the agreement is checked at run time instead: the engine passes `sizeof` each table to `Initialize`, which compares them with its own and returns `ScriptResult::LayoutMismatch` (before touching either table) if they differ, and `ScriptHost` throws. A size check catches a field added on one side only, which is the likely mistake; it would not catch two fields swapped, which is why each table is kept short and in the same order in both files.

For now, `NativeApi` has logging and one trivial function, and `ManagedApi` has `Shutdown` and four diagnostic entry points (`Pikzel.Interop.Diagnostics`), one for each kind of call: a result returned from managed code, a call back into the engine, a string in both directions, and an exception. The tests drive them through `ScriptHost`, and they are the pattern later entry points follow.

To add a function: add the field to both definitions of the table, in the same position; write the function (native: a free function that catches everything; managed: an `[UnmanagedCallersOnly]` static method that catches everything); and set it where the table is filled in (`NativeFunctions` in `ScriptHost.cpp`, or `Bootstrap.Initialize`).

### Rules

**Only blittable types cross.** Fixed-size integers and floats, enums with an explicit `int32_t`/`int` underlying type, pointers, and structs made of those. They have the same bytes on both sides, so the runtime passes them as they are. The C# compiler rejects anything else in an `[UnmanagedCallersOnly]` method's signature, and `Pikzel.Managed` is marked `[DisableRuntimeMarshalling]`, so the runtime never inserts marshalling (with its hidden conversions, copies and allocations) into a call through a `delegate* unmanaged` either. `bool` is not used: C++'s is one byte, Win32's `BOOL` four, and it is clearer to pass an `int32_t` than to remember which rule applies.

**Strings are UTF-8, as a pointer and a length in bytes.** No terminating zero is needed, so a `std::string_view` passes straight through. The caller owns the memory, which is valid for the duration of the call; the callee copies what it keeps. The managed side converts with `Encoding.UTF8`, and pins its bytes with `fixed` while the engine reads them, so the garbage collector cannot move them mid-call.

**Exceptions never cross.** A C# exception reaching an `[UnmanagedCallersOnly]` method's native caller terminates the process, and so does a C++ exception unwinding through managed frames. So every managed entry point catches every exception, logs it (with its stack trace) through the engine's logger, and returns `ScriptResult::Exception`; `ScriptHost` turns that into an empty `std::optional` or `false`. Native functions called from managed code catch everything too. Results other than success or failure come back through out pointers.

**Calls are made on the main thread.** `ScriptHost` asserts that it is used from the thread that created it. Managed code may start threads of its own, and the engine's logging is thread safe, but the engine API will assume the main thread, as scene access does in C++.

### Why not Coral

[Coral](https://github.com/StudioCherno/Coral) is an MIT-licensed .NET host for game engines, and was considered. Pikzel has its own layer instead:

- **The API is narrow and fixed.** Coral is general: native code can find any type by name, create instances, and call methods and get or set fields and properties by name, with arguments described at run time. Pikzel's scripting API is a deliberate list of engine functions with stable entity handles, not arbitrary objects, so that generality would go unused.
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

## Phases

Scripting is being built in five phases. This document covers the first.

1. **Hosting and the boundary** (done): starting .NET through hostfxr, the managed assembly, function tables in both directions, exception and string rules, logging from C#.
2. **Scripts on entities**: a `Script` component naming a C# class; script instances created and destroyed with their entities, with lifecycle calls (`OnCreate`, `OnUpdate`, `OnDestroy`) from a gameplay step in the `World` update; and the first engine API: entities by stable handle, Transform, and input actions.
3. **Physics**: queries, forces and character movement from C#, and contact and trigger events delivered to scripts.
4. **Hot reload**: game scripts loaded into a collectible `AssemblyLoadContext`, separate from `Pikzel.Managed`, and reloaded when they are rebuilt. A context is unloaded only between frames, when no script code is on the stack and the engine holds no references into it.
5. **Editor integration**: a script's public fields shown in the properties panel, and saved with the scene.
