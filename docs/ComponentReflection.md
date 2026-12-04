# Component Reflection

This document describes how the engine describes its component types to code that has to handle every component type without naming any of them, chiefly the scene serializer and the editor's properties panel. [Scene.md](Scene.md) describes the components themselves.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `FieldDescription`, `MakeField` | `Core/Reflection.h` | Describe one data member of a struct: its name, its type and how to reach it. |
| `ComponentRegistry`, `ComponentDescription` | `Scene/ComponentRegistry.h` | The registered component types, each with its fields and functions that reach it in a `Scene`, and copy and assign its whole value. |
| `RegisterSceneComponents` | `Scene/SceneComponents.h` | Registers the scene's own components (`Name`, `Transform`, `Light`, `MeshInstance`). |

```cpp
Pikzel::ComponentRegistry registry;
Pikzel::RegisterSceneComponents(registry);
registry.Register<Gadget>("Gadget")
   .Field<&Gadget::IsArmed>("isArmed")
   .Field<&Gadget::Fuse>("fuse", {.min = 0.0f, .unit = "s"});

Pikzel::SaveScene(scene, registry, "Scenes/Level1.pkscene");
```

## The problem

Most code that touches a component knows its type: the renderer reads `MeshInstance` and `WorldTransform`, and nothing more general is wanted. A few kinds of code have to handle *every* component type: saving and loading scenes, showing an entity's components in the editor, adding a component from a menu, and later undo, prefab overrides, scripting and animating arbitrary properties. Written against concrete types, each of those has a list of every component somewhere, which must change whenever a component is added, and which can never include the components of a game built on the engine.

Reflection replaces those lists with data: each component type is described once, and the general code walks the descriptions.

## Two layers

**Fields** (`Core/Reflection.h`). A `FieldDescription` describes one data member: its name in saved data, a label for people, a `FieldType`, some optional `FieldSettings` (limits, units, a display hint, whether the editor drags it on a logarithmic scale, whether it is saved or editable) and a function that returns the field's address inside an object. Nothing about it is specific to components: the same descriptions could describe settings structs or asset metadata.

**Components** (`Scene/ComponentRegistry.h`). A `ComponentDescription` adds what the scene needs: the component's name, any former names it was saved under (`FormerName`, see [SceneSerialization.md](SceneSerialization.md#renaming-a-component)), whether it is a core component that every entity has, its fields, and functions that reach it through a `Scene` without naming its type (`has`, `tryGet`, `add`, `remove`). These are *type-erased*: `Register<T>` instantiates small lambdas for `T`, which become plain function pointers working on `void*`, so the code that calls them is not a template and does not know `T`.

## Describing fields by hand

C++23 cannot list a struct's members, so descriptions are written by hand, one line per field. Static reflection is coming in C++26 (and could generate these descriptions), but the compilers the engine targets do not support it yet. The alternatives were:

- **A macro around each member**, generating the description as the struct is declared. It saves repeating the member name, but hides the struct's real declaration inside macros, which is worse for readers and for tools.
- **EnTT's `entt::meta`.** It is capable, but its interface is EnTT's, so it would spread EnTT types beyond the scene, and it hides how reflection works, which this codebase is meant to show.
- **Compile-time descriptions** (a tuple of member pointers visited with generic lambdas). These are fast and type-safe, but only templates can use them. Tools want to keep a description, find a field by name ("Light.intensity") and walk whatever component is selected, all of which need data at run time.

So descriptions are a runtime table, built with a little compile-time help. `MakeField<&Light::Intensity>("intensity")` takes the member pointer as a template argument, works out the `FieldType` from the member's type, and instantiates the access function. A wrong type, or a member of a different struct, is a compile error rather than a bug found later. Each access through the table costs a switch and an indirect call, which is nothing next to parsing JSON or drawing a widget; code that needs a field quickly uses the member directly.

A chain of member pointers describes a field of a nested struct: `Field<&Camera::Settings, &CameraSettings::FieldOfView>("fieldOfView")` follows both, so the file stores `fieldOfView` directly under `Camera`. The chain is followed with a fold expression over the `.*` operator.

