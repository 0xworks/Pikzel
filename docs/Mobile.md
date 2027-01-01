# Mobile

Pikzel does not run on Android or iOS, and a port is not planned for now. This page records what one would need, and why C# scripting is the part to settle first, so that the question need not be researched again. Nothing here has been tried on a device.

The .NET details are as of January 2027, with .NET 11 current.

## What a port would need

Some of the groundwork exists: the runtime does not depend on the editor, shaders already compile to SPIR-V, assets are compiled ahead of time into pack files, and NRI's build has Android and iOS configurations (iOS through its Metal backend).

| Area | Today | Needed |
|---|---|---|
| Scripting | CoreCLR, started through hostfxr | Another way to run C#: see [below](#c-on-mobile) |
| Window | GLFW, which supports neither platform | A window and application lifecycle for each, including losing the drawing surface when the game is suspended |
| Rendering | Designed for desktop GPUs | A cheaper path: lower resolution, fewer shadow cascades, simpler materials, and fewer full-screen passes, which cost more on the tile-based GPUs in phones |
| Textures | BC7 and BC5, which many phone GPUs cannot read | ASTC, chosen for each target platform when assets are compiled |
| Input and UI | Keyboard, mouse and gamepad | Touch, on-screen controls, and layouts that avoid notches and rounded corners |
| Packaging | For the system it runs on only | Cross-compiling to ARM64, each store's package format and signing, and reading assets from inside the package |

iOS also needs a Mac to build on, and shaders compiled for Metal.

## C# on mobile

The engine finds and starts a desktop .NET installation (see [Hosting .NET](Scripting.md#hosting-net)), then loads the game's scripts as a DLL. Neither step carries over to a phone as it is. There are two candidates to replace them:

- **NativeAOT** compiles C# ahead of time to native code. The engine's managed assembly and the game's scripts would become one native library that the engine calls like any other, with no runtime to find or start.
- **CoreCLR** became the [default runtime for .NET MAUI's mobile apps](https://devblogs.microsoft.com/dotnet/dotnet-maui-moves-to-coreclr-in-dotnet-11/) in .NET 11, replacing Mono. But those are applications that .NET starts itself. The same announcement says that "embedding APIs" were left out of .NET 11, without saying which, so it is unclear whether a C++ engine could host it.

**NativeAOT looks the better fit.** It avoids the hosting question, and the boundary between the engine and C# is already [tables of function pointers](Scripting.md#function-tables), with managed entry points marked `[UnmanagedCallersOnly]`, which NativeAOT supports. Desktop builds would stay on CoreCLR, and keep hot reload.

The obstacle is Android, where NativeAOT is [still experimental](https://learn.microsoft.com/dotnet/core/deploying/native-aot/). Microsoft says it intends to advance that support, but has given no release for it. Its lack of built-in Java interop should matter little here, since scripts call the engine rather than Java.

### What would change in Pikzel.Managed

- **Starting.** The bootstrap function would be exported by name from the native library, instead of being looked up through hostfxr.
- **Loading scripts.** NativeAOT cannot load assemblies at run time, so `GameLoadContext` would not be used. The game's scripts would be linked in when the game is packaged, with no hot reload on the device.
- **Finding scripts and their fields.** `ScriptRuntime` and `ScriptFields` use reflection (`GetTypes`, `Activator.CreateInstance`, `FieldInfo`). NativeAOT removes code it cannot see being used, so the game's assembly would have to be kept whole. Creating arrays and lists from a type known only at run time needs particular testing. A source generator could replace the reflection.
- **Saving.** `SaveData` uses `System.Text.Json` with reflection. Under NativeAOT it should use source-generated type information, which would probably change how a game calls `Save` and `TryLoad`.

Until then, avoid making this harder: do not generate code at run time in `Pikzel.Managed` (`System.Reflection.Emit`, for example), and think twice before adding reflection.

## When to look again

When .NET 12 is released, expected in November 2027, or sooner if NativeAOT on Android stops being experimental. Two small experiments should come before any commitment to a port:

1. **Build the managed side with NativeAOT on Windows or Linux**, where it is fully supported, and run the scripting tests against it. This finds most of the problems above without a phone.
2. **Run HelloTriangle on an Android phone**, calling one C# function. This tests NRI, the phone's Vulkan driver, the window code, and NativeAOT on Android.
