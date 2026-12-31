# Scene Serialization

This document describes how scenes are saved to and loaded from files: the file format, how entities and their references survive the trip, how meshes are referred to, and how loading deals with files that are wrong. [Scene.md](Scene.md) describes the scene itself.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `SerializeScene`, `DeserializeScene` | `Scene/SceneSerializer.h` | Convert between a `Scene` and the text of a scene file. |
| `SaveScene`, `LoadScene` | `Scene/SceneSerializer.h` | The same, to and from files. |
| `ComponentRegistry` | `Scene/ComponentRegistry.h` | Which components are saved, and their fields (see [ComponentReflection.md](ComponentReflection.md)). |
| `AssetId` | `Asset/AssetId.h` | Which asset a component refers to, such as a `MeshInstance`'s mesh: a `Guid` (`Core/Guid.h`). Saved as 32 hex digits. |
| `Filesystem::WriteFile` | `Core/Filesystem.h` | Replaces a file without risking a half-written one. |

```cpp
Pikzel::ComponentRegistry registry;
Pikzel::RegisterSceneComponents(registry);

Pikzel::SaveScene(scene, registry, "Scenes/Level1.pkscene");
Pikzel::Scene loaded = Pikzel::LoadScene("Scenes/Level1.pkscene", registry);
```

## An engine-defined format, not a registry dump

EnTT can snapshot a registry: write out its entity identifiers and component storage, and restore them exactly. That was not used, for three reasons:

- **Handles are not identity.** A snapshot saves entity handles, which name storage slots. The engine's identity for an entity is its `Id` (see [Scene.md](Scene.md#ids-identity-that-survives-saving)), and handles are deliberately allowed to differ from run to run.
- **Derived and runtime data.** A snapshot saves every component it is given, including `WorldTransform` (derived from the transforms), `Hierarchy`'s sibling links (implied by the order of children), and any runtime state a component holds. A scene file should hold only what an author decided.
- **The file outlives the library.** The format is the engine's, so it can stay the same if the ECS underneath changes, and a person or a script can read it without knowing EnTT exists.

## The format

Scene files are JSON, with the extension `.pkscene`:

```json
{
   "format": "Pikzel Scene",
   "version": 1,
   "entities": [
      {
         "id": "0d9a4f2b6c1e8a35",
         "components": {
            "Name": {"value": "Robot"},
            "Transform": {"translation": [0.0, 1.0, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0]}
         }
      },
      {
         "id": "5c3e0f6a9b2d4e71",
         "parent": "0d9a4f2b6c1e8a35",
         "components": {
            "Name": {"value": "Body"},
            "Transform": {"translation": [0.0, 0.0, 0.0], "rotation": [0.0, 0.0, 0.0, 1.0], "scale": [1.0, 1.0, 1.0]},
            "MeshInstance": {"model": "../Models/Robot.glb", "meshIndex": 0}
         }
      }
   ]
}
```

(The engine also gives each component and field a line of its own; the components are compacted here to fit. An array of numbers, such as a position, is on one line in the file too: see `Core/JsonText.h`.)

**Why JSON.** A text format can be read, diffed and merged under version control, and in an emergency fixed by hand, which matters for files people keep their work in. JSON was chosen over YAML, the other common choice for engine scene files, for its far simpler specification (YAML has many ways to write the same thing, and some surprising implicit conversions) and its universal tooling. A binary format would load faster, and is what a shipping game should eventually load; it belongs in the asset compiler, which can convert scene files into a runtime form, not in the format people edit.

**Why nlohmann/json.** It is the most widely used C++ JSON library, and its value-based interface (`json["id"] = ...`, `json.find("parent")`) reads naturally. It is slow to compile, so only the serializers' `.cpp` files include it: nothing in a public engine header exposes it. The JSON for each `FieldType` is shared with other file formats, such as node graphs, in `Core/FieldSerialization.h`, a header internal to the engine library (nlohmann/json is a private dependency, so programs linking the engine cannot include it). The serializers use a `basic_json` configured with `float` numbers and insertion-ordered objects. Keys then come out in a sensible order (`id`, `parent`, `components`) rather than alphabetically, and floats are printed in their shortest exact form: `0.1f` is written `0.1`, where the default `double` would give `0.10000000149011612`.

