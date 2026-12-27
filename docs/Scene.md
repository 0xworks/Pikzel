# Scenes and Entities

This document describes the scene layer: how entities and components are stored, how the transform hierarchy works, and how an imported model becomes entities. [EcsStorage.md](EcsStorage.md) explains why the storage underneath is EnTT's sparse sets rather than an archetype ECS, and [SceneSerialization.md](SceneSerialization.md) how scenes are saved and loaded.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Scene` | `Scene/Scene.h` | Owns entities and their components; maintains the transform hierarchy; computes world transforms. |
| `Entity` | `Scene/Entity.h` | A handle to an entity: a small value, validated by the scene. |
| `Id` | `Core/Id.h` | The entity's stable identity, a core component. In Core so that code below the scene, such as reflection, can refer to entities. |
| `Name` | `Scene/Components/Identity.h` | An optional human-readable name. |
| `Transform`, `WorldTransform`, `Hierarchy` | `Scene/Components/Transform.h` | Placement in the scene and the transform hierarchy (core). |
| `MeshInstance` | `Scene/Components/MeshInstance.h` | A mesh asset, by id, drawn at the entity's world transform, with optional materials to draw its submeshes with instead of the mesh's own. |
| `Light` | `Scene/Components/Light.h` | A punctual light placed by the entity's world transform. |
| `Camera`, `FindPrimaryCamera` | `Scene/Components/Camera.h` | A viewpoint for the game, placed by the entity's world transform; the primary camera is the one a scene starts with. |
| `World` | `Scene/World.h` | A running scene: the scene, its runtime systems (animation, cameras, input), and the order they run in each frame (see [The world](#the-world-running-a-scene)). |
| `CameraSystem` | `Scene/CameraSystem.h` | Which camera the game is seen from: a stack of cameras pushed at runtime, over the primary camera. |
| `SkeletonPose`, `Animator` | `Scene/Components/SkeletonPose.h`, `Animator.h` | A skeleton and its current pose, and the clip played on it (see [Animation.md](Animation.md#in-the-scene)). |
| `Socket` | `Scene/Components/Socket.h` | Attaches an entity to a joint of the skeleton on its parent (see [Animation.md](Animation.md#sockets)). |
| `InstantiateModel` | `Scene/ModelInstantiation.h` | Creates entities for a `ModelAsset`'s node hierarchy. |
| `EntitySnapshot`, `CaptureEntity`, `RestoreEntities`, `InstantiateCopies` | `Scene/EntitySnapshot.h` | Copies of an entity's state that can be put back later, for editor undo, or made into new entities, for duplicating. |
| `ForEachEntityReference`, `FindUnresolvedEntityReferences`, `RemapEntityReferences` | `Scene/EntityReferences.h` | References from components to other entities: finding them, finding those whose target is missing, and pointing them at copies (see [Entity references](#entity-references)). |
| `SaveScene`, `LoadScene` | `Scene/SceneSerializer.h` | Saves scenes to, and loads them from, scene files (see [SceneSerialization.md](SceneSerialization.md)). |
| `PrefabInstance`, `PrefabSource` | `Scene/Components/Prefab.h` | Mark a prefab instance's root, with its overrides, and each entity made from a prefab (see [Prefabs](#prefabs)). |
| `InstantiatePrefab`, `UpdatePrefabInstance`, `FindPrefabOverrides`, `MakePrefab`, `ApplyPrefabInstance` | `Scene/Prefab.h` | Creating prefab instances, finding what they changed, bringing them up to date, and making and applying prefabs. |

## Scene: the boundary around EnTT

An ECS separates identity (the entity), data (components) and behaviour (code that queries for entities with particular components). `Scene` is the engine's whole interface to that model. Underneath it is an `entt::registry`, but the registry is a private member and nothing in Scene's interface uses an EnTT type. Callers work with `Entity` handles and their own component structs:

```cpp
Pikzel::Scene scene;
const Pikzel::Entity crate = scene.CreateEntity("Crate");
scene.Get<Pikzel::Transform>(crate).Translation = rtm::vector_set(0.0f, 1.0f, 0.0f);
scene.Add<Health>(crate, 100);

scene.Each<const Health, Pikzel::Transform>([](Pikzel::Entity entity, const Health& health, Pikzel::Transform& transform) {
   // ...
});
```

Keeping EnTT behind this boundary is what lets the storage be changed later (see the decision in EcsStorage.md) and keeps the ECS library out of every subsystem's headers. The boundary is deliberately thin, though: `Add`, `Get`, `Each` and the rest are one-line forwards to the registry, with assertions added. A thicker layer, such as type-erased component access or a custom query language, would add code to read without adding capability.

### Queries declare what they read and write

`Each<Components...>` passes components listed as `const` by const reference and the rest by mutable reference. On a `const Scene`, every listed component must be `const`. This makes the template argument list an exact statement of what a loop reads and what it writes. For now that is documentation and type safety: the job system (see [JobSystem.md](JobSystem.md)) does not schedule loops by it, since `World`'s steps run one after another. It is, though, the information a scheduler would need to decide which loops can run at the same time, with no separate dependency declaration.

### Rules that keep it simple

- **Structure changes on one thread.** A Scene is not internally synchronised. Jobs may work over it in parallel, as animation does when it poses characters (see [Animation.md](Animation.md#threading)), as long as they make no structural changes, each writes only the components of the entities it was given, and nothing writes what they read while they run (see [Rules for jobs](JobSystem.md#rules-for-jobs)).
- **No structural changes during iteration.** Adding or removing components of a type being iterated, or creating or destroying entities, inside `Each` is not allowed. Deferred changes (command buffers) will lift this when they are needed.
- **References are short-lived.** A reference returned by `Get` stays valid until a component of the same type is added to or removed from any entity, since that can reallocate the type's storage. Store `Entity` handles, not component pointers.

## Entity handles

`Entity` wraps a 32-bit identifier made of a 20-bit index (a slot in the scene's storage) and a 12-bit version (how many times that slot has been reused). When an entity is destroyed, its slot's version is incremented, so `Scene::IsValid` can tell that an old handle no longer refers to a live entity, even after the slot holds a new one. Every Scene function asserts that the handles it is given are valid, which turns use-after-destroy into an immediate failure in debug builds rather than silently reading another entity's data.

A handle only lasts for one run of the program. Which slot an entity gets depends on the order entities were created and destroyed, so a saved and reloaded entity lands in a different slot. Anything that must survive saving uses the entity's `Id` instead (see below).

A handle is plain data: it does not know its scene and keeps nothing alive. That makes it safe to store inside components (the hierarchy does), to put in containers (`std::hash` is specialised), and later to hand to managed scripting code. The alternative, a handle that carries a `Scene*` and offers `entity.Get<T>()`, reads more fluently but doubles the handle's size, can dangle if the scene is destroyed, and is awkward to store in a component.

`Entity.h` does not include EnTT. Only `Scene` converts identifiers to and from EnTT's type, and `Scene.h` checks at compile time that the null value and integer type agree.

## Components

Components are plain data: no behaviour, no pointers to other components, and references to other entities only as `Entity` handles. Code that acts on them lives in `Scene` and, as the engine grows, in systems that query the scene for the components they need.

The engine's components live in `Scene/Components/`, a few closely related types per header, rather than in one header for all of them. A file that uses lights then includes `Light.h` and does not pay to compile, or get rebuilt for changes to, every other component. That matters more as components are added by other subsystems (physics, animation, AI), each of which should be able to define its components next to its own code without one shared header depending on all of them. `Scene.h` includes only the headers for the core components, which every entity has.

## Core components

Every entity has four components, which cannot be removed (enforced with `static_assert`):

- **`Id`**: the entity's stable identity, described below.
- **`Transform`**: translation, rotation and scale relative to the parent. Kept separate, rather than as a matrix, because animation, physics and gizmos each change one part at a time.
- **`WorldTransform`**: the local-to-world matrix, derived from the transforms along the path to the root.
- **`Hierarchy`**: the entity's place in the transform hierarchy.

Making these universal means every entity can be identified, placed and parented without checking first. The cost is a few dozen bytes for entities that never need a position, which is small next to the simplicity it buys.

`Name` is deliberately not on the list. Nothing in the engine depends on names: they exist for people, in the editor and in debugging output. Making them universal would cost every entity a `std::string` (32 bytes with MSVC, plus a heap allocation for long names), including the many runtime entities, such as projectiles, that nobody will ever look at by name. `CreateEntity(name, parent)` adds one; `CreateEntity(parent)` does not; and the editor can fall back to showing the handle or `Id` for unnamed entities.

## Ids: identity that survives saving

Saved scenes, editor undo history, prefab overrides and scripts all need to refer to entities in a way that outlasts one run, which `Entity` handles cannot do. Each entity's `Id` component holds a random 64-bit number for this. Lookups are needed in both directions:

- **Entity to Id**, when saving or displaying: `scene.Get<const Id>(entity)`. This is ordinary component access.
- **Id to entity**, when loading or resolving a saved reference: `scene.FindEntity(id)`. A component alone cannot answer this without searching every entity, so `Scene` also keeps an `std::unordered_map` from `Id` to `Entity`.

Because the map must agree with the components, only `Scene` assigns Ids. It generates one in `CreateEntity`, and removes it from the map in `DestroyEntity`. `Id` is handed out only as const, like `Hierarchy`. Loading recreates entities with their saved Ids through `CreateEntityWithId`, which asserts that the Id is unused.

Ids are random rather than counted up from 1 because random Ids need no coordination. Two scenes, or two people, can create entities independently and later merge them without renumbering anything, which also keeps saved files stable under version control. With 64 bits, a collision only becomes likely at around four billion entities, and `GenerateId` checks the map and retries anyway. Zero is never assigned, so a zero `Id` can mean "none" in saved data. 128-bit GUIDs would remove even the theoretical risk, at twice the size, which nothing here needs.

Each `Scene` has its own generator (`std::mt19937_64`), seeded from `std::random_device`, so there is no global random state. `Scene(idSeed)` seeds it explicitly, so tests get the same Ids on every run.

Saved scenes use Ids this way (see [SceneSerialization.md](SceneSerialization.md)):

- Each entity is written with its `Id`, its components, and its parent's `Id`. Siblings, roots included, are written in order, and the sibling links themselves are not saved: loading rebuilds them by creating entities and setting parents in file order.
- Loading takes separate passes, because a reference may point at an entity later in the file: first create every entity with its saved `Id`, then set parents and fill in components, translating saved Ids back into handles with `FindEntity`.

Copies of entities get new Ids, with a table from old Id to new to rewrite references within the copied set (see below).

## Entity references

Components often refer to other entities: a third-person camera to its target, a joint to the body it connects to, an Animator to the entities its graph follows, a script's `Entity` field to whatever it was given. A component holds such a reference as the target's `Id`, in a field with `FieldHint::Entity` (an `Id`, or an `IdMap` of them; see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)), and code that follows it looks the target up with `FindEntity`, treating an `Id` it cannot find as no entity.

**Why an `Id`, not an `Entity`.** Storing the handle, and translating it to and from an `Id` only when saving and loading, is the obvious alternative, and saves a hash lookup each time a reference is followed. But a handle is only good for one life of its entity, and entities are recreated far more often than scenes are loaded: undoing a deletion, redoing a creation and stopping play mode all recreate entities from snapshots, with their `Id`s but perhaps in other slots. Each of those would need the same fix-up pass as loading, over every reference in the scene, or leave references pointing at the wrong entity or none. An `Id` is the same through all of them, so nothing needs fixing: saving writes it, loading reads it back, and a deleted target that undo brings back is found again by every reference to it. A system that follows many references every frame can cache the handles it looked up, as long as it checks them with `IsValid`. A reference to a deleted entity is simply unresolved until the entity returns, or forever; the editor's properties panel shows it as missing.

**What still needs doing** is in `Scene/EntityReferences.h`, built on reflection so that it works for every registered component:

- `ForEachEntityReference` visits the references a component holds: its `FieldHint::Entity` fields, those inside the elements of `List` fields, and any that its description's `visitEntityReferences` finds where fields cannot describe them. The one such component is `Script`, whose field values are a single JSON object to reflection (see "Script fields" in [Scripting.md](Scripting.md#script-fields)); its visitor reads the entries holding entities and rewrites the text only when an `Id` changes.
- `FindUnresolvedEntityReferences` lists references whose target is not in the scene. The loader reports each one (see [SceneSerialization.md](SceneSerialization.md#entity-references)).
- `RemapEntityReferences` points an entity's references at other entities, through a table of old `Id` to new.

**Copies.** `InstantiateCopies` (in `EntitySnapshot.h`) creates new entities from snapshots, each with a fresh `Id`, as duplicating, pasting and prefabs need. Once every copy exists it rewrites the copies' references with a table from each original's `Id` to its copy's. A reference to an entity in the copied set then points at that entity's copy, so a duplicated pair of jointed bodies is joined to itself rather than to the originals; a reference to anything else is left pointing where it did, so a duplicated enemy chases the same player. That is the rule other engines follow for duplicating and for prefab instances, and the only one that is right for both kinds of reference without knowing what they mean. Copies pasted into another scene keep their outside references as they were, which may then be unresolved there (see [Editor.md](Editor.md#copy-and-paste)). The editor's Duplicate (Ctrl+D) is `CaptureSubtree` followed by `InstantiateCopies`, recorded as the snapshots of the copies, so redoing it recreates them with the same `Id`s and the references between them still hold.

## The transform hierarchy

### Storage: links inside the components

Each entity's `Hierarchy` holds four handles: `Parent`, `FirstChild`, `PrevSibling` and `NextSibling`. A parent's children are a doubly linked list threaded through the children's own components:

```
Parent      FirstChild ──► A ◄──► B ◄──► C
                           │      │      │
                           └──────┴──────┴──► Parent
```

The obvious alternative is a `std::vector<Entity>` of children on each parent. The linked form was chosen because every `Hierarchy` is the same small size with no heap allocation, and attaching, detaching or reordering a child updates a fixed number of links rather than searching and shifting a vector. The cost is that walking children means following links, and finding the last child (to append) walks the list. A `LastChild` link would make appending constant time, but entities rarely have enough children for that to matter.

Roots are linked to each other in the same way, with `Scene` holding the first and the last (`ForEachRoot`). The last one is worth a link where a parent's last child is not: a scene can have thousands of roots, and loading creates every entity as a root before giving it its parent.

**Order.** So every entity has a place among its siblings, which the scene file keeps (see [SceneSerialization.md](SceneSerialization.md#order-and-identical-saves)) and the user can change. A new or reparented entity goes last (`CreateEntity`, `SetParent`); `PlaceChild(child, parent, previousSibling)` puts one just after a given sibling. The order means nothing to the engine: it is for people, to keep a long hierarchy readable, and for tools that need some order that does not change by itself. The alternative was a number on each entity to sort siblings by. Links were there already for children, cannot disagree (two siblings with the same number), and moving one entity never renumbers the others.

### Keeping the links consistent

The links must agree on both sides: if A's `NextSibling` is B, B's `PrevSibling` must be A. To make that a property of the code rather than of every caller's care, only `Scene` changes them. Non-const `Get<Hierarchy>`, `TryGet<Hierarchy>` and `Each<Hierarchy>` are compile errors (as they are for `Id`); callers read `const Hierarchy` and change the structure through `CreateEntity(name, parent)`, `SetParent`, `PlaceChild` and `DestroyEntity`.

`SetParent` keeps the entity's local `Transform`, so the entity moves in the world when it changes to a differently placed parent. Keeping the world position instead, as the editor does when an entity is dragged in the hierarchy panel, is `RelativeTransform(world, newParentWorld, ...)` on top (see below). Moving an entity into its own subtree would create a cycle, and is caught by an assertion.

`DestroyEntity` destroys the whole subtree. It first unlinks the entity from its siblings and parent, then collects the subtree with an explicit stack (so deep hierarchies cannot overflow the call stack) and destroys it. Links inside the subtree need no repair, because nothing in it survives.

### World transforms

`UpdateWorldTransforms` recomputes every `WorldTransform` in one pass: depth-first from each root, with each stack entry carrying its parent's world transform, so an entity is always processed after its parent.

**Combining transforms without shear.** The obvious way to combine a child's transform with its parent's is to multiply their matrices, `world = local * parentWorld` with row vectors. It goes wrong when the parent has non-uniform scale and the child is rotated relative to it. The parent stretches everything below it along its own axes, which are not the child's, so the child's axes stop being perpendicular: a cube becomes a slanted box. That *shear* is a problem beyond looking odd. A `Transform` can only scale along its own axes, so no `Transform` has the sheared matrix. Nothing that works in world space (a gizmo, physics handing back a pose, keeping an entity in place as it is reparented) can then express its result as a local `Transform` without approximating, and approximations drift each time they are applied.

So `CombineTransforms` (in `Components/Transform.h`) combines the parts separately instead:

```
rotation    = local rotation, then parent rotation
scale       = local scale * parent scale, axis by axis
translation = parent rotation applied to (local translation * parent scale), plus parent translation
```

This is RTM's `vqv_mul`, used directly. Without non-uniform scale, or when the child is not rotated relative to it, it is the same as multiplying matrices. Otherwise the difference is where the parent's scale goes: it still spreads the children out (it scales their positions, along the parent's axes) and still sizes them, but along each child's own axes, so it never skews them. The world transform is always a `Transform` (perpendicular axes, as a matrix), and any world-space edit can be turned back into a local one exactly.

`RelativeTransform` is the inverse: the local `Transform` that, combined with a given parent, produces a given world transform. It undoes each line above in turn (divide the scale, un-rotate and divide the offset, un-rotate the rotation), with no matrix inverse involved. On an axis where the parent's scale is zero every child position lands in the same place, so the translation and scale on that axis cannot be recovered, and are taken from a fallback, normally the entity's current `Transform`.

Mirrors (negative scale) need care. With rotations and scales combined separately, a mirror on the parent would be applied along the child's axis rather than the parent's, which flips a mirrored copy the wrong way. `vqv_mul` therefore combines through a matrix whenever a scale is negative, then strips the scale off again. When the parent's scale has the same size on every axis, as a mirrored copy's normally does, that is exactly the matrix product. `RelativeTransform` recovers the rotation the same way in that case.

The trade-offs, and why this was chosen:

- **It is not the matrix product.** Unreal Engine combines transforms this way (`FTransform`); Unity and Godot multiply matrices and let the world transform shear. glTF defines a model by the matrix product, so a model with a rotated node under a non-uniformly scaled one appears here without the shear it has in viewers that multiply matrices. Such models are rare, and `ComputeWorldTransforms` for imported models uses the same rule, so a model looks the same before and after it is instantiated.
- **It is not associative.** Applying the parent's world scale along the child's axes means `(a * b) * c` and `a * (b * c)` can differ, so world transforms must be built from the root down. `UpdateWorldTransforms` and `ComputeWorldTransform` both do.
- **Storing shear instead** (a full affine matrix per entity) would let the editor keep sheared results, at the cost of a transform that animation, physics, the inspector and scene files could no longer treat as translation, rotation and scale.
- **Forbidding non-uniform scale on parents**, or ignoring parent scale altogether, avoids shear by taking away something authors expect to be able to do.

World transforms are not updated when a `Transform` changes. Recomputing everything in one place, once per frame, keeps changing a transform free and avoids dirty-flag bookkeeping, at the cost of touching entities that did not move. The work is also naturally parallel: separate roots' subtrees are independent, so the job system can split the pass by subtree. If static scenes make the full pass expensive, dirty flags or sorting entities so that parents precede children in storage (which turns the pass into a linear sweep) are the next steps, to be taken when profiling calls for them.

**Entities attached to joints.** An entity with a `Socket` is attached to a joint of the skeleton on its parent, and the joint's transform, which the animation system keeps in the `Socket`, goes between the entity and its parent, like one more level of the hierarchy: `world = Transform · joint · parent world`. Both `UpdateWorldTransforms` and `ComputeWorldTransform` include it, so the scene needs no knowledge of skeletons, and everything that places entities through the hierarchy handles attached entities without a special case. `ComputeParentWorldTransform(entity)` gives what an entity's `Transform` is relative to (its parent's world transform, through the joint if it is attached), for code that turns a world transform back into a `Transform`, such as the editor's gizmo (see [Animation.md](Animation.md#sockets)).

`ComputeWorldTransform(entity)` computes one entity's world transform on demand, by combining the `Transform`s of its chain of ancestors from the root down, and `ComputeWorldMatrix(entity)` gives it as a matrix. They do not depend on the last update, which is what code that changes transforms part way through a frame needs, such as the editor's gizmo. They cost one combination per ancestor, so they are for single entities, not a substitute for the pass.

`TransformFromMatrix` splits an affine matrix into translation, rotation and scale. The hierarchy never produces a matrix without an exact `Transform`, but imported or hand-made matrices can have shear: the function then keeps the X axis's direction, makes Y perpendicular to it (Gram-Schmidt), and takes Z from both, which gives the nearest rotation that keeps the X axis exact. Mirroring matrices get a negative X scale, and collapsed axes a scale of zero.

## Instantiating models

`InstantiateModel(scene, model, parent)` creates one entity for the model, named after it, under `parent`, and below it one entity per reachable node of the model, with the same hierarchy, order, names and local transforms. Every entity gets a fresh random `Id`. A saved reference to a node inside an imported model (a sword attached to a hand bone, say) will need an identity that survives re-importing the model, derived from the asset and the node rather than random; that belongs with the asset pipeline. Prefabs (see [Prefabs](#prefabs)) solve the same problem for their own entities by deriving `Id`s, but a model is not a prefab yet. Nodes with a mesh get a `MeshInstance` naming the mesh's asset id; nodes with a light get a `Light`, copied from the model's `LightData`. A skeleton's joints become no entities: the skeleton gets a `SkeletonPose` on the entity of the node it hangs from, the skinned meshes bound to it are moved below that entity if they are not already, an `Animator` on the model's root entity plays the skeleton's first clip if it has any, and nodes hanging from joints are attached to them with `Socket`s (see [Animation.md](Animation.md#in-the-scene)).

`MeshInstance` holds only an `AssetId`, not a reference to loaded or GPU data. Only the model's hierarchy is needed to instantiate it: its meshes need not be loaded, and are loaded by whoever draws the scene (see [SceneRenderer](SceneRenderer.md#assets-on-demand)). The scene stores the id as plain data, so it stays independent of the renderer and of the asset manager, and works headlessly: a scene can be built, saved, copied for undo and simulated with no GPU, and an instance created in any way (loading, pasting, undoing a deletion) needs no extra step before it can be drawn.

The traversal mirrors `ComputeWorldTransforms`: depth-first with an explicit stack, skipping nodes already visited to survive malformed files. Since the scene appends each child after its existing siblings, children are pushed in reverse so they come off the stack, and are created, in their original order. A test checks that the resulting world transforms match `ComputeWorldTransforms` for the same model.

## Entity snapshots

`CaptureEntity` copies an entity's state: its `Id`, its parent's `Id`, the `Id` of the sibling it comes after, and every component it has whose type is registered (see [ComponentReflection.md](ComponentReflection.md)), each as a whole value. `RestoreEntities` makes the scene match a set of snapshots again: it recreates each entity with the same `Id` if it no longer exists, moves it back to its place in the hierarchy, and gives it exactly the registered components the snapshot holds, adding, replacing and removing as needed. `CaptureSubtree` captures an entity and its descendants, with parents first and siblings in order. The editor's undo history is built on these (see [Editor.md](Editor.md#undo-and-redo)).

`CaptureScene` captures every entity, each root followed by its subtree, and `RestoreScene` makes the whole scene match such a capture: it restores every snapshot, then destroys every entity the capture does not mention. It works in place rather than rebuilding the scene, so entities that still exist keep their `Entity` handles; the editor's play mode uses it to put the scene back when play stops (see [Editor.md](Editor.md#play-mode)). Restoring before destroying is what makes both passes safe. Once every captured entity is back under its captured parent, none can be below an entity about to be destroyed; and an entity is only ever moved under a parent whose ancestors have all been restored already, which cannot make a cycle.

Snapshots refer to entities by `Id`, because a destroyed and recreated entity may get a different `Entity` handle. They live in the runtime rather than the editor because nothing in them is editor-specific: duplicating entities, copy and paste, and prefabs need the same thing, and the runtime can be tested headlessly.

**Restoring the order.** A snapshot records an entity's place as the sibling it comes after, not as a number, which would be wrong as soon as an entity before it was added or removed. Deleting an entity changes what the next one comes after, but the next one need not be captured: it stays where it is, and what was deleted goes back in front of it. `RestoreEntities` therefore restores entities under their parents first, and then puts each after its neighbour, starting from the front of each run of neighbours. That gives every entity its old place, provided the snapshots hold all those that were created, destroyed or moved. If a neighbour is gone for good, the entity stays where it is, or goes last if it had to be recreated.

A snapshot does not record unregistered components, which restoring leaves alone.

## Prefabs

A prefab is a reusable entity hierarchy saved as an asset: a door, an enemy, a lamp post. A scene holds *instances* of it, which can each change things (a different colour, a light removed, a child added), and which follow the prefab when it changes, keeping their own changes. The code is in `Scene/Prefab.h`, and is all headless: the editor (see [Editor.md](Editor.md#prefabs)) and `PikzelRun` only call it.

**A prefab is a scene with one root.** A `.pkprefab` file is written by the same serializer as a scene, in the same format, and compiles to a `PrefabAsset` that holds its text, as a scene asset does (see [AssetSystem.md](AssetSystem.md#prefabs)). It needs no format of its own, it is edited by opening it as a document of its own in the editor's prefab editor, and whatever a scene can hold, a prefab can. The single root is what an instance hangs from.

**Instances are stored flattened.** Each instance is saved in the scene as ordinary entities, every component written out, rather than as "prefab X plus these changes". Two components mark them:

| Component | On | Holds |
|---|---|---|
| `PrefabInstance` | the instance's root | the prefab's asset id, and the instance's overrides: fields changed, components removed, entities removed |
| `PrefabSource` | every entity made from the prefab, the root included | the `Id` of the prefab entity it was made from |

Storing instances whole is the main design decision. The alternative, storing only the differences and rebuilding instances on load (as Unity does), makes the scene file smaller and means an instance always matches its prefab, but a scene then cannot be loaded, drawn or played without every prefab it uses, and a prefab that is missing or broken loses the instances. Stored whole, a scene loads as it was saved even if a prefab is gone, every program that reads scenes (the runtime, the asset compiler, the undo history, copy and paste) needs nothing new, and following the prefab is an extra step that may fail without harm. The cost is that a scene must be brought up to date with its prefabs when loaded, which is cheap, and that the overrides must be worked out rather than recorded as edits are made.

**Overrides are found by comparison.** `FindPrefabOverrides` builds what the instance would be if it changed nothing (the prefab instantiated with the instance's `Id`s, its entity references pointed at the instance's entities, and its root placed where the instance's is) and compares the two, field by field, using each field's saved JSON form from component reflection (see [ComponentReflection.md](ComponentReflection.md)). A field that differs is an override; a component the instance has and the prefab entity lacks is overridden whole; a component or entity the prefab has and the instance lacks is recorded as removed. Comparing, rather than having every edit say what it changed, means overrides are right whatever made the change: the properties panel, a gizmo, a script while playing, undo, or a text editor. The root's `Transform` is always the instance's own, since placing an instance is the point of having one, and it is never an override.

Overrides are recorded against the version of the prefab the instance last followed, so the editor keeps that version (see [Editor.md](Editor.md#prefabs)) and records each instance's overrides before a scene is saved and before the instance follows a new version. `RecordPrefabOverrides` stores what `FindPrefabOverrides` found in the root's `PrefabInstance`.

**Updating an instance.** `UpdatePrefabInstance` makes the instance match the prefab except where it overrides it:

- overridden fields keep the instance's values, written back field by field through the reflection, and whole components the instance added stay;
- removed components and entities stay removed;
- entities the prefab gained are created, and entities whose prefab entity is gone are destroyed;
- entities added to the instance (those with no `PrefabSource`) and their descendants are left as they are, and an instance of another prefab inside one is left to its own prefab;
- siblings that came from the prefab are put in the prefab's order.

**The order of an instance's entities is the prefab's.** It cannot be changed in the instance, as which parent they have cannot, and the editor refuses to: to change it, reorder the prefab. Letting an instance override it would need a record of how its order differs that still makes sense after the prefab gains, loses and reorders entities itself, which is a lot of machinery for something that has no effect on the game. What an instance adds (entities, and instances of other prefabs) can be placed anywhere among its siblings. Each keeps following the entity it was placed after, wherever the prefab moves that one; if that one goes, it follows the one before. Applying an instance gives the prefab the instance's order, added entities included.

Entities are matched to the prefab's by their `PrefabSource`, not by name or position, so renaming and reordering in the prefab are followed. A new entity's `Id` is derived from the instance root's and the prefab entity's (`DeriveId`, a SplitMix64 mix of the two), so an entity made for the same prefab entity in the same instance always gets the same `Id`: references to it from elsewhere in the scene hold across an update that destroyed and remade it, and two programs updating the same scene agree. `UpdatePrefabInstances` updates every instance in a scene, given a way to find each prefab; an instance whose prefab cannot be found, or that cannot be updated, is reported and left as it was.

**Making and applying.** `MakePrefab` copies an entity and its descendants into a new one-root scene, with fresh `Id`s and the root at the origin, and `ConvertToPrefabInstance` then makes the original entities an instance of it, without changing anything else about them. `ApplyPrefabInstance` goes the other way: it returns the prefab as the instance now is, overrides and added entities included, and clears the instance's overrides. The prefab entities keep their `Id`s, so every other instance still matches its entities to them. `RevertPrefabOverride` and `RevertPrefabInstance` put one field, component or entity, or the whole instance, back as the prefab has it.

**Duplicates.** Duplicating an entity inside an instance would give two entities the same `PrefabSource`. The editor removes it from copies made inside the instance, making them added entities, and the update treats any second entity claiming a prefab entity as added too, so a file edited by hand cannot confuse it.

## The world: running a scene

A `Scene` is data. Something has to update it every frame: read the input, run gameplay, pose characters, move them by their root motion, simulate physics, and work out world transforms. Each step reads what the one before it wrote, so the order matters, and every program that runs a scene needs the same one. `World` (`Scene/World.h`) is where it is written down, once. It owns the scene and the runtime systems that update it, and `Update(input, deltaTime)` runs one frame:

1. **Clock.** The frame's length, capped at `MaxDeltaTime` (a tenth of a second) so that a long frame does not throw the scene far ahead; zero while paused. It is multiplied by the time scale, and the fixed steps due for gameplay are counted (see below).
2. **Input.** The frame of input becomes the current one, and the input actions are worked out from it (see [Input.md](Input.md)).
3. **Gameplay.** Each gameplay system's `Update`, taking the frame's fixed steps first if it wants them, before animation, so that what it sets shows in the same frame (see [Gameplay.md](Gameplay.md)).
4. **Animation.** Every skeleton is posed (`AnimationSystem::Update`), and the joints gameplay has overridden are set over the pose (`SkeletonPose::JointOverrides`; see [Scripting.md](Scripting.md#procedural-animation)).
5. **Root motion.** Characters are moved by their animation.
6. **Physics**, between two ragdoll steps. Before it, ragdolls are switched on and off and given the animated pose to follow (`RagdollSystem::UpdateBeforePhysics`). Then the physics world is given the collision meshes the scene's colliders use (`CollisionMeshSystem::Update`; see [Physics.md](Physics.md#collision-meshes)) and catches up with the scene, characters are moved as far as the world allows towards where steps 3 and 5 put them, and the simulation advances at its fixed step (see [Physics.md](Physics.md#the-physics-world)). After it, simulated ragdolls are written into their skeletons' poses and sockets follow them again (`RagdollSystem::UpdateAfterPhysics`; see [Animation.md](Animation.md#ragdolls)). Last, characters with a `FootPlacement` have their feet planted on the ground under them, cast for after the step (`FootPlacementSystem::Update`; see [IK.md](IK.md#foot-placement)). Then, previewing too, characters with `JiggleBones` have their tails, ears and the like swing after the body (`JiggleSystem::Update`; see [Animation.md](Animation.md#jiggle-bones)).
7. **Late gameplay.** Each gameplay system's `LateUpdate`, for code that follows where characters ended up this frame, such as a camera following one.
8. **Transforms.** `Scene::UpdateWorldTransforms`, for the renderer and the next frame's gameplay.

Which camera to draw from is not a step: the renderer asks the `CameraSystem` when it draws.

The world owns its gameplay systems but does not choose them: whoever makes the world adds them (`World::AddGameplaySystem`). The engine's own are added by `AddAiSystems` (see [AI.md](AI.md)) and `AddGameplaySystems`, which the editor calls and a game will too, so a scene plays the same in each.

Before `World`, the editor wrote this sequence out itself. A standalone player would have had to copy it, and the two copies would have drifted apart, so that a scene behaved differently in the editor than in the game. Now the editor, and later the player, each hand the world a frame of input and the time since the last frame, and render what it leaves.

**Starting a game.** Making the world is only part of starting a game: the components a scene may hold are registered, .NET is started and the game's scripts loaded, the world is given the project's input actions, collision layers and fixed update rate, the engine's gameplay systems are added and then the scripts', and a scene is loaded by id, its prefab instances brought up to date. `GameSession` (`Game/GameSession.h`) does all of that, so that every program that runs a game does it the same way: `PikzelRun`, headlessly, and `PikzelPlayer`, in a window (see [Player.md](Player.md)). It owns the registry, the script host and the world, in that order, so that each outlives what depends on it. It does not own the job pools or the asset manager, which a program shares with whatever else it runs, such as a renderer; nor does it find a project's files: it is given the project's settings and the path of the scripts' assembly, so that it works alike on a project being developed and on a packaged game. The editor does not use it. Its Play runs in place, in the world the scene is edited in, captured and restored around play, with scripts rebuilt and hot reloaded as they change, and it keeps going without .NET so that a project can still be edited.

**Simulating and previewing.** A world simulates by default, running every step. An editor editing a scene wants clips to play, so characters can be seen moving, without anything changing the scene behind undo's back: no gameplay, no root motion and no physics. `SetSimulating(false)` makes the world preview the scene that way. It is a mode of the world, rather than the editor calling the animation system itself, so the steps stay in one place.

**Runtime state** is what the world keeps outside the scene's entities: the camera stack, the physics simulation, the pause, and anything gameplay systems keep (`GameplaySystem::Reset` forgets it). It is not saved. Turning simulation off, or setting a new scene, clears it, so an editor that restores a played scene's entities gets back a world that matches them.

**Pausing and stepping.** Paused, the clock stops: animation holds, gameplay does not run, the simulation does not advance, nothing moves. Physics still catches up with the scene, so an entity dragged while paused takes its body with it. The scene is still posed and its transforms worked out each frame, so edits made while paused show. `Step()` advances a paused world by one frame of `StepDeltaTime` (1/60 s). Input keeps flowing while paused, so whatever is held when the world resumes is already known to be held, not pressed.

**Time scale.** `SetTimeScale` multiplies how far the clock advances: 0.1 is slow motion, 2 double speed. Every step that moves by the clock reads the same scaled delta, so gameplay, animation, physics, ragdolls and foot placement all slow down together; input does not, and gameplay is also given the unscaled frame (`GameplayContext::unscaledDeltaTime`). A scale of 0 stops time without pausing: gameplay still runs every frame, with nothing moving, so a game can freeze itself and resume. Gameplay sets the scale through its context, for the next frame. It is runtime state, back to 1 when play stops. See "Time scale" in `World.h`, and [Scripting.md](Scripting.md#time-scale) for the reasoning.

**Fixed steps.** Each frame the world counts how many steps of a fixed length are due, as physics does for its own (an accumulator of the scaled time, the remainder carried over), and tells gameplay (`GameplayContext::fixedStepCount`, `fixedDeltaTime`), for code that must not depend on the frame rate. It is a gameplay clock apart from physics': all of a frame's steps run in step 3, and physics keeps stepping at its own rate in step 6, so that a project's choice of gameplay rate (`fixedUpdateRate` in its settings) does not change how its bodies behave. At the default rate, physics' 60 a second, both take the same number of steps every frame. A frame takes at most `MaxFixedStepsPerFrame`, dropping the rest, so that a rate far above the frame rate slows the game down rather than stalling it. See "The fixed step" in `World.h`, and [Scripting.md](Scripting.md#fixed-steps) for why the steps do not run inside physics' loop.

**Input after a gap.** `ResumeInput()` tells the world that the next frame's input follows a gap in which the game did not see the input, such as the editor handing it back, or a game regaining the window's focus. That frame is taken as the starting point (`InputState::Resume`, `InputMap::Resume`): what is held is down but not pressed, and the cursor has not moved.

The steps run one after another on the calling thread. Animation is the first that will spread across a job system, since characters are independent of each other; the order of the steps will not change when it does. Physics advances at a fixed step inside its own step (see [Physics.md](Physics.md#the-fixed-time-step)); gameplay still runs once per frame.

## Not yet

- **Nested prefabs.** An instance can hold instances of other prefabs as added entities, but a prefab cannot: making one from entities that hold instances turns those into plain entities (and says so).
- **Prefab variants**, a prefab defined as another prefab with overrides.
- **Models as prefabs**, so that an instantiated model follows re-imports as a prefab instance follows its prefab.

- **Command buffers** for structural changes made during iteration or from worker threads.
- **Scene-level events**, such as reacting to components being added or removed.
