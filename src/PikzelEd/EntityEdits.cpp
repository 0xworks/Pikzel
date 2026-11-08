#include "PikzelEd/EntityEdits.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UndoHistory.h"

#include <cassert>
#include <format>
#include <optional>
#include <utility>

namespace Pikzel {


Entity CreateEntity(EditorContext& context, const Entity parent) {
   const Entity entity = context.scene.CreateEntity("Entity", parent);
   context.selection = entity;

   SceneEdit edit{.description = "Create Entity"};
   edit.changes.push_back({.after = CaptureEntity(context.scene, context.components, entity)});
   context.history.Record(std::move(edit));
   return entity;
}


// Undoing recreates the whole subtree from its snapshots, parents first, with the same Ids, so
// later steps that refer to any of its entities still find them.
void DeleteEntity(EditorContext& context, const Entity entity) {
   Scene& scene = context.scene;
   SceneEdit edit{.description = std::format("Delete {}", GetEntityLabel(scene, entity))};
   for (EntitySnapshot& snapshot : CaptureSubtree(scene, context.components, entity)) {
      edit.changes.push_back({.before = std::move(snapshot)});
   }

   if (context.selection == entity || scene.IsAncestorOf(entity, context.selection)) {
      context.selection = {};
   }
   scene.DestroyEntity(entity);
   context.history.Record(std::move(edit));
}


bool CanReparent(const Scene& scene, const Entity entity, const Entity newParent) {
   if (newParent == entity || scene.GetParent(entity) == newParent) {
      return false;
   }
   return newParent.IsNull() || !scene.IsAncestorOf(entity, newParent);
}


// Only the moved entity changes: its descendants' Transforms are relative to it, so they come
// along without being touched, and the step needs a snapshot of the one entity.
void ReparentEntity(EditorContext& context, const Entity entity, const Entity newParent) {
   Scene& scene = context.scene;
   assert(CanReparent(scene, entity, newParent) && "ReparentEntity() needs a move CanReparent allows");

   SceneEdit edit{.description = std::format("Reparent {}", GetEntityLabel(scene, entity))};
   std::optional<EntitySnapshot> before = CaptureEntity(scene, context.components, entity);

   // The world transform is taken before moving, while it still comes from the old parent,
   // and expressed relative to the new one.
   const Transform world = scene.ComputeWorldTransform(entity);
   const Transform newParentWorld = newParent.IsNull() ? Transform{} : scene.ComputeWorldTransform(newParent);
   scene.SetParent(entity, newParent);
   Transform& local = scene.Get<Transform>(entity);
   local = RelativeTransform(world, newParentWorld, local);

   edit.changes.push_back({.before = std::move(before), .after = CaptureEntity(scene, context.components, entity)});
   context.history.Record(std::move(edit));
}

}
