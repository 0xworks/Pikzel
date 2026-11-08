#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"

#include <algorithm>
#include <cassert>
#include <ranges>

namespace Pikzel {

EntitySnapshot CaptureEntity(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   assert(scene.IsValid(entity) && "CaptureEntity() needs a valid entity");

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


std::vector<EntitySnapshot> CaptureSubtree(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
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


Entity RestoreEntity(Scene& scene, const ComponentRegistry& registry, const EntitySnapshot& snapshot) {
   Entity parent;
   if (snapshot.parent.Value != 0) {
      parent = scene.FindEntity(snapshot.parent);
      assert(!parent.IsNull() && "RestoreEntity() needs the snapshot's parent to exist");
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

}
