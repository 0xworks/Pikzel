# Player

`PikzelPlayer` (`src/PikzelPlayer`) plays a game in a window of its own, without the editor:

```
PikzelPlayer [project or game directory]
```

The directory is a project being developed, or a packaged game (see [Packaged games](#packaged-games)). With none given, the player plays the packaged game in the `Game` folder beside it, which is how a shipped game starts: double-click the executable.

It opens the game's startup scene and plays it the way the editor's Play does. It draws the scene from the active camera, with the game's UI on top, and gives the game the keyboard, mouse and gamepads while its window has the focus. There is no editor UI and no Dear ImGui. Closing the window ends the game, and so does the game itself, through `Application.Quit`.

It is the first half of shipping a game. The second half, packaging, collects what the player reads into one folder that runs on another machine (see [Packaging](#packaging)).

## What it reads

The player reads only what a project compiles to, never its sources:

- `Project.json`, for the startup scene, input actions, collision layers, audio mix and fixed update rate (see `Asset/ProjectSettings.h`).
- The compiled assets, through the asset manager. The startup scene is loaded by its id: a scene's compiled asset has the same id as its source, so the id in the project file names both.
- The built assembly of the project's scripts, if it has any.

Where each of those is depends on whether the game is a project or a package. `GameFiles` (`Game/GameFiles.h`) finds them, and the rest of the player only sees the three locations, so it plays both alike. In a project they are where the editor and tools put them:

```
MyGame/
   Project.json
   Library/Assets/                        compiled assets
   Library/Scripts/bin/Debug/<Name>.dll   the scripts, as last built
```

The player does not use the asset database, which knows about sources, and it does not compile anything. Compile a project and build its scripts first: the editor does both when it opens a project and when it plays, and `PikzelAssetCompiler` and `dotnet build` in the `Scripts` folder do them without it. A project with scripts that have never been built fails to start with a message saying so, rather than playing without the code its scenes expect.

### Packaged games

A packaged game is a folder named `Game`, beside the player:

```
PikzelPlayer.exe
Shaders.pak  Fonts/  Managed/       the engine's own files
ThirdPartyNotices.txt               the licences of the libraries in the player (see Licences)
msvcp140.dll  vcruntime140.dll ...  the Visual C++ runtime (see The Visual C++ runtime)
README.txt ...                      the project's own extra files (see Extra files)
dotnet/                             the .NET runtime the scripts run on (see Packaged .NET)
Game/
   Game.json                        the manifest
   Project.json
   Assets.pak                       the compiled assets, packed into one file (see Packs)
   Scripts/<Name>.dll               the scripts' build output, with its deps.json
```

The manifest is what makes a folder a packaged game rather than a project, so a directory given on the command line is read as a package if it has one:

```json
{
   "format": "Pikzel Game",
   "version": 2,
   "name": "My Game",
   "scriptAssembly": "Scripts/MyGame.dll"
}
```

`name` is the window's title, since the folder's own name is no longer the game's. `scriptAssembly` is relative to the `Game` folder, and left out for a game without scripts. It is named rather than found because the assembly keeps the file name of its script project, which only whatever built the package knows. The file name matters because .NET resolves the assembly's own dependencies through the `deps.json` beside it, by name (see `Interop/GameLoadContext.cs` in `Pikzel.Managed`). A manifest whose `scriptAssembly` leads outside the `Game` folder is refused. Version 1 packages kept their compiled assets loose, in an `Assets` folder; the player refuses them with a message to package the game again.

The engine's files are separate from the game's, beside the executable rather than in `Game`, because they belong to the player: one build of the player runs any game. The engine links statically, so the only libraries the player needs beside it are the Visual C++ runtime's. It does not link the importers and the rest of the asset pipeline, which are a library of their own (see [Two libraries](AssetSystem.md#two-libraries)).

A package of AnimationTest is 104 MB in a debug build: 82 MB of assets, 23 MB of debug executable, and 3 MB of shaders carrying their source as debug information.

Everything else it needs is found next to the executable: compiled shaders in `Shaders/` (or in `Shaders.pak`, in a package), the default font in `Fonts/`, and the engine's managed assembly in `Managed/`. Nothing points into the source tree or the build tree, so a copy of the executable and those folders runs wherever it is put.

## Packaging

A package is made in the editor, with **File > Package Game...**, or from the command line, with `PikzelPackager` (`tools/PikzelPackager`):

```
PikzelPackager <project directory> <output directory> [--name <name>]
```

Both take the same steps (see `PikzelAssetPipeline/GamePackage.h`):

1. **Compile the project's assets.** The tool compiles them as `PikzelAssetCompiler` does; the editor compiles whatever changed on disk, as it does when it gets the focus back.
2. **Check that everything compiled** (`CollectPackageAssets`). A source that failed to compile stops packaging: a game shipped without one of its assets would fail later, and less clearly. So does a project with no startup scene, which the player could not start.
3. **Build the scripts in Release** (`ScriptBuilder::BuildRelease`), into `Library/Scripts/bin/Release`, beside the editor's Debug builds. The editor builds Debug so that a debugger can step through scripts; a shipped game should run optimised code.
4. **Write the folder** (`WriteGamePackage`): the player, the engine's files it needs from beside it with the shaders packed, the .NET runtime (see [Packaged .NET](#packaged-net)), and the game's `Project.json`, packed compiled assets and script build output, then the manifest.

**Shaders without their source.** Package from a release build. A debug build's shaders carry their whole Slang source as debug information, and are about sixteen times the size (3.1 MB against 0.2 MB for the engine's shaders; see [Shaders](Renderer.md#shaders) in Renderer.md).

**Only the player's engine files.** Every program in the build shares the `Shaders`, `Fonts` and `Managed` folders in `bin`, so they also hold the editor's shaders and fonts, the examples' shaders, and the managed assembly's `.pdb` and `runtimeconfig.dev.json` (which points .NET at this machine's NuGet folders). Copying the folders whole would ship all of that. The build lists the player's files instead, as each target adds them (`cmake/PlayerFiles.cmake`): the shaders compiled for the `Pikzel` target, the Noto Sans font with its licence, which the font's licence requires to go with it, and the managed assembly with the `deps.json` and `runtimeconfig.json` the .NET host reads. `PikzelPlayer`'s CMakeLists writes the list beside the player, as `PikzelPlayerFiles.txt`, and the packager copies exactly that. Naming the files in the packager instead would go stale whenever a shader was added; it refuses to package if the list is missing.

**Licences.** The player has its libraries linked into it, and most of their licences ask that their notice go with every copy. `ThirdPartyNotices.txt`, at the root of the package, has them all. The build writes it (`cmake/ThirdPartyNotices.cmake`) from the licence file of each dependency the player links, as it is declared in `cmake/Dependencies.cmake`, so the text is always that of the version linked, and a build with Tracy or D3D12 lists what those add. The few that come without such a file have theirs in `cmake/Licenses`. A list kept in the packager would go stale whenever a library was added or upgraded. It covers the engine only: crediting what a game itself uses, such as its sounds and models, is up to the game.

**The Visual C++ runtime.** The player is linked to the Visual C++ runtime's DLLs, as MSVC programs are by default. A machine with Visual Studio has them, and many others do because some program installed them, but a game cannot count on that, and without them Windows refuses to start it. So a package carries them beside the executable, which is the first place Windows looks. The build finds the redistributable DLLs of the compiler it uses, with CMake's `InstallRequiredSystemLibraries`, copies them beside the player and adds them to its list of files (`src/PikzelPlayer/CMakeLists.txt`). It takes the whole set rather than the few the player imports today, so that it cannot go stale. Linking the runtime statically would need no DLLs, but every library the engine links must then be built the same way. The debug runtime may not be redistributed, so a debug build adds none, and its packages run only where Visual Studio is installed.

**Extra files.** Everything in a project's `Package` folder, beside `Project.json`, is copied to the package's root, folders included. It is for what goes with a game but the game does not read: a readme, its licence, the credits its assets ask for. A file there that would replace one of the package's own stops the packaging. Packaging over an earlier package empties it first, so keep such files in the project, not in the package.

**In the editor**, the command asks for a folder and writes the package into a folder named after the game inside it, so that choosing the desktop or a builds folder works. If the folder chosen is itself an earlier package, it is written there instead, replacing it. Packaging uses the files as saved, so unsaved changes to the open scene are not in the package, which a warning says. It starts once the editor's background compile and any script build have finished, and the Release build and the copying run in the background (`GamePackaging` and `PackageJob` in `src/PikzelEd`), with the editor still usable. A card in the corner of the editor shows which step is under way (compiling the assets, building the scripts in Release, writing the package) and the time taken so far. The editor starts no Debug builds of the scripts meanwhile, since two builds of one project would share its restore files (`obj/project.assets.json`), and Play waits for packaging to finish. When it is done, a toast says where the package is. The folder is not opened in the file manager, which would take the user out of the editor. Errors, including the scripts' build errors, go to the console.

The executable is the player, renamed after the game (`--name`, or the project folder's name, which is the name the editor uses), since that is what a player of the game double-clicks. The player finds its game beside itself whatever it is called. The player copied is the one built beside the packager or the editor, so a package runs the engine they were built from, and building either builds `PikzelPlayer` too.

**The icon.** A game's icon is `Icon.ico`, beside `Project.json`; there is no setting for it, as there is none for the project's `Thumbnail.png`. If the project has one, the package's copy of the executable is given it (`PikzelAssetPipeline/ExecutableIcon.h`), and Explorer, the game's window and its taskbar button all show it. Without one they show the system's default. Put several sizes in the file, from 16 to 256 pixels, as Windows picks the nearest to the size it needs. A program normally has its icon compiled in from a `.rc` file, but packaging compiles nothing, so the images are added to the finished executable as the same resources, with Windows' own `UpdateResource`. Only that data is added: the code that ships is still the player that was built and tested. The icon is named `GLFW_ICON`, which is the name GLFW gives its windows the icon of. A file that is not a `.ico` stops packaging before an earlier package is touched. Only Windows executables hold an icon, so packaging on another platform warns and goes without. A signature covers an executable's resources, so sign the packaged executable, not the player.

**Only the assets the project has.** `Library/Assets` is a cache, and can still hold the compiled files of sources since deleted. The packager copies the compiled assets of the sources the asset database finds, and nothing else. It copies all of those, not only the ones the startup scene uses: scripts can load assets the scenes never mention, and nothing can see which yet.

**Writing over a package.** The output directory is created if it does not exist. If it holds an earlier package (a `Game/Game.json`), it is emptied first, so a package never keeps files its game no longer has. Any other directory must be empty, and the packager refuses to write over the project or the player: a mistyped path must not delete anything but a package. The manifest is written last, so a package that failed partway is not mistaken for a whole one. It is not taken for an earlier package either, so delete it by hand before trying again.

### Packs

The compiled assets go into one file, `Game/Assets.pak`, and the player's shaders into another, `Shaders.pak` beside the executable, rather than being copied as folders of loose files. AnimationTest has 161 compiled assets, and a larger game has thousands.

**Why.** Opening a file is one of the slower things loading does. The operating system resolves the path and checks permissions on every open, and on Windows an antivirus scanner may inspect the file before the open returns. A pack is opened once, when the game starts. Finding a file in it after that is a binary search in memory. A pack also makes the package tidier, and keeps a player from swapping one asset for another by accident.

**The format** (`Core/PackFile.h`) is a header, a table of contents sorted by name, the names, and then the files' bytes, each starting on a 16-byte boundary. Each entry is the file it was made from, unchanged: an asset under its id in hex, a shader under its file name. A pack knows nothing about what it holds. A compiled asset already carries its own header, type, id and version, and they are checked as it is read, whichever place it is read from. So `ReadAssetFile` has one overload for a directory and one for a pack, and both end in the same `DeserializeAsset`. The table is sorted so that a lookup needs no hash table built at startup, only `std::ranges::lower_bound` over the table as it is.

**Reading.** `PackFile` maps the file into memory (`Core/MappedFile.h`, the engine's one wrapper around `CreateFileMapping`/`MapViewOfFile` and `mmap`) and reads only the header and table. An entry is a span into the mapping. The operating system reads its pages from disk when they are first touched, and keeps them in its file cache. Nothing changes a pack once it is open, so the asset manager's load jobs read from it on any thread without locking. The pack's offsets and sizes are all checked against the file's size when it is opened, so a truncated or corrupt pack fails there, with a message, instead of being read out of bounds later.

**Who reads which.** `AssetManagerSettings` takes either a `directory` (a project's `Library/Assets`) or a `pack` (a package's `Assets.pak`), and `GameFiles` gives the player whichever the game has. `Shader` reads from `Shaders.pak` if there is one beside the executable, and from the `Shaders` folder otherwise. Builds have no pack, so a recompiled shader is picked up as before. Many parts of the renderer create shaders, so the shader pack is opened the first time one is loaded, and kept in a function-local static rather than passed to each of them. It is never written after it is opened, so this is not shared mutable state.

**Left loose.** The font stays a file, because its licence has to go with it as a file anyone can read. The managed assemblies stay files, because .NET loads them by path. A pack's entries are not compressed. Textures, which are most of a typical pack, are already compressed to block formats when they are compiled (see [Texture compression](AssetSystem.md#texture-compression)), which also saves GPU memory. Compressing the pack as well would add a dependency and decompression time for a smaller saving.

On Windows a mapped file cannot be replaced while it is mapped, so a package cannot be written over while its game is running. Packaging fails then, and says so.

The copying is apart from the compiling and building so that it can be tested without a .NET SDK or a project to compile (`tests/Game/GamePackageTests.cpp`).

### Packaged .NET

The scripts run on .NET, which the machine a game is played on may not have. A package therefore carries its own copy, in a `dotnet` folder beside the player, laid out as an installation of .NET is:

```
dotnet/
   LICENSE.txt  ThirdPartyNotices.txt
   host/fxr/<version>/hostfxr.dll
   shared/Microsoft.NETCore.App/<version>/      CoreCLR, hostpolicy and the base class library
```

**Which runtime.** The packager copies the runtime the player would run on where it is packaged: `FindDotnetRuntime` (`Scripting/ScriptHost.h`) asks hostfxr which framework it would choose for `Pikzel.Managed.runtimeconfig.json`, with the same roll-forward rules as starting it (`hostfxr_resolve_frameworks_for_runtime_config`, which resolves without starting anything). So a game ships on the runtime it was built and tested on, rather than on whichever version a player has installed. In the editor this is worked out on the main thread before packaging starts, as that is where the editor hosts .NET. Only that one framework is copied, with the hostfxr that resolved it, not the other versions and frameworks (ASP.NET Core and so on) an installation may hold. Its licence and third-party notices go with it, as its MIT licence asks.

**How the player uses it.** If there is a `dotnet` folder beside the player, it passes it to `ScriptHost` as its `dotnetRoot`. nethost then finds hostfxr under it (`get_hostfxr_path` with `dotnet_root`), and hostfxr resolves the framework under it (`hostfxr_initialize_for_runtime_config` with `dotnet_root`). Given a root, .NET looks nowhere else, so a package never mixes its runtime with an installed one. A player built with the engine has no `dotnet` beside it, and runs on the installed .NET, as the editor and `PikzelRun` do.

**Why a private installation, rather than a self-contained app.** .NET's own way to ship a runtime is to publish an application self-contained: the runtime's files flat beside the app, and a runtimeconfig that names them instead of a framework. That would mean publishing `Pikzel.Managed` and the game's scripts that way, merging their dependency files, and changing how the game's assembly finds its dependencies (see `Interop/GameLoadContext.cs`). The private installation needs none of that: the runtimeconfig, the deps.json files and the loading of the game's scripts stay exactly as they are in development, and the only difference is the root hostfxr is given. What self-contained publishing would allow is trimming the runtime to what the code uses, but the script field system finds fields by reflection, which trimming breaks unless every use is described to it. The whole framework is about 70 MB, which is the price.

## How it starts a game

The player and `PikzelRun` start a game the same way, through `GameSession` (`Game/GameSession.h`; see [The world](Scene.md#the-world-running-a-scene) in Scene.md). The session registers the components, starts .NET, loads the scripts, and makes a world from the project's settings. The player then adds what a headless run does not need:

- a window, a graphics device and a swap chain with a depth buffer;
- a `SceneRenderer` and a `UiRenderer`, both drawing straight into the swap chain's back buffers, so there is no off-screen image to copy;
- an `AutoExposure` for the game's view;
- an `AudioDevice`, pulling from a `Mixer` the world's audio system plays through. If there is no sound device the game plays silently, with a warning, as in the editor.

The startup scene is loaded fully before the game's first frame, so the game does not open with models popping in. Assets a scene uses later stream in over a few frames, as they do everywhere.

When the game changes to another scene, the GPU copies of the last one's meshes, materials and textures are released (`SceneRenderer::ReleaseAssets`) before the new one's load, so that they do not pile up over a long game. Assets both scenes use are loaded again, behind the loading screen, which is simpler than working out which those are. A scene that is loaded again, as when a level is restarted, keeps them.

### The loading screen

Until something is presented to a new window, the system fills it with a blank background, white on Windows, which used to show for the moment the player spent creating the graphics device and loading the scene. Now the window opens hidden (`WindowSettings::isVisible`), the loading screen's first frame is presented into it, and only then is it shown.

The loading screen (`src/PikzelPlayer/LoadingScreen.h`) shows the game's name, as its window does, over a thin bar that sweeps back and forth, and in the bottom right corner the Pikzel mark beside "Made with Pikzel Engine". It is drawn by the game UI's `UiRenderer`, from a `UiDrawList` of its own, in the default font, with sizes scaled to the window's height. The mark is drawn from its geometry with `UiDrawList::AddConvexPolygon`, which anti-aliases polygon edges as Dear ImGui does, so it needs no image and stays sharp at any size (see `docs/branding/README.md`).

The bar does not measure progress. The scene renderer finds out which materials and textures a scene needs only as it loads the meshes that use them, so the total grows while loading, and a bar measuring it would run backwards.

The scene's own file is read at once, but its meshes, materials and textures load without blocking: `SceneRenderer::RequestAssets` starts their loads, and each frame of the loading screen calls `SceneRenderer::ContinueLoadingAssets`, which uploads what has finished for up to 20 ms and reports whether anything is still loading. Keeping frames coming lets the bar move and the window answer the system, which would otherwise mark it as not responding during a long load. The editor keeps the blocking `SceneRenderer::LoadAssets`, which does the same and waits.

The screen stays up for at least a second, so that a game that loads in a moment does not flash it too briefly to read, and fades in and out over a quarter of a second. The game's time starts only after it has faded out, and keys pressed meanwhile are dropped. Closing the window while loading ends the player.

The order in which these objects are declared is their lifetime. The job pools come first and the asset manager after them, because the session's world runs jobs on both. The mixer comes before the session, so it outlives the world's audio system, and the audio device comes after the mixer, so it stops pulling sound first. Before anything is destroyed, the player waits for the GPU to finish the frames in flight.

## No console, and the log

On Windows the player is a windowed program (`WIN32_EXECUTABLE` in its CMakeLists), not a console one, so that a game started from the desktop opens no console window beside its own. It still starts at `main`, through `/ENTRY:mainCRTStartup`, rather than the `WinMain` a windowed program starts at by default, so that it reads its arguments as it does everywhere else. `PikzelRun`, `PikzelPackager` and the other tools stay console programs. On other platforms a program has no console unless a terminal started it, so there is nothing to change.

Without a console, the log needs somewhere else to go, and so does an error that stops the game:

- **A log file.** The player logs to `Player.log` in a folder named after its executable, in the user's local application data (`Filesystem::GetUserDataDirectory`): `%LOCALAPPDATA%\Courier\Player.log` for a package whose executable is `Courier.exe`. Not beside the game, as a game installed under Program Files cannot write there. The game's saves are in the same folder, under `Saves` (see "Saving data" in [Scripting.md](Scripting.md#saving-data)), so everything the game writes is in one place. The last run's log is kept as `Player-prev.log`, so a run that went wrong can be read after the game has been started again (`LogSettings` in `Core/Log.h`). Warnings and errors are written to the file at once, and the rest within a second, so a crash, or the game being ended from outside, loses little.
- **A terminal still shows it.** Started from a terminal, the player takes that terminal's console for its output (`AttachConsole(ATTACH_PARENT_PROCESS)`), so the log shows there while a game is developed. The terminal does not wait for a windowed program, so its prompt comes back at once and the log prints after it. Output redirected to a file or a pipe stays where it was sent.
- **A message box for a fatal error**, saying what went wrong and where the log is, when the game was started from the desktop and so has no terminal to say it in. Started from a terminal or a script, the player only logs the error and exits with 1: a box would hold a script up until someone closed it.

Making the player a console program and having the packager change the copy's subsystem (as `editbin /SUBSYSTEM:WINDOWS` does) was the alternative. It keeps a console during development, but the package would then run a different program from the one built and tested.

## The window

A project says how its game's window opens, in `Project.json` (see `GameWindowSettings` in `Asset/ProjectSettings.h`):

```json
"window": { "title": "My Game", "width": 1920, "height": 1080, "isFullscreen": true }
```

Every field is optional, and the file leaves out any that has its default: a 1280×720 window titled with the game's name, which is the project folder's name or the package manifest's `name`. The size is the drawable area at 100% display scale, and grows with the display's scale setting as the editor's window does. These are project settings rather than player options, so every build of a game opens the same way. The editor's own window ignores them. There is no editor field for them yet: edit the file by hand.

The settings are kept apart from Platform's `WindowSettings`, which the player makes from them, so that project settings can still be read where there is no window, such as by the asset compiler.

**Full screen** fills the primary monitor at its current resolution and refresh rate, rather than switching the display to another mode (`WindowSettings::isFullscreen`). Switching modes is slow, makes the monitor go blank, and rearranges every other window on the desktop. Keeping the desktop's mode makes going full screen, and leaving it with Alt+Tab, instant. The cost is that the game always renders at the monitor's full resolution. Rendering at a lower resolution and scaling up is the renderer's job, not the display's (see [Render scale](SceneRenderer.md#render-scale)), and the game's UI then stays sharp.

## The frame

Each frame the player:

1. Polls the window's events. While the window is minimised it waits for events instead, so a minimised game uses no CPU.
2. Gives the game's UI its view: the framebuffer's size in pixels, which is what UI units are worked out from, and the window's size in screen coordinates, which is what cursor positions are in. On Windows the two are the same; on macOS and Wayland at a display scale above 100% they are not, which is why `Window::GetSize` exists beside `GetFramebufferSize`.
3. Runs the world for one frame (`World::Update`), with the window's input and the time since the last frame. If the game asked to end in that frame (`Application.Quit` in a script; see [Quitting](Scripting.md#quitting)), the player stops here and closes, without drawing the frame. Before the frame the world is told whether the window is full screen, and after it the window is switched if the game changed that (`Application.IsFullscreen`; see [Full screen](Scripting.md#full-screen)). The swap chain picks up the new size at its next frame. The render quality is passed the same way (`Application.RenderQuality`; see [Render quality](Scripting.md#render-quality)); it starts at Low on an integrated GPU and High on any other.
4. Sets the cursor. It is captured, hidden and unbounded so it can turn a camera, unless the game's UI asks for it to be shown (for a menu) or the window has lost the focus.
5. Draws the scene from the active camera, and the game's UI over it, and presents.

The editor does the same steps in a different setting. There, the game is drawn into a viewport panel, and the game has the input only after a click into the viewport. Alt+M gives the input back to the editor.

**Input after a gap.** When the window gets the focus back, or is restored after being minimised, the world is told the next frame follows a gap (`World::ResumeInput`). A key released while the game was in the background is then not still held, and the cursor's jump is not read as a turn of the camera. The same happens when the cursor changes between captured and shown, because the two are measured differently.

**Escape belongs to the game.** Escape reaches the game like any other key, for its own pause menu, in the player and the editor alike. The editor takes the input back with Alt+M instead, so that a game's use of Escape can be tried there.

**Frame rate counter.** Ctrl+Shift+F11 shows or hides the frame rate, with the average and longest frame time of the last half second, over any game (`FrameRateCounter`). It works in every build, including a packaged release, to check a game's performance on a machine with no profiler. The combination is meant to be one no game uses, but the game does see the keys too. With v-sync the rate stops at the display's, so the counter shows whether a game keeps up, not how much time it has to spare; [Profiling.md](Profiling.md) covers that.

**No camera.** A scene with no active camera is cleared to a dark colour, with a warning logged once, and the game's UI is still drawn over it. A game whose first scene is only a menu still works that way, although it is better to give the scene a camera.

## Not yet

- **Package settings in the editor.** The editor names the package after the project folder, and has no field for another name, as `--name` gives the tool.
- **A release player.** The packager copies whichever player it was built with, so a debug build packages a debug player, with Vulkan validation on. Package from a release build to ship.
- **Several packs.** A game's assets are one pack. Splitting them, such as per level or for patches and downloadable content, waits for a game that needs it.
- **Resizing the window from a script.** A script can switch between a window and full screen (`Application.IsFullscreen`), but not choose the window's size, and there is no Alt+Enter.
