#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Scene.h"

#include <cstddef>
#include <functional>
#include <string_view>
#include <unordered_map>
#include <vector>

// Prefabs: entity hierarchies saved as assets, instanced into scenes, with each instance keeping
// the changes made to it (its overrides) when the prefab is changed and the change flows to it.
//
// A prefab is a scene with exactly one root entity, saved as a .pkprefab file in the scene format
// and compiled into a PrefabAsset (see Asset/AssetTypes.h). Code here works on prefabs as loaded
// Scenes, so it needs no asset manager and runs headlessly.
//
// An instance is stored in its scene in full (see Components/Prefab.h): loading a scene needs no
// prefabs, and an instance whose prefab has gone keeps its last contents. What the instance has
// changed is recorded on its root (PrefabInstance), keyed by prefab entity Id, component name and
// field name, and UpdatePrefabInstance brings an instance up to date with its prefab, keeping
// those changes. Overrides are found by comparing the instance with what the prefab would make
// (RecordPrefabOverrides), rather than by noting every edit as it is made, so every way of
// changing an entity (the properties panel, the gizmo, undo, a script) is covered with no code of
// its own. The comparison is against the prefab as the instance was last updated from it, so an
// editor records overrides before applying a changed prefab, never after.
//
// Identity. The instance's root has an Id of its own. Every other entity made from prefab entity
// P in the instance whose root is R gets DeriveId(R's Id, P's Id) when it is first made, and from
// then on is found by its PrefabSource, not by its Id. A derived Id means two programs updating
// the same instance make the same entities, so references to them, saved in the scene, agree; and
// finding entities by PrefabSource means a duplicated instance, whose entities all got new Ids,
// still updates.
//
// The root's Transform is always the instance's own: it is where the instance was placed.
//
// Order. The entities made from the prefab are always in the prefab's order, which is not something an
// instance can change: like which parent they have, it is the prefab's to decide. An instance's added
// entities can be anywhere among them, and keep their place after the one they follow.
//
// Not yet: nested prefabs (a prefab containing an instance of another; one made from a hierarchy
// that contains instances has them made into plain entities), reparenting entities within an
// instance, and applying a single override to the prefab. See docs/Scene.md.
namespace Pikzel {

class ComponentRegistry;

// Loaded prefabs by asset id, for updating every instance in a scene: the prefab, or null if it is
// not available (missing, or failed to load), in which case its instances are left as they are.
using PrefabLookup = std::function<const Scene*(AssetId prefab)>;

// The prefab's root entity. Throws std::runtime_error if the prefab does not have exactly one.
Entity GetPrefabRoot(const Scene& prefab);

// Creates an instance of prefab, whose asset id is prefabId, under parent (or as a root, if parent
// is null), and returns its root. The root starts with the prefab root's Transform. References
// between the prefab's entities point at the instance's. Throws std::runtime_error if the prefab
// does not have exactly one root.
Entity InstantiatePrefab(Scene& scene, const ComponentRegistry& registry, const Scene& prefab, AssetId prefabId, Entity parent);

// The root of the prefab instance that entity is part of: entity itself, if it is a root, or the
// nearest ancestor that is. Entities added below an instance are part of it. Null if entity is
// in no instance.
Entity FindPrefabInstanceRoot(const Scene& scene, Entity entity);

// The roots of every prefab instance in the scene, or of every instance of prefab if it is not
// null. Instances inside other instances are included.
std::vector<Entity> FindPrefabInstances(const Scene& scene, AssetId prefab = {});

// Whether entity was made from a prefab entity (has a PrefabSource), rather than added.
bool IsPrefabEntity(const Scene& scene, Entity entity);

// Sets the override lists of the instance whose root is instanceRoot to what differs between it
// and what prefab, the version it was last updated from, would make: each saved field whose value
// differs, each component added or removed, and each prefab entity deleted. Entries naming
// components the registry does not know are kept, as nothing can compare them.
void RecordPrefabOverrides(Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab);

// What RecordPrefabOverrides would set the instance's PrefabInstance to, without setting it: for
// tools that show the overrides, such as the editor's properties panel.
PrefabInstance FindPrefabOverrides(const Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab);

// Brings the instance whose root is instanceRoot up to date with prefab, keeping its overrides:
// every component of every prefab entity is set to the prefab's, except overridden fields and
// components, which keep the instance's values, and removed components, which stay removed.
// Entities the prefab has gained are created, and those it has lost (or the instance has
// removed) are destroyed, with their descendants; entities added in the instance are left alone.
// Siblings made from the prefab are put in its order, each followed by the added ones that followed it
// before. Throws std::runtime_error if the prefab
// does not have exactly one root.
void UpdatePrefabInstance(Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab);

// Updates every instance in the scene whose prefab lookup finds, and returns how many. Each
// prefab is looked up once.
std::size_t UpdatePrefabInstances(Scene& scene, const ComponentRegistry& registry, const PrefabLookup& lookup);

// A prefab made from entity and its descendants (see MakePrefab).
struct MadePrefab {
   // The prefab, as a scene with one root.
   Scene prefab;
   // Each copied entity's Id in the scene to its Id in the prefab.
   std::unordered_map<Id, Id> prefabIds;
   // How many prefab instances the hierarchy held, which were made into plain entities.
   std::size_t unpackedInstanceCount = 0;
};

// Makes a prefab from entity and its descendants: copies of them, with new Ids, references
// between them pointing at the copies, and the root's translation reset, so that instances start
// at their parent's origin. Instances within the hierarchy become plain entities in the prefab,
// since prefabs cannot contain other prefabs yet.
MadePrefab MakePrefab(const Scene& scene, const ComponentRegistry& registry, Entity entity);

// Makes entity and its descendants, from which made was made, an instance of it: the prefab
// whose asset id is prefabId. Instances within the hierarchy become part of the new one.
void ConvertToPrefabInstance(Scene& scene, Entity entity, const MadePrefab& made, AssetId prefabId);

// Makes the instance whose root is instanceRoot the new version of its prefab, of which prefab is
// the current version, and returns that version: the instance's entities and components, in the
// instance's order and with their Ids in the prefab, the prefab root's Transform, and the entities added in the instance
// (but not instances placed in it) as new prefab entities. The instance is changed to match: its
// added entities become prefab entities and its overrides are cleared. Writing the result to the
// prefab's file, and compiling it, is the caller's.
Scene ApplyPrefabInstance(Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab);

// Reverts the instance's changes to one component of entity, which is part of the instance whose
// root is instanceRoot and was last updated from prefab: just field, or, if field is empty, the
// whole component (bringing back one the instance removed, or removing one it added).
void RevertPrefabOverride(Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab, Entity entity, std::string_view component, std::string_view field);

// Reverts every change the instance has made: its overrides, its removals, and the entities added
// to it, which are destroyed.
void RevertPrefabInstance(Scene& scene, const ComponentRegistry& registry, Entity instanceRoot, const Scene& prefab);

}
