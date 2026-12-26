# Content Tool

`PikzelContent` (`tools/PikzelContent`) looks at, changes and checks a project's scenes, prefabs and graphs from the command line:

```
PikzelContent describe [<project>] [<name>...]        what files can hold
PikzelContent assets <project> [<text>]               the project's assets, and their ids
PikzelContent query <file> [<target>...]              what a file holds
PikzelContent set <file> <target> <value>             change a value
PikzelContent add <file> <target> [<parent>]          add an entity or a component
PikzelContent remove <file> <target>                  remove one, or put a value back to its default
PikzelContent edit <file> <script or ->               make many changes, listed in a file or on standard input
PikzelContent validate <project or file>...           look for mistakes

--build     compile the project's assets and build its scripts first
```

It is for whoever works on a game without the editor: a script, a build machine, or an AI agent. It needs no window or GPU. [PikzelRun](Scripting.md#running-a-game-headlessly) is its companion: one makes a change, the other plays the game to see what the change did.

A new project's `AGENTS.md` tells an agent about both, and how to use them together.

## Why not edit the text?

Scene files are JSON, and can be edited as text. But loading is deliberately forgiving (see [Files that are wrong](SceneSerialization.md#files-that-are-wrong)): an unknown field is skipped with a warning, so that a file from a newer engine still opens. A misspelt field is then skipped too, and the light is as bright as it ever was. An asset id that is wrong by a digit is no error either, only a mesh that does not appear.

The tool is built on the engine's own `ComponentRegistry`, `NodeRegistry`, loaders and serializers. It therefore knows every component without a list of its own to fall out of date, refuses a value that would not load, and saves what the editor would.

## Targets

A target says what to look at or change: an owner, then a component or field after a colon. It is the form that `PikzelRun --trace` takes.

| Target | Names |
|---|---|
| `Player` | an entity, by name |
| `0c03c7d3a3e53cff` | an entity, by `Id` |
| `Player:Light` | a component |
| `Player:Light.intensity` | a field |
| `Player:MeshInstance.materials.0.material` | a field of an element of a list |
| `Player:Animator.inputs.Speed` | an entry of a map |
| `Player:Script.Speed` | a field that the entity's script class exposes |
| `Lamp*:Light.intensity` | the field, for every entity whose name matches |

Names need not be unique in a scene. A name that several entities share is refused, listing their ids, rather than the first being taken: changing the wrong entity without a word is worse than asking. `*` says that several are meant.

In a graph, the owner is a node, by title or id below those it is nested in (`Locomotion/Walk:speed`), a link (`Locomotion/Idle->Walk:duration`), `inputs` (`inputs:Speed`, an input's default) or `graph` (`graph:skeleton`).

Values are written plainly: `5`, `Spot`, `1, 2.5, -3`. An asset may be given by its path in the Assets folder, with its own name if the source holds several (`Models/Crate.glb:Lid`), by name if it is one of the engine's own (`Box`), or by id. An entity may be given by name or id.

## Changing a file

```
# lamp.txt
add Lamp "Living Room"
add Lamp:Light
set Lamp:Light.type Spot
set Lamp:Transform.translation 1, 2.5, -3
add Lamp:MeshInstance
set Lamp:MeshInstance.mesh Models/Lamp.glb
```

```bash
PikzelContent edit MyGame/Assets/Level.pkscene lamp.txt
```

- **All or nothing.** The file is saved once, after the last change. If any cannot be made, the message gives its line and the file is left as it was.
- **Nothing is lost.** Loading skips what it does not know, and saving would then drop it. A file with anything of the kind is not edited until that is put right.
- **Prefab instances keep their changes.** What an instance changes only outlasts the next change to its prefab if it is recorded as an override (see [Prefabs](Scene.md#prefabs)). The tool brings the instance up to date before changing it, and records the overrides after, as the editor does.
- **No reference is left dangling.** Removing an entity that something else refers to is refused.

A file written by hand or by another program may differ in more than the change the first time it is saved, as numbers and the layout are written in the engine's own way and fields at their defaults are written out. After that, only the changes differ.

Only values can be changed in a graph. Adding nodes and links means laying them out too, which is what the graph editor is for.

Do not edit a file that is open in the editor with unsaved changes: whichever is saved last wins.

## Checking a project

`validate` reads a file as text as well as loading it, so that it can report what loading passes over: unknown components and fields, assets that the project does not have or that are of the wrong type, references to entities that are not in the file, script classes and fields that do not exist, and whatever the graph editor would mark. Given a project, it checks every scene, prefab and graph, reports the sources that failed to compile, and checks that the startup scene in `Project.json` exists.

```
Prefabs/Door.pkprefab: error: 'Door' (b54b2af050df91c3): 'Animator' refers to entity ca70000000000004, which is not in the file
28 files checked: errors found
```

It exits with 1 if it finds an error, as the other commands do if they cannot do what was asked, so a build machine can stop there.

## What it knows, and when

Which assets there are is known from compiling them, and what a script exposes from building it. Something added since is not found, and a warning says when either is out of date. `--build` brings both up to date first. If scripts have never been built, what they hold is not checked.

Results go to standard output and the log to standard error, so that another program can read the results: a line of JSON for each thing found, or an indented outline of a whole file.

As opening the project in the editor would, reading its assets creates a `.meta` file for any new source (see [the .meta file](AssetSystem.md#where-a-sources-id-lives-the-meta-file)).

## Pieces

| File | Responsibility |
|---|---|
| `Main.cpp` | The commands, and opening a project only as far as each needs. |
| `FieldPath.h` | Targets, and reading and setting a field through its `FieldDescription`. |
| `SceneContent.h`, `GraphContent.h` | Outlines, queries and changes, for scenes and prefabs, and for graphs. |
| `ContentLookup.h` | Finding assets and script classes by the names people give them. |
| `Validation.h` | Finding mistakes. |
| `Description.h` | What `describe` prints. |

`tests/Tools/SceneContentTests.cpp` and `ContentValidationTests.cpp` cover them, with a made-up project.
