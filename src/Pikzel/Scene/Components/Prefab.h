#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Id.h"

#include <string>
#include <vector>

// The components that make entities a prefab instance (see Scene/Prefab.h).
//
// An instance is stored in a scene in full: every entity made from the prefab is saved as any
// entity is, so a scene loads, and plays, without its prefabs. These components record what is
// needed to bring the instance up to date when the prefab changes: which prefab it is, which
// prefab entity each of its entities was made from, and what the instance has changed.
//
// Prefab entities are named by their Ids in the prefab, which are the same in every instance,
// rather than by the instance entities' own Ids. That is what lets an override name an entity the
// instance has deleted, and lets a duplicated instance, whose entities all have new Ids, keep its
// overrides.
namespace Pikzel {

// A field of a component of a prefab entity that the instance has changed: its value is the
// instance's own, and updating the instance from the prefab keeps it. An empty Field means the
// whole component is the instance's: one the prefab entity does not have, added in the instance.
struct PrefabOverride {
   Id Entity;
   std::string Component;
   std::string Field;
};

// A component of a prefab entity that the instance has removed.
struct PrefabComponentRemoval {
   Id Entity;
   std::string Component;
};

// A prefab entity that the instance has deleted, with its descendants.
struct PrefabEntityRemoval {
   Id Entity;
};

// On the root entity of a prefab instance. The lists are kept up to date by
// RecordPrefabOverrides, which compares the instance with its prefab; nobody edits them by hand.
// Entities the instance adds need no record: they are the entities below it that have no
// PrefabSource.
struct PrefabInstance {
   AssetId Prefab;
   std::vector<PrefabOverride> Overrides;
   std::vector<PrefabComponentRemoval> RemovedComponents;
   std::vector<PrefabEntityRemoval> RemovedEntities;
};

// On every entity made from a prefab entity, the root included: the Id of the entity in the prefab
// it was made from. It names an entity in another document (the prefab), so it is not an entity
// reference, and nothing remaps it when entities are copied.
struct PrefabSource {
   Id Entity;
};

}