**A flat list of entities.** Each entity names its parent by `Id`, rather than being nested inside its parent. Moving an entity to a new parent then changes one line, rather than re-indenting a whole subtree, so diffs show what actually changed. Components refer to other entities by the same `Id`s (a camera's target, say; see [Entity references](#entity-references)), which nesting would not help with.

**Components by type name.** Everything an entity has, other than its identity and its place in the hierarchy, is a component, saved under its registered name (its C++ type name) with its fields under their described names, in camelCase. The names are given explicitly when a component is registered, rather than taken from the C++ members, so a member can be renamed without changing the file format.

**Ids as strings.** `Id`s are written as 16 hexadecimal digits, not JSON numbers. JSON puts no limit on numbers, but many readers (JavaScript, and so most web tooling) hold every number as a `double`, which represents integers exactly only up to 2^53. A random 64-bit `Id` read by such a tool would quietly become a different `Id`.

**Only finite numbers.** JSON has no infinity or NaN, which nlohmann would write as `null`, and a file with a `null` for a number does not load. The editor's number fields refuse such a value where it is typed, but a script or a calculation in code can still leave one in a component. A save never fails over one, and never writes a file that cannot be read back: an infinity is written as the largest `float` of its sign, NaN as 0, and a quaternion that is not a rotation as no rotation, with a warning naming the entity, component and field. Failing the save would lose everything else in the scene over one bad number, and leaving the field out would lose a vector's good numbers with the bad one. A script's `double` too large for a `float` is written as the largest `float` too, as scene files hold `float`s. Node graphs, project settings, materials and `.meta` files are saved by the same rule (`Core/JsonNumbers.h`), except that a material leaves a field out, to read back as its default, if the number in its place would be outside the field's range.

**Paths relative to the scene.** Path fields (none of the engine's own components has one now, but a game's may) are written relative to the scene file's directory, with forward slashes on every platform, so a project's scenes and models can be moved or checked out elsewhere together. A path that cannot be made relative (another drive, on Windows) is written as it is. Paths go through UTF-8 explicitly (`generic_u8string`), because `path::string()` uses the system's narrow encoding, which on Windows is often not UTF-8.

**Versioning.** `version` is incremented only for changes that older loaders would get wrong. Adding a component type or an optional field needs no new version, because loaders skip what they do not know (below). A loader rejects files newer than it understands, with a message saying so.

## What is saved

| Data | Saved as |
|---|---|
| `Id` | `id` |
| `Hierarchy` | `parent` (the parent's `Id`), and the order of siblings, roots included, in the file. Sibling links are not saved: they are rebuilt. |
| `Name` | `Name` component, if the entity has one |
| `Transform` | `Transform` component, always |
| `WorldTransform` | Not saved. Derived, and recomputed after loading. |
| `Light` | `Light` component. `range` is left out when the light has none. |
| `MeshInstance` | `MeshInstance` component: the mesh's asset id, and any material overrides, by submesh. |
| `PrefabInstance`, `PrefabSource` | Components like any other: a prefab instance's prefab and overrides, on its root, and the prefab entity each of its entities was made from. The instance's entities are saved whole beside them (see [Scene.md](Scene.md#prefabs)). |

The serializer knows none of these types. It saves every component whose type is in the `ComponentRegistry` it is given, writing each field according to its `FieldType` (see [ComponentReflection.md](ComponentReflection.md)), so a subsystem or game makes its components saveable by registering them, without the serializer depending on it. Components of unregistered types are not saved. Fields are written in the order they were registered, and loading accepts them in any order. A field described with `isSaved = false`, runtime state, is never written, and one described with `isRequired`, such as a `MeshInstance`'s `mesh`, makes loading fail if it is absent.

### Order, and identical saves

Entities are written depth first: every parent before its children, and siblings, roots included, in the order the scene has them in (see [Scene.md](Scene.md#the-transform-hierarchy)). That order is part of the scene, not the ECS's storage order, which depends on the history of creation and destruction and which loading does not reproduce. So the file depends only on the scene's contents, and version control shows only real changes. A test checks that save, load, save gives identical text.

The order needs no field of its own: it is the order of the file. Roots used to be written sorted by `Id`, before they had an order, and such a file loads with its roots in that order and saves unchanged. What sorting gave was easier merging, since roots added on two branches usually landed in different parts of the file. Now both go at the end, unless they were placed elsewhere, and version control may ask which comes first; keeping both, in either order, is always right.

One detail makes identical saves true for rotations: loading normalises quaternions (a hand-typed one may not be unit length), but leaves alone those that are already unit length, as everything the engine writes is. Normalising them again could change the last bit, and the next save would differ from the file it came from.

## Loading

`DeserializeScene` takes three passes over the entities:

1. **Create** every entity as a root, with its saved `Id` (`Scene::CreateEntityWithId`).
2. **Parent** them, in file order, translating each `parent` `Id` into a handle with `FindEntity`. Each entity is appended to the roots as it is created, and to its parent's children as its parent is set, so taking them in file order recreates the saved order.
3. **Read components.**
4. **Check entity references**, now that every entity exists (see [Entity references](#entity-references)).

The engine always writes parents first, so a single pass would do for its own files. The separate passes let a hand-edited or merged file list a child before its parent, or a component refer to an entity later in the file.

Finally, world transforms are computed, so the scene is ready to use.

### Files that are wrong

A scene file is data from outside the program: it may have been edited by hand, merged badly, or written by another version of the engine. Loading must not trust it.

- **Structural errors are rejected** with a `std::runtime_error` saying what and where, such as `entity 3 (id 5c3e0f6a9b2d4e71): 'Transform.scale' must be an array of 3 numbers`. These are: invalid JSON (nlohmann reports the line and column), the wrong `format`, a newer `version`, a missing, malformed, zero or duplicated `Id`, a `parent` that is not in the file or that would make a cycle, and a field with a value of the wrong type or out of range (non-finite numbers, a zero quaternion, an unknown light type).
- **References to entities that are not in the file are kept**, with a warning in the log (see [Entity references](#entity-references)).
- **Unknown components and fields are skipped**, with a warning in the log. A file written by a newer engine, with components this one does not have, then still opens with everything this version understands.
- **Fields that are absent keep their defaults**, so a hand-written file need only give what differs: `"Transform": {"translation": [0, 2, 0]}` is enough.

Some of these, such as cycles and duplicate Ids, are assertions in `Scene`, because in code they are programmer errors. In a file they are data errors, so the loader checks for them first and reports them, rather than letting the scene assert.

The scene is built in a local variable and returned only when everything has succeeded. A failed load leaves nothing half-loaded behind, and the editor's current scene untouched.

`PikzelContent validate` reports what is wrong in any of these ways, skipped or not, for a whole project (see [ContentTool.md](ContentTool.md)).

### Saving safely

`SaveScene` writes through `Filesystem::WriteFile`, which writes to a temporary file next to the destination and then renames it over the original. A rename within a directory replaces the file in one step, so a crash or full disk part way through a save leaves the previous version intact rather than a truncated file.

## Entity references

A component that refers to another entity (a camera's target, a joint's connected body, a script's `Entity` field) holds the target's `Id`, not an `Entity` handle (see [Scene.md](Scene.md#entity-references) for why), so saving writes it as any `Id` is written, and loading reads it back unchanged:

```json
"ThirdPersonCamera": {"target": "5c3e0f6a9b2d4e71"}
```

There is no translation to do, because loading recreates every entity with its saved `Id`. A reference is to an entity in the same file; there is no syntax for one in another scene or asset.

**A target that is not there.** A reference can name an entity that is not in the scene: the target was deleted (undo could bring it back, so deleting does not clear references to it), or a file was merged by hand. Saving writes such a reference as it is, rather than dropping it or failing: the scene holds it, and saving should not change what it holds. After reading the components, the loader looks for references whose target is not in the file (`FindUnresolvedEntityReferences`), and logs a warning for each, naming the entity, the component and the missing `Id`. The reference is kept, as a missing asset's id is. Dropping it would lose the link for good at the next save, while kept, it can still be mended; code that follows it meanwhile finds no entity, as it would for an empty reference. It is not an error, since the rest of the scene is still good.

## Asset references

A scene refers to meshes, and will refer to other assets, by `AssetId` (see [AssetSystem.md](AssetSystem.md)). An id is written as 32 hex digits, and a null one as an empty string:

```json
"MeshInstance": {"mesh": "db697987ed86968e585149b290bb22c4"}
```

Loading a scene only reads the ids. It does not check that the assets exist, or load them: that is the job of whoever uses the scene, such as the renderer, which loads what it draws and reports an asset it cannot find, once, while drawing everything else. So a scene opens even when some of its assets are missing, and a headless program can load and save scenes without an asset manager, keeping every reference as it was.

The ids a scene's components hold are what make up its dependencies when the scene is compiled as an asset: every field marked `FieldHint::Asset` is one (see `Scene/AssetReferences.h`, and [Scenes](AssetSystem.md#scenes) in AssetSystem.md).

The file holds only the id, not the source's path as a hint for people reading it. A hint would go stale whenever a source moved, which is exactly when the id keeps working; the editor shows each asset's name, from the project's asset database, instead.

### Renaming a component

A component's name is part of the file format, so renaming one would orphan every scene saved before. The registration keeps the old name instead:

```cpp
registry.Register<SkyLight>("SkyLight")
   .FormerName("Environment")
   .Field<&SkyLight::Panorama>("panorama", {.hint = FieldHint::Asset});
```

`ComponentRegistry::Find` accepts a former name as well as the current one, so the loader reads an `"Environment"` key into a `SkyLight` with no code of its own for the rename. Saving always writes the current name, so a scene moves to the new name the next time it is saved. Because the lookup is shared, anything else that finds components by a name read from outside the program, such as a script assembly's component table, follows the rename too. A former name stays reserved: registering another component under it would make old files mean something else, so `Register` refuses it.

This needs no new `version`: older engines skip the new name as an unknown component, as they would any component added since. A renamed *field* needs a new version instead (see below).

### Renaming a field, or changing what it means

`MigrateScene` (`Scene/SceneMigration.h`) changes the text of an older file into today's before any component is read. It works on the JSON, so the component's code knows only its current fields. Scene files, prefabs, the editor and the content tool all go through it, and a file is written in the new form the next time it is saved.

Version 3 is the first to need it. A `Ragdoll` had two switches, `isSimulated` and `isPowered`, and now has one `mode`; `fallDeviation` became `knockdownDistance` and `fallToneTime` became `fadeTime`. `fallStrength` became `knockdownStrength`, for a character that is knocked down, and is also the `strength` of one that was saved falling. The fields a prefab instance overrides are listed by name, so those names are changed too. Two old settings have no exact equivalent, and loading logs a warning naming the entity: both switches on, and a `fallStrength` that a script used for its own falls, since such a script now sets `Strength` itself.

The version goes up so that an older engine refuses the file with a clear message, rather than skipping fields it does not know and losing settings.

### Version 1 scenes

Before the asset system, a `MeshInstance` recorded a model file path and a mesh index. A version 1 file still loads, but its `MeshInstance`s are skipped, with one warning saying how many: turning a path and index into an id would need the project's asset database while loading, which the loader deliberately does not depend on, and few version 1 scenes exist. Entities, names, transforms and lights load as before.

## Not yet

- **Stable identities for nodes inside imported models** (see [Scene.md](Scene.md#instantiating-models)), which prefabs have for their own entities but models do not.
- **Scene settings**, such as exposure, which belongs to the editor for now and is not saved. (The environment is a component, so it is saved like any other.)
- **A binary runtime format**, produced by the asset compiler, for fast loading in shipped games. Scenes are compiled as assets already, but the compiled form is the file's text (see [Scenes](AssetSystem.md#scenes) in AssetSystem.md).