## A closed set of field types

`FieldType` lists the types fields can have: `Bool`, `Float`, `Uint32`, `String`, `Path`, `Guid`, `Id`, `Float3`, `OptionalFloat`, `Vector3`, `Quaternion`, `Enum`, `FloatMap`, `GuidMap`, `Vector3Map`, `QuaternionMap`, `List` and `JsonObject`. Every tool has a case for each, so the set is deliberately small, and grows when a component needs a new type, not in advance.

`FloatMap` (`std::map<std::string, float>`) is the one collection, added for an Animator's values for its graph's inputs, whose names come from whichever graph it plays. It is saved as a JSON object, and `std::map` keeps the names sorted, so the same values always give the same file. The generic widgets edit the numbers it holds but add and remove none, since which names make sense is known only to something outside the field (the graph); the editor's Animator section draws its own rows. A general list type, of structs or of any field type, would be more flexible, and would touch every tool far more deeply; one specific type covers the need that exists. `GuidMap` (`std::map<std::string, Guid>`) is its twin, added for an Animator's clips for its graph's clip inputs, and saved the same way, each id as a `Guid` field writes one. With `FieldHint::Asset`, the generic widgets show each as an asset. A single map to a variant would have served both, at the cost of every tool unpacking the variant; two plain maps keep each tool's case as simple as the one before. (Bool graph inputs needed neither: they are held as 1 or 0 in the `FloatMap`.) `Vector3Map` and `QuaternionMap` followed for Vector3 and Quaternion graph inputs, saved as objects of the values a `Vector3` or `Quaternion` field writes. They are made with `MakeVector3MapField` and `MakeQuaternionMapField`, since a map of `rtm::vector4f` and one of `rtm::quatf` can be the same C++ type (both are `__m128` with SSE), so the field type cannot be worked out from the member.

