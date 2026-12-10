# Player

`PikzelPlayer` (`src/PikzelPlayer`) plays a game in a window of its own, without the editor:

```
PikzelPlayer [project or game directory]
```

The directory is a project being developed, or a packaged game (see [Packaged games](#packaged-games)). With none given, the player plays the packaged game in the `Game` folder beside it, which is how a shipped game starts: double-click the executable.

It opens the game's startup scene and plays it the way the editor's Play does. It draws the scene from the active camera, with the game's UI on top, and gives the game the keyboard, mouse and gamepads while its window has the focus. There is no editor UI and no Dear ImGui. Closing the window ends the game, and so does the game itself, through `Application.Quit`.

It is the first half of shipping a game. The second half, packaging, collects what the player reads into one folder that runs on another machine. The layout of that folder is settled and the player runs from it, but nothing builds one yet (see [Not yet](#not-yet)).

## What it reads

The player reads only what a project compiles to, never its sources:

- `Project.json`, for the startup scene, input actions, collision layers and fixed update rate (see `Asset/ProjectSettings.h`).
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
Shaders/  Fonts/  Managed/          the engine's own files
Game/
   Game.json                        the manifest
   Project.json
   Assets/                          compiled assets, as in a project's Library/Assets
   Scripts/<Name>.dll               the scripts' build output, with its deps.json
```

The manifest is what makes a folder a packaged game rather than a project, so a directory given on the command line is read as a package if it has one:

```json
{
   "format": "Pikzel Game",
   "version": 1,
   "name": "My Game",
   "scriptAssembly": "Scripts/MyGame.dll"
}
```

`name` is the window's title, since the folder's own name is no longer the game's. `scriptAssembly` is relative to the `Game` folder, and left out for a game without scripts. It is named rather than found because the assembly keeps the file name of its script project, which only whatever built the package knows. The file name matters because .NET resolves the assembly's own dependencies through the `deps.json` beside it, by name (see `Interop/GameLoadContext.cs` in `Pikzel.Managed`). A manifest whose `scriptAssembly` leads outside the `Game` folder is refused.

The engine's files are separate from the game's, beside the executable rather than in `Game`, because they belong to the player: one build of the player runs any game. The engine links statically, so the player needs no libraries of its own beside it.

The layout was tried by hand: AnimationTest's `Project.json`, `Library/Assets` and script build output copied into a `Game` folder, beside a copy of the player and its `Shaders`, `Fonts` and `Managed` folders and nothing else. It plays from there, started from another working directory. That folder is 107 MB in a debug build, almost all of it the debug executable.

Everything else it needs is found next to the executable: compiled shaders in `Shaders/`, the default font in `Fonts/`, and the engine's managed assembly in `Managed/`. Nothing points into the source tree or the build tree, so a copy of the executable and those folders runs wherever it is put.

## How it starts a game

The player and `PikzelRun` start a game the same way, through `GameSession` (`Game/GameSession.h`; see [The world](Scene.md#the-world-running-a-scene) in Scene.md). The session registers the components, starts .NET, loads the scripts, and makes a world from the project's settings. The player then adds what a headless run does not need:

- a window, a graphics device and a swap chain with a depth buffer;
- a `SceneRenderer` and a `UiRenderer`, both drawing straight into the swap chain's back buffers, so there is no off-screen image to copy;
- an `AutoExposure` for the game's view;
- an `AudioDevice`, pulling from a `Mixer` the world's audio system plays through. If there is no sound device the game plays silently, with a warning, as in the editor.

The startup scene is loaded fully before the first frame (`SceneRenderer::LoadAssets`), so the game does not open with models popping in. Assets a scene uses later stream in over a few frames, as they do everywhere.

The order in which these objects are declared is their lifetime. The job pools come first and the asset manager after them, because the session's world runs jobs on both. The mixer comes before the session, so it outlives the world's audio system, and the audio device comes after the mixer, so it stops pulling sound first. Before anything is destroyed, the player waits for the GPU to finish the frames in flight.

## The window

A project says how its game's window opens, in `Project.json` (see `GameWindowSettings` in `Asset/ProjectSettings.h`):

```json
"window": { "title": "My Game", "width": 1920, "height": 1080, "isFullscreen": true }
```

Every field is optional, and the file leaves out any that has its default: a 1280×720 window titled with the game's name, which is the project folder's name or the package manifest's `name`. The size is the drawable area at 100% display scale, and grows with the display's scale setting as the editor's window does. These are project settings rather than player options, so every build of a game opens the same way. The editor's own window ignores them. There is no editor field for them yet: edit the file by hand.

The settings are kept apart from Platform's `WindowSettings`, which the player makes from them, so that project settings can still be read where there is no window, such as by the asset compiler.

**Full screen** fills the primary monitor at its current resolution and refresh rate, rather than switching the display to another mode (`WindowSettings::isFullscreen`). Switching modes is slow, makes the monitor go blank, and rearranges every other window on the desktop. Keeping the desktop's mode makes going full screen, and leaving it with Alt+Tab, instant. The cost is that the game always renders at the monitor's full resolution. Rendering at a lower resolution and scaling up is the renderer's job (upscaling), not the display's.

## The frame

Each frame the player:

1. Polls the window's events. While the window is minimised it waits for events instead, so a minimised game uses no CPU.
2. Gives the game's UI its view: the framebuffer's size in pixels, which is what UI units are worked out from, and the window's size in screen coordinates, which is what cursor positions are in. On Windows the two are the same; on macOS and Wayland at a display scale above 100% they are not, which is why `Window::GetSize` exists beside `GetFramebufferSize`.
3. Runs the world for one frame (`World::Update`), with the window's input and the time since the last frame. If the game asked to end in that frame (`Application.Quit` in a script; see [Quitting](Scripting.md#quitting)), the player stops here and closes, without drawing the frame.
4. Sets the cursor. It is captured, hidden and unbounded so it can turn a camera, unless the game's UI asks for it to be shown (for a menu) or the window has lost the focus.
5. Draws the scene from the active camera, and the game's UI over it, and presents.

The editor does the same steps in a different setting. There, the game is drawn into a viewport panel, and the game has the input only after a click into the viewport. Escape gives the input back to the editor.

**Input after a gap.** When the window gets the focus back, or is restored after being minimised, the world is told the next frame follows a gap (`World::ResumeInput`). A key released while the game was in the background is then not still held, and the cursor's jump is not read as a turn of the camera. The same happens when the cursor changes between captured and shown, because the two are measured differently.

**Escape belongs to the game.** In the editor Escape is how to take the input back. In the player there is nothing to take it back to, so Escape reaches the game like any other key, for its own pause menu.

**No camera.** A scene with no active camera is cleared to a dark colour, with a warning logged once, and the game's UI is still drawn over it. A game whose first scene is only a menu still works that way, although it is better to give the scene a camera.

## Not yet

- **Packaging.** A tool, or an editor command, that builds the folder above from a project: compiling it and building its scripts first, copying the player and its files, and writing the manifest. Scripts are built in the Debug configuration for now, as the editor builds them; a package should have a Release build.
- **Changing the window while playing.** A game cannot switch between a window and full screen, or change its size, from a script, and there is no Alt+Enter. The project's settings apply when the game starts.
- **Changing scenes.** The player plays the startup scene only. Scripts cannot load another scene yet.
- **Self-contained .NET.** Scripts run on the .NET runtime installed on the machine, so a player that ships needs it installed too, or the runtime packaged with the game.
