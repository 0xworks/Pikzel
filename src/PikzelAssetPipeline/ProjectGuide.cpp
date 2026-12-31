#include "PikzelAssetPipeline/ProjectGuide.h"

namespace Pikzel {

namespace {

// Nothing here may depend on the machine or the build of the engine, as the file is committed with
// the project. Pikzel.props, in Library, says where the engine is.
constexpr std::string_view GuideText = R"md(# AGENTS.md

A game made with the Pikzel engine. This file is for anyone working on it without the editor, AI agents above all.

## About this game

(Describe the game here: what it is, where its design is written down, and which of its files are made by scripts and so must not be edited by hand.)

## Layout

| Path | Holds |
|---|---|
| `Assets/` | Sources: scenes (`.pkscene`), prefabs (`.pkprefab`), animation graphs (`.pkgraph`), materials (`.pkmat`), models, textures, sounds. Each has a `.meta` file beside it. |
| `Scripts/` | The game's C# code: one `.csproj`, and `.cs` files. |
| `Project.json` | Settings: the startup scene, input actions and their bindings, collision layers. |
| `Library/` | Generated: compiled assets, script builds, saves. Never edit or commit anything in it. |

## Tools

The engine's command-line tools are in its `bin` folder, the parent of the `PikzelManagedDirectory` that `Library/Scripts/Pikzel.props` names (written when the scripts are first built). If that file is missing, ask where the engine is.

| Tool | For |
|---|---|
| `PikzelContent` | Looking at, changing and checking scenes, prefabs, graphs and materials |
| `PikzelRun` | Playing a scene without a window, with scripted input, and recording what happened |
| `PikzelAssetCompiler` | Compiling the assets |

Run `PikzelContent` or `PikzelRun` without arguments for its options. The engine's `docs` folder explains the rest: `ContentTool.md`, `Scripting.md` (the C# API, and `PikzelRun`), `Scene.md`, `Animation.md`, `Physics.md`.

## Making a change

1. **Look.** `PikzelContent query Assets/Level.pkscene` outlines a scene, and `PikzelContent query Assets/Level.pkscene Player:Light` shows a part of it. `PikzelContent describe . Light` says what a component, graph node or script class can hold (`material` for a material), and `PikzelContent assets . Crate` finds assets.
2. **Change.** Use `PikzelContent` for scenes, prefabs, graphs and materials, rather than editing their JSON: a misspelt field in the JSON is skipped as the scene loads, with only a warning. `PikzelContent edit` makes many changes at once, from a file with a change on each line, such as `set "Main Camera:Transform.translation" 0, 2, 6`. Quotes go round the whole target, not only the name. Edit scripts as text.
3. **Check.** `PikzelContent validate . --build` compiles the assets, builds the scripts, and looks for mistakes in the whole project.
4. **Play.** For example:

   ```
   PikzelRun . Level.pkscene --build --frames 180 --hold W:0-180 --trace Player:WorldTransform.translation --trace-file walk.csv --screenshot 90:walk.png
   ```

   Read the log, the trace and the picture: that it ran is not that it worked. Add `--camera 0,60,0:0,0,-1` to look at the level from above. Put what it writes outside `Assets`.

All of them exit with 1 if something is wrong.

If the game is open in the editor, save there first: a file with unsaved changes in the editor and changes on disk has to lose one of them.

## Conventions

- **Axes:** right-handed, +Y up. A character or camera faces -Z, and +X is to its right.
- **Units:** metres, kilograms, seconds, and radians. A script's own field may use degrees if its name or `[Units]` says so.
- **Rotations** are quaternions, written x, y, z, w. In C#, `Quaternion.Concatenate(a, b)` turns by a, then b.
- **Colors** are linear RGB, not sRGB.
- **Transforms** are relative to the parent. `WorldTransform` is worked out, never saved.

## Ids

- Files name assets by id: 32 hex digits, from the source's `.meta` file. Never make one up, or edit one. `PikzelContent` takes a path instead (`Models/Crate.glb`, or `Models/Crate.glb:Lid` for one of the assets in a file).
- Move, rename or delete a source together with its `.meta` file. Without it, the source gets a new id and everything that uses it breaks.
- A new source gets its `.meta` file when the project is next compiled. Commit both.
- The assets inside a model get their ids from their names, so renaming a mesh, material or clip in the modelling program breaks what uses it.
- Entities have ids of 16 hex digits. Names need not be unique, and a name that several entities share has to be replaced by an id.

## New files

`PikzelContent create Assets/Level2.pkscene` makes an empty scene, to be filled in with `add` and `set`. It makes prefabs (`.pkprefab`), animation graphs (`.pkgraph`) and materials (`.pkmat`) too. `--build` compiles a new file, which it needs before others can use it.

To be seen, a scene needs an entity with a `Camera` and one with a `Light` or `SkyLight`.

## Scripts

- A script is a public class deriving from `Pikzel.Script`, put on an entity by a `Script` component whose `className` includes the namespace (`Game.Player`). An entity can have only one.
- Public fields, and private ones marked `[SerializeField]`, can be set for each entity in the scene. A scene stores only those that differ from the class's defaults.
- Read input by action name (`Input.IsPressed("Jump")`), never by key. The actions are in `Project.json`.
- Read presses in `OnUpdate`, not `OnFixedUpdate`, which can miss them or see them twice. Move cameras in `OnLateUpdate`, after animation and physics.
- An exception disables the script that threw it, and the game plays on, so look for errors in the log.
)md";

}


std::string_view
GetProjectGuide() {
   return GuideText;
}

}
