#pragma once

#include "Pikzel/Scene/Entity.h"

#include <span>
#include <vector>

namespace Pikzel {

class Scene;

// The entities selected in a document, one of which is active: the last one selected.
//
// Whatever acts on a set (deleting, duplicating, reparenting, moving with the gizmo, editing
// properties) acts on all of them. Whatever can only be about one entity (the values the properties
// panel shows, the point the gizmo sits at, the camera preview) is about the active one.
//
// The entities are kept in the order they were selected, with the active one last, so that when it
// is deselected or destroyed, the one selected before it becomes active. The order means nothing
// else: edits take the entities in hierarchy order (see GetTopmostEntities).
//
// Holds handles, and does not watch the scene. Whoever destroys entities calls RemoveInvalid.
class EntitySelection {
public:
   bool IsEmpty() const;
   bool Contains(Entity entity) const;
   // The active entity, or null if nothing is selected.
   Entity GetActive() const;
   std::span<const Entity> GetEntities() const;

   void Clear();
   // Selects entity alone, or nothing if it is null.
   void Set(Entity entity);
   // Selects entities, making the last of them active. None may be null, or there twice.
   void Set(std::vector<Entity> entities);
   // Adds those of entities that are not selected yet, in their order, so that the last one added
   // becomes active. If all of them were selected already, nothing changes.
   void Add(std::span<const Entity> entities);
   // Adds entity and makes it active, or removes it if it was selected, as Ctrl+click does.
   void Toggle(Entity entity);
   // Makes entity, which must be selected, the active one, keeping the rest selected.
   void SetActive(Entity entity);
   // Selects the entities from anchor to target in rows, in either direction, and makes target
   // active, as Shift+click in a list of rows does. Selects target alone if anchor is not in rows.
   void SetRange(std::span<const Entity> rows, Entity anchor, Entity target);

   // Deselects entities that are no longer in the scene.
   void RemoveInvalid(const Scene& scene);

   bool operator==(const EntitySelection&) const = default;

private:
   std::vector<Entity> m_Entities;
};

// The entities that have no ancestor among entities, which is what an edit to a set acts on: an
// entity's descendants are deleted, copied and moved with it, so acting on a selected descendant as
// well would do it twice. In hierarchy order (as the hierarchy panel lists them), so that copies
// come in the order of their originals whatever order those were selected in. Entities no longer
// in the scene are left out.
//
// Must not be called while the scene is being iterated.
std::vector<Entity> GetTopmostEntities(const Scene& scene, std::span<const Entity> entities);

// All of entities in hierarchy order, each once. As for GetTopmostEntities, entities no longer in the
// scene are left out, and the scene must not be being iterated.
std::vector<Entity> SortByHierarchy(const Scene& scene, std::span<const Entity> entities);

}