`List` is the general list type the maps put off, added when a node needed a varying number of inputs, each with values of its own: a blend space's samples, each a position. It is a `std::vector` of a struct whose fields are described in turn (`MakeListField<&Node::Samples>("samples", {MakeField<&Sample::X>("x")})`), held in the description as `elementFields`, with functions that size, resize, erase and reach into the vector without naming its element type, as the enum functions read an enum without naming it. Elements are always structs, even of one field, so that one type covers lists of anything, and an element can gain a field later without changing how the list is saved. It is saved as a JSON array of objects, each holding its element's fields as any struct's are; an element's field that is absent keeps its default, and keys it does not know are ignored rather than reported, since a list has no owner to report them on. The generic widgets draw a row per field of each element, and, as for the maps, add and remove none: in a node graph, removing an element must move links too (see [NodeGraph.md](NodeGraph.md#pin-lists)), so the length is changed by whoever owns the list.

Two cases need more than the C++ type:

- **RTM vectors and quaternions.** With SIMD enabled, `rtm::vector4f` and `rtm::quatf` can both be `__m128`, so the type cannot tell a position from a rotation. Those members are described with `Vector3Field` or `QuaternionField`, which say what they hold, and `Field` refuses them.
- **Enums.** An enum field lists its values' names (`FieldSettings::enumValues`), which are what scene files store and what the editor's combo box shows. The description reads and writes the enum as a 64-bit integer through two small functions, so enums of any underlying type are handled alike.

`FieldHint` adds what the type alone does not say: that a `Float3` is a color, a `Float` an angle in radians, a `Guid` an asset (`Asset`), an `Id` an entity (`Entity`), or a `String` a graph input (`GraphInput`) or a skeleton's joint (`Joint`). An `Asset` field may also name the type of asset it wants (`FieldSettings::assetType`, such as "skeleton" or "clip"), as a name rather than an `AssetType`, which Core does not know; tools then offer a combo box of the project's assets of that type, and refuse others dropped on it. A type says how a value is stored and saved; a hint says what it means. That is what keeps reflection in Core: it knows `Guid` and `Id`, plain values that Core owns, and nothing of assets or entities, so node graphs and everything else built on it depend on nothing above Core. The serializer looks only at the type; tools look at the hint, to show an asset's name or offer a choice of entities.

**Entity references are `Id`s with a hint, not a field type of their own.** A component that refers to another entity holds the target's `Id`, in an `Id` field (or an `IdMap`) with `FieldHint::Entity`. An `Entity` field type, holding a handle that the serializer translated to an `Id` and back, was the alternative. It would put a Scene type into Core, which reflection must not depend on, and a handle goes stale whenever its entity is recreated, which undo, redo and play mode do far more often than loading does; each would need the loader's fix-up pass too. An `Id` survives all of them unchanged, so the serializer has nothing to translate. What does need the hint is code that must find every reference whatever the component: checking a loaded scene for references to entities that are not there, and pointing copies' references at the copies. `ForEachEntityReference` (`Scene/EntityReferences.h`) walks a component's fields for it, into the elements of `List`s, and calls the description's `visitEntityReferences`, if it has one, for references the fields cannot describe, such as those inside a `Script`'s `JsonObject` of field values. See [Scene.md](Scene.md#entity-references).

## The registry is an object, not a global

`ComponentRegistry` is an ordinary object that the program creates, fills and passes to whatever needs it: the editor owns one, and the serializer takes one as a parameter. A global registry, filled by static initialisers in each component's file, is a common alternative, and saves passing it around. But it is global mutable state, depends on static initialisation order, and silently loses registrations when the linker discards an object file that nothing else references (a real risk with static libraries). An explicit registry makes it plain what a program can save and edit, and lets a test build one with exactly the components it wants.

Registration happens at startup. Afterwards the registry is only read, which is safe from any number of threads.

## Who uses it

**The serializer** writes each registered component an entity has, field by field, with one case per `FieldType` (in `Core/FieldSerialization.cpp`, shared with other formats that save described structs), and reads components back by looking up their names. Field order is registration order, so the format is unchanged from the hand-written code it replaced: existing scene files load and save byte for byte the same. `isSaved = false` leaves runtime state out, `isRequired` makes loading fail when a field is absent, and an `OptionalFloat` that is not set is left out of the file, as is an empty `JsonObject`: a string holding a JSON object, written as a nested object rather than as text, for data whose shape only another system knows (a `Script` component's field values, see "Script fields" in [Scripting.md](Scripting.md#script-fields)). See [SceneSerialization.md](SceneSerialization.md).

**The properties panel** shows each registered component the selected entity has, with one widget per field chosen by its type and hint, and an Add Component menu listing the registered components the entity lacks. A field that is neither saved nor editable is a reading of runtime state, such as a joint's current length, so the panel shows it only while the scene plays: in edit mode it would only ever show its default. Generated sections are the default, not a rule: `Transform` (whose scale resets to 1, not 0) and `Light` (which shows only the fields that apply to its type of light, with units that follow the type) have hand-written sections, and `MeshInstance` adds a row showing whether its mesh is loaded. See [Editor.md](Editor.md).

**Entity snapshots** copy each registered component an entity has, as a whole value in a `std::any`, through the description's `copy` function, and put it back with `assign`, which adds the component if the entity lacks it. The editor's undo history is built on them, and they work for any registered component without knowing its type. Registered components must therefore be copyable, which `Register` checks. `InstantiateCopies` makes new entities from snapshots, for duplicating, and points the copies' entity references at each other through `ForEachEntityReference`. See [Scene.md](Scene.md#entity-snapshots) and [Editor.md](Editor.md#undo-and-redo).

**Scripting** generates typed C# wrappers for components from these descriptions, and reaches their fields with a few generic native functions, one get and set per kind of value, through the descriptions' access functions. The registry is the source for the scripting API as it is for scene files and the properties panel: `FieldSettings::isScriptVisible` (true by default) chooses which fields scripts see, and a field that is not `isEditable` gets a getter only. See [Scripting.md](Scripting.md#component-access).

## Not yet

- **Default values for resetting.** Resetting a field to its default needs a default-constructed instance of the component to read it from.
