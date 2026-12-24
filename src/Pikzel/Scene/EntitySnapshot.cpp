#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <ranges>
#include <unordered_map>
#include <unordered_set>

namespace Pikzel {

EntitySnapshot
CaptureEntity(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   PKZL_CORE_ASSERT(scene.IsValid(entity), "CaptureEntity() needs a valid entity");

   EntitySnapshot snapshot;
   snapshot.id = scene.Get<Id>(entity);
   if (const Entity parent = scene.GetParent(entity); !parent.IsNull()) {
      snapshot.parent = scene.Get<Id>(parent);
   }
   for (const ComponentDescription& description : registry.GetComponents()) {
      if (std::any value = description.copy(scene, entity); value.has_value()) {
         snapshot.components.push_back({.description = &description, .value = std::move(value)});
      }
   }
   return snapshot;
}


std::vector<EntitySnapshot>
CaptureSubtree(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   // A depth-first walk with an explicit stack, as in Scene::DestroyEntity. Children are
   // pushed in reverse, so that they come off the stack, and into the result, in sibling order.
   std::vector<EntitySnapshot> snapshots;
   std::vector<Entity> stack = {entity};
   std::vector<Entity> children;
   while (!stack.empty()) {
      const Entity current = stack.back();
      stack.pop_back();
      snapshots.push_back(CaptureEntity(scene, registry, current));

      children.clear();
      scene.ForEachChild(current, [&children](const Entity child) {
         children.push_back(child);
      });
      stack.append_range(children | std::views::reverse);
   }
   return snapshots;
}


Entity
RestoreEntity(Scene& scene, const ComponentRegistry& registry, const EntitySnapshot& snapshot) {
   Entity parent;
   if (snapshot.parent.Value != 0) {
      parent = scene.FindEntity(snapshot.parent);
      PKZL_CORE_ASSERT(!parent.IsNull(), "RestoreEntity() needs the snapshot's parent to exist");
   }

   Entity entity = scene.FindEntity(snapshot.id);
   if (entity.IsNull()) {
      entity = scene.CreateEntityWithId(snapshot.id, parent);
   } else if (scene.GetParent(entity) != parent) {
      scene.SetParent(entity, parent);
   }

   // Every registered component is either set to the snapshot's value or, if the snapshot
   // does not have it, removed. Core components are always in the snapshot, since every
   // entity has them.
   for (const ComponentDescription& description : registry.GetComponents()) {
      const auto found = std::ranges::find(snapshot.components, &description, &ComponentSnapshot::description);
      if (found != snapshot.components.end()) {
         description.assign(scene, entity, found->value);
      } else if (!description.isCore && description.has(scene, entity)) {
         description.remove(scene, entity);
      }
   }
   return entity;
}


// Two passes: the references can only be rewritten once every copy exists, and has an Id, as a
// reference may point at an entity later in the set (a parent's joint to its child's body).
std::vector<Entity>
InstantiateCopies(Scene& scene, const ComponentRegistry& registry, const std::span<const EntitySnapshot> snapshots, const Entity parent) {
   std::vector<Entity> copies;
   copies.reserve(snapshots.size());
   std::unordered_map<Id, Id> newIds;
   newIds.reserve(snapshots.size());
   for (const EntitySnapshot& snapshot : snapshots) {
      Entity copyParent = parent;
      if (const auto found = newIds.find(snapshot.parent); found != newIds.end()) {
         copyParent = scene.FindEntity(found->second);
      }
      const Entity copy = scene.CreateEntity(copyParent);
      for (const ComponentSnapshot& component : snapshot.components) {
         component.description->assign(scene, copy, component.value);
      }
      PKZL_CORE_ASSERT(!newIds.contains(snapshot.id), "InstantiateCopies() needs each entity once");
      newIds.emplace(snapshot.id, scene.Get<const Id>(copy));
      copies.push_back(copy);
   }

   for (const Entity copy : copies) {
      RemapEntityReferences(scene, registry, copy, newIds);
   }
   return copies;
}


std::vector<EntitySnapshot>
CaptureScene(const Scene& scene, const ComponentRegistry& registry) {
   // Gathered first: CaptureSubtree walks the hierarchy, which must not happen inside Each.
   std::vector<Entity> roots;
   scene.Each<const Hierarchy>([&roots](const Entity entity, const Hierarchy& hierarchy) {
      if (hierarchy.Parent.IsNull()) {
         roots.push_back(entity);
      }
   });

   std::vector<EntitySnapshot> snapshots;
   snapshots.reserve(scene.GetEntityCount());
   for (const Entity root : roots) {
      snapshots.append_range(CaptureSubtree(scene, registry, root));
   }
   return snapshots;
}


// Two passes, as in UndoHistory: first every snapshot is restored, parents before children,
// then whatever is left over is destroyed. Restoring first is what makes the destroying safe.
// Once every captured entity is back under its captured parent, none of them can be below an
// entity that is about to go, so destroying one (which destroys its descendants) takes only
// entities that were not captured.
//
// Restoring in order never makes the hierarchy a cycle either. When an entity is moved under
// its captured parent, that parent and all of its ancestors have already been restored, so its
// chain up to the root is the captured one, which cannot contain the entity being moved.
void
RestoreScene(Scene& scene, const ComponentRegistry& registry, const std::span<const EntitySnapshot> snapshots) {
   std::unordered_set<Id> capturedIds;
   capturedIds.reserve(snapshots.size());
   for (const EntitySnapshot& snapshot : snapshots) {
      RestoreEntity(scene, registry, snapshot);
      capturedIds.insert(snapshot.id);
   }

   std::vector<Entity> extras;
   scene.Each<const Id>([&](const Entity entity, const Id& id) {
      if (!capturedIds.contains(id)) {
         extras.push_back(entity);
      }
   });
   for (const Entity entity : extras) {
      // An extra entity below another extra one went with it.
      if (scene.IsValid(entity)) {
         scene.DestroyEntity(entity);
      }
   }
}

}
