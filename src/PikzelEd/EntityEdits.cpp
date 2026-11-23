#include "PikzelEd/EntityEdits.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/PrimitiveInstantiation.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UndoHistory.h"

#include <rtm/vqvf.h>

#include <cassert>
#include <exception>
#include <format>
#include <optional>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The skeleton of the entity's SkeletonPose, waiting for it to load. Null if the entity has none,
// or it fails to load; the handle keeps it loaded while it is used.
AssetHandle<SkeletonAsset>
LoadEntitySkeleton(EditorContext& context, const Entity entity) {
   const SkeletonPose* pose = entity.IsNull() ? nullptr : context.scene.TryGet<SkeletonPose>(entity);
   if (pose == nullptr || pose->Skeleton.IsNull()) {
      return {};
   }
   AssetHandle<SkeletonAsset> handle = context.assetManager.Load<SkeletonAsset>(pose->Skeleton);
   try {
      handle.Wait();
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Cannot load skeleton {}: {}", pose->Skeleton, e.what());
      return {};
   }
   return handle;
}


// Carries the socket of an entity being moved from oldParent's skeleton to newParent's: the joint
// through the joint map, and its offset so that it keeps its place on the character (see
// RetargetAttachment). Left as it is unless both parents have skeletons, and they differ.
void
RetargetSocket(EditorContext& context, const Entity entity, const Entity oldParent, const Entity newParent) {
   const AssetHandle<SkeletonAsset> oldHandle = LoadEntitySkeleton(context, oldParent);
   const AssetHandle<SkeletonAsset> newHandle = LoadEntitySkeleton(context, newParent);
   if (oldHandle.IsNull() || newHandle.IsNull() || oldHandle.GetId() == newHandle.GetId()) {
      return;
   }
   const Skeleton& oldSkeleton = oldHandle.Wait().skeleton;
   const Skeleton& newSkeleton = newHandle.Wait().skeleton;
   Socket& socket = context.scene.Get<Socket>(entity);
   const std::optional<uint16_t> oldJoint = oldSkeleton.FindJoint(socket.Joint);
   if (!oldJoint) {
      return;
   }

   // Skeletons too unlike to map keep the old behaviour: the joint of the same name, if any.
   const Retarget retarget(oldSkeleton, newSkeleton);
   if (!retarget.IsUsable()) {
      return;
   }
   Transform& local = context.scene.Get<Transform>(entity);
   const rtm::vqvf offset = rtm::vqv_set(local.Rotation, local.Translation, local.Scale);
   const std::optional<RetargetedAttachment> attachment = RetargetAttachment(retarget, oldSkeleton, newSkeleton, *oldJoint, offset);
   if (!attachment) {
      return;
   }
   const std::string& newJoint = newSkeleton.GetJointNames()[attachment->joint];
   if (newJoint != socket.Joint) {
      PKZL_LOG_INFO("Socket of {} moved from joint {} to {}", GetEntityLabel(context.scene, entity), socket.Joint, newJoint);
   }
   socket.Joint = newJoint;
   local.Translation = attachment->offset.translation;
   local.Rotation = attachment->offset.rotation;
   local.Scale = attachment->offset.scale;
}

}


Entity
CreateEntity(EditorContext& context, const Entity parent) {
   const Entity entity = context.scene.CreateEntity("Entity", parent);
   context.selection = entity;

   SceneEdit edit{.description = "Create Entity"};
   edit.changes.push_back({.after = CaptureEntity(context.scene, context.components, entity)});
   context.history.Record(std::move(edit));
   return entity;
}


Entity
CreatePrimitive(EditorContext& context, const PrimitiveShape shape, const Entity parent) {
   const Entity entity = InstantiatePrimitive(context.scene, shape, parent);
   context.scene.UpdateWorldTransforms();
   context.selection = entity;

   SceneEdit edit{.description = std::format("Create {}", GetPrimitiveName(shape))};
   edit.changes.push_back({.after = CaptureEntity(context.scene, context.components, entity)});
   context.history.Record(std::move(edit));
   return entity;
}


