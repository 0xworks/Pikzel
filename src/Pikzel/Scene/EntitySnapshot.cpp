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

namespace {

// Makes entity match snapshot in everything but its place among its siblings: an entity that is
// recreated, or moved to another parent, becomes the last child. The parent must exist.
void
RestoreEntity(Scene& scene, const ComponentRegistry& registry, const EntitySnapshot& snapshot) {
   Entity parent;
   if (snapshot.parent.Value != 0) {
      parent = scene.FindEntity(snapshot.parent);
      PKZL_CORE_ASSERT(!parent.IsNull(), "RestoreEntities() needs the snapshot's parent to exist");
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
}


// Puts the entity of snapshot, already restored, back just after the sibling it came after.
void
RestorePlace(Scene& scene, const EntitySnapshot& snapshot) {
   const Entity entity = scene.FindEntity(snapshot.id);
   const Entity parent = scene.GetParent(entity);
   const Entity previous = scene.FindEntity(snapshot.previousSibling);
   const bool isPreviousGone = snapshot.previousSibling.Value != 0 && (previous.IsNull() || scene.GetParent(previous) != parent);
   if (!isPreviousGone && scene.Get<const Hierarchy>(entity).PrevSibling != previous) {
      scene.PlaceChild(entity, parent, previous);
   }
}

}


EntitySnapshot
CaptureEntity(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   PKZL_CORE_ASSERT(scene.IsValid(entity), "CaptureEntity() needs a valid entity");

   EntitySnapshot snapshot;
   snapshot.id = scene.Get<Id>(entity);
   if (const Entity parent = scene.GetParent(entity); !parent.IsNull()) {
      snapshot.parent = scene.Get<Id>(parent);
   }
   if (const Entity previous = scene.Get<Hierarchy>(entity).PrevSibling; !previous.IsNull()) {
      snapshot.previousSibling = scene.Get<Id>(previous);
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


// Two passes: every entity is restored under its parent, and then put in its place among its siblings,
// which may be ones that the first pass recreated.
//
// In each pass an entity waits for the one it depends on. Going through the snapshots until none is
// waiting restores each entity after its parent. Snapshots normally have parents first, and one time
// round restores them all; when a parent and child have swapped places, no one order has parents first
// both before and after, so the caller may not have been able to give one. The captured hierarchy is a
// tree, so every time round restores something. Nor is there ever a cycle on the way: when an entity is
// moved under its captured parent, that parent's chain up to the root is the captured one already,
// which cannot contain the entity being moved.
//
// In the second pass, a run of siblings that follow each other is placed from its start. Each entity
// then goes just after one that is in its final place, or that never moved, and nothing placed later
// comes between them, since no two entities come after the same one. So every entity in snapshots ends up
// just after its captured neighbour, and those not in snapshots, which nothing moved, are in the order
// they always were: together, that is the captured order.
void
RestoreEntities(Scene& scene, const ComponentRegistry& registry, const std::span<const EntitySnapshot* const> snapshots) {
   std::unordered_map<Id, const EntitySnapshot*> waiting;
   waiting.reserve(snapshots.size());
   for (const EntitySnapshot* snapshot : snapshots) {
      waiting.emplace(snapshot->id, snapshot);
   }
   PKZL_CORE_ASSERT(waiting.size() == snapshots.size(), "RestoreEntities() needs each entity once");
   while (!waiting.empty()) {
      for (const EntitySnapshot* snapshot : snapshots) {
         if (waiting.contains(snapshot->id) && !waiting.contains(snapshot->parent)) {
            RestoreEntity(scene, registry, *snapshot);
            waiting.erase(snapshot->id);
         }
      }
   }

   for (const EntitySnapshot* snapshot : snapshots) {
      waiting.emplace(snapshot->id, snapshot);
   }
   std::vector<const EntitySnapshot*> run;
   for (const EntitySnapshot* snapshot : snapshots) {
      run.clear();
      for (auto found = waiting.find(snapshot->id); found != waiting.end(); found = waiting.find(run.back()->previousSibling)) {
         run.push_back(found->second);
         waiting.erase(found);
      }
      for (const EntitySnapshot* sibling : run | std::views::reverse) {
         RestorePlace(scene, *sibling);
      }
   }
}


void
RestoreEntities(Scene& scene, const ComponentRegistry& registry, const std::span<const EntitySnapshot> snapshots) {
   std::vector<const EntitySnapshot*> pointers;
   pointers.reserve(snapshots.size());
   for (const EntitySnapshot& snapshot : snapshots) {
      pointers.push_back(&snapshot);
   }
   RestoreEntities(scene, registry, pointers);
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
   std::vector<EntitySnapshot> snapshots;
   snapshots.reserve(scene.GetEntityCount());
   scene.ForEachRoot([&](const Entity root) {
      snapshots.append_range(CaptureSubtree(scene, registry, root));
   });
   return snapshots;
}


// Two passes, as in UndoHistory: first every snapshot is restored, then whatever is left over is
// destroyed. Restoring first is what makes the destroying safe.
// Once every captured entity is back under its captured parent, none of them can be below an
// entity that is about to go, so destroying one (which destroys its descendants) takes only
// entities that were not captured.
void
RestoreScene(Scene& scene, const ComponentRegistry& registry, const std::span<const EntitySnapshot> snapshots) {
   RestoreEntities(scene, registry, snapshots);

   std::unordered_set<Id> capturedIds;
   capturedIds.reserve(snapshots.size());
   for (const EntitySnapshot& snapshot : snapshots) {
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
