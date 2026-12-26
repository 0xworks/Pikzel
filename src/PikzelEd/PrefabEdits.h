#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Entity.h"

#include <cstddef>
#include <span>
#include <string>

// Making prefabs from a scene's entities, and keeping the scene's instances up to date with their
// prefabs, each recorded as one undo step (see UndoHistory.h). The edits to one instance's changes,
// such as reverting them, are with the other entity edits (see EntityEdits.h); Scene/Prefab.h does
// the work on each instance.
//
// What an instance changed is found against the prefab as the instance last followed it, which
// the context's PrefabLibrary keeps: by the time a new version is compiled, the asset manager has
// only that one. So an update records the instances' overrides against the old version first, then
// loads the new one, and saving the scene records them against the version followed.
//
// These write prefab files, but neither compile them nor tell the user anything: they return what
// was done, and the editor does the rest. Instances that cannot be updated are logged and counted.
// Like the entity edits, none may be called while the scene is being iterated.
namespace Pikzel {

class Scene;
struct EditorContext;

// Brings the prefab instances of a scene just read from text, and not yet the context's scene, up to
// date with their prefabs as compiled now, which may have changed since it was written. Not an undo
// step, as the scene is not open yet.
void UpdateLoadedPrefabInstances(EditorContext& context, Scene& loaded);

// How many instances an update brought up to date with their prefabs, and how many it could not.
struct PrefabUpdateCounts {
   std::size_t updatedCount = 0;
   std::size_t failedCount = 0;
};

// Brings the scene's instances of the given prefabs, which were compiled again, up to date as one
// undo step, keeping their overrides.
PrefabUpdateCounts UpdateChangedPrefabInstances(EditorContext& context, std::span<const AssetId> prefabs);

// Has every instance in the scene record its overrides, before the scene is saved. Returns how many
// failed to. Instances whose prefab cannot be loaded keep the overrides they were loaded with.
std::size_t RecordAllPrefabOverrides(EditorContext& context);

// A prefab made by CreatePrefabFromEntity.
struct CreatedPrefab {
   AssetId id;
   // Its file's name, without the extension.
   std::string name;
   // How many prefab instances the entity held, which became plain entities.
   std::size_t unpackedInstanceCount = 0;
};

// Writes a prefab made from entity and its descendants to Assets/Prefabs, named after the entity,
// and makes them an instance of it, as one undo step. The library is given the prefab as made, so
// that the compile that should follow finds the new instance already up to date. Throws
// std::runtime_error if the file cannot be written.
CreatedPrefab CreatePrefabFromEntity(EditorContext& context, Entity entity);

// What ApplyInstanceToPrefab did.
struct PrefabApplyResult {
   // False if nothing was done, as the prefab's file is not the version the instance follows:
   // something else changed it. The user need not choose between the two, though: once the new
   // version is compiled, the instance follows it with its own changes kept, and applying it then
   // loses nothing.
   bool isApplied = false;
   // How many of the prefab's other instances could not be updated.
   std::size_t failedCount = 0;
};

// Makes the instance whose root is instanceRoot the new version of its prefab, and writes the
// prefab's file. The other instances are updated at once, keeping their own overrides, rather than
// when the prefab has been compiled, so the scene is never left showing some instances from before
// and the edited one from after. One undo step, though undoing it only puts the scene back: the file
// keeps what was applied. Throws std::runtime_error if the prefab cannot be found, or its file cannot
// be read or written.
PrefabApplyResult ApplyInstanceToPrefab(EditorContext& context, Entity instanceRoot);

}