// The step creates every entity in the model: undoing it destroys them, and redoing it
// recreates them, with the same Ids, from the snapshots taken here, so redoing needs neither
// the model nor its file.
Entity
InstantiateModelAsset(EditorContext& context, const AssetId model, const Entity parent) {
   Scene& scene = context.scene;
   Entity root;
   try {
      // The handle keeps the model loaded until it has been instantiated.
      const AssetHandle<ModelAsset> handle = context.assetManager.Load<ModelAsset>(model);
      root = InstantiateModel(scene, handle.Wait(), parent);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Cannot add model {}: {}", model, e.what());
      return {};
   }
   scene.UpdateWorldTransforms();
   context.selection = root;

   SceneEdit edit{.description = std::format("Add {}", GetEntityLabel(scene, root))};
   for (EntitySnapshot& snapshot : CaptureSubtree(scene, context.components, root)) {
      edit.changes.push_back({.after = std::move(snapshot)});
   }
   context.history.Record(std::move(edit));
   return root;
}


// As for a model, the step holds snapshots of the copies, so redoing recreates them with the
// Ids they were given here, and later steps that refer to them still find them.
Entity
DuplicateEntity(EditorContext& context, const Entity entity) {
   Scene& scene = context.scene;
   const std::vector<EntitySnapshot> originals = CaptureSubtree(scene, context.components, entity);
   const Entity copy = InstantiateCopies(scene, context.components, originals, scene.GetParent(entity)).front();
   scene.UpdateWorldTransforms();
   context.selection = copy;

   SceneEdit edit{.description = std::format("Duplicate {}", GetEntityLabel(scene, entity))};
   for (EntitySnapshot& snapshot : CaptureSubtree(scene, context.components, copy)) {
      edit.changes.push_back({.after = std::move(snapshot)});
   }
   context.history.Record(std::move(edit));
   return copy;
}


// Undoing recreates the whole subtree from its snapshots, parents first, with the same Ids, so
// later steps that refer to any of its entities still find them.
void
DeleteEntity(EditorContext& context, const Entity entity) {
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


bool
CanReparent(const Scene& scene, const Entity entity, const Entity newParent) {
   if (newParent == entity || scene.GetParent(entity) == newParent) {
      return false;
   }
   return newParent.IsNull() || !scene.IsAncestorOf(entity, newParent);
}


// Only the moved entity changes: its descendants' Transforms are relative to it, so they come
// along without being touched, and the step needs a snapshot of the one entity.
void
ReparentEntity(EditorContext& context, const Entity entity, const Entity newParent) {
   Scene& scene = context.scene;
   assert(CanReparent(scene, entity, newParent) && "ReparentEntity() needs a move CanReparent allows");

   SceneEdit edit{.description = std::format("Reparent {}", GetEntityLabel(scene, entity))};
   std::optional<EntitySnapshot> before = CaptureEntity(scene, context.components, entity);

   // The world transform is taken before moving, while it still comes from the old parent,
   // and expressed relative to the new one. An entity attached to a joint is instead carried to
   // the corresponding joint of the new parent's skeleton (see Socket).
   if (scene.Has<Socket>(entity)) {
      const Entity oldParent = scene.GetParent(entity);
      RetargetSocket(context, entity, oldParent, newParent);
      scene.SetParent(entity, newParent);
   } else {
      const Transform world = scene.ComputeWorldTransform(entity);
      const Transform newParentWorld = newParent.IsNull() ? Transform{} : scene.ComputeWorldTransform(newParent);
      scene.SetParent(entity, newParent);
      Transform& local = scene.Get<Transform>(entity);
      local = RelativeTransform(world, newParentWorld, local);
   }

   edit.changes.push_back({.before = std::move(before), .after = CaptureEntity(scene, context.components, entity)});
   context.history.Record(std::move(edit));
}

}
