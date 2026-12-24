#include "PikzelEd/EntityEdits.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/PrimitiveInstantiation.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorContext.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "PikzelEd/UndoHistory.h"

#include <rtm/vqvf.h>

#include <exception>
#include <format>
#include <optional>
#include <unordered_map>
#include <unordered_set>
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


// The prefab the instance whose root is instanceRoot was last updated from, or null (logged by the
// library) if it cannot be loaded.
const Scene*
FindInstancePrefab(EditorContext& context, const Entity instanceRoot) {
   return context.prefabs.Find(context.scene.Get<const PrefabInstance>(instanceRoot).Prefab);
}


// Captures the instance before and after change, and records the step. An instance's entities
// are all below its root, so its subtree holds every entity a change to it can touch.
template<typename Change>
void
RecordInstanceEdit(EditorContext& context, const Entity instanceRoot, std::string description, Change&& change) {
   Scene& scene = context.scene;
   std::vector<EntitySnapshot> before = CaptureSubtree(scene, context.components, instanceRoot);
   change();
   scene.UpdateWorldTransforms();
   RecordEntitiesEdit(context, std::move(description), std::move(before), CaptureSubtree(scene, context.components, instanceRoot));
   if (!scene.IsValid(context.selection)) {
      context.selection = instanceRoot;
   }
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


// As for a model, the step holds every entity the instance is made of, so redoing it needs
// neither the prefab nor its file.
Entity
InstantiatePrefabAsset(EditorContext& context, const AssetId prefab, const Entity parent) {
   if (context.isPrefab) {
      PKZL_LOG_WARN("Prefabs cannot be added to a prefab yet: add prefab {} to a scene instead", prefab);
      return {};
   }
   Scene& scene = context.scene;
   const Scene* prefabScene = context.prefabs.Find(prefab);
   if (prefabScene == nullptr) {
      PKZL_LOG_ERROR("Cannot add prefab {}: it cannot be loaded", prefab);
      return {};
   }
   Entity root;
   try {
      root = InstantiatePrefab(scene, context.components, *prefabScene, prefab, parent);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Cannot add prefab {}: {}", prefab, e.what());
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


void
RevertPrefabChange(EditorContext& context, const Entity entity, const std::string_view component, const std::string_view field) {
   const Entity root = FindPrefabInstanceRoot(context.scene, entity);
   const Scene* prefab = root.IsNull() ? nullptr : FindInstancePrefab(context, root);
   if (prefab == nullptr) {
      return;
   }
   const std::string label = GetEntityLabel(context.scene, entity);
   const std::string description = field.empty() ? std::format("Revert {} {}", label, component) : std::format("Revert {} {}.{}", label, component, field);
   RecordInstanceEdit(context, root, description, [&] {
      RevertPrefabOverride(context.scene, context.components, root, *prefab, entity, component, field);
   });
}


void
RevertPrefabChanges(EditorContext& context, const Entity instanceRoot) {
   const Scene* prefab = FindInstancePrefab(context, instanceRoot);
   if (prefab == nullptr) {
      return;
   }
   RecordInstanceEdit(context, instanceRoot, std::format("Revert {}", GetEntityLabel(context.scene, instanceRoot)), [&] {
      RevertPrefabInstance(context.scene, context.components, instanceRoot, *prefab);
   });
}


// A topological sort over the union of the two hierarchies, which is what makes one order serve
// both ways: an entity is placed once its parent on each side, if that parent is in the step at
// all, has been. Steps are small (one instance, or a few), so repeated passes are quick enough
// and simpler than building the graph.
void
RecordEntitiesEdit(EditorContext& context, std::string description, std::vector<EntitySnapshot> before, std::vector<EntitySnapshot> after) {
   std::unordered_map<Id, std::size_t> beforeIndex;
   std::unordered_map<Id, std::size_t> afterIndex;
   std::vector<Id> order;
   for (std::size_t i = 0; i < before.size(); ++i) {
      if (beforeIndex.try_emplace(before[i].id, i).second) {
         order.push_back(before[i].id);
      }
   }
   for (std::size_t i = 0; i < after.size(); ++i) {
      if (afterIndex.try_emplace(after[i].id, i).second && !beforeIndex.contains(after[i].id)) {
         order.push_back(after[i].id);
      }
   }

   std::unordered_set<Id> placed;
   const auto isParentPlaced = [&](const Id id, const std::unordered_map<Id, std::size_t>& index, const std::vector<EntitySnapshot>& snapshots) {
      const auto found = index.find(id);
      if (found == index.end()) {
         return true;
      }
      const Id parent = snapshots[found->second].parent;
      return parent.Value == 0 || placed.contains(parent) || (!beforeIndex.contains(parent) && !afterIndex.contains(parent));
   };
   std::vector<Id> sorted;
   sorted.reserve(order.size());
   while (sorted.size() < order.size()) {
      const std::size_t placedCount = sorted.size();
      for (const Id id : order) {
         if (!placed.contains(id) && isParentPlaced(id, beforeIndex, before) && isParentPlaced(id, afterIndex, after)) {
            placed.insert(id);
            sorted.push_back(id);
         }
      }
      // Only parents that swapped places on the two sides stop it, which takes more than one edit
      // by hand, but can happen when the whole scene is replaced (recovered or reverted). No
      // order serves both ways then, so the rest go in as they are, and UndoHistory finds the
      // order for each side when it applies the step.
      if (sorted.size() == placedCount) {
         for (const Id id : order) {
            if (placed.insert(id).second) {
               sorted.push_back(id);
            }
         }
      }
   }

   SceneEdit edit{.description = std::move(description)};
   edit.changes.reserve(sorted.size());
   for (const Id id : sorted) {
      EntityChange change;
      if (const auto found = beforeIndex.find(id); found != beforeIndex.end()) {
         change.before = std::move(before[found->second]);
      }
      if (const auto found = afterIndex.find(id); found != afterIndex.end()) {
         change.after = std::move(after[found->second]);
      }
      edit.changes.push_back(std::move(change));
   }
   context.history.Record(std::move(edit));
}


// As for a model, the step holds snapshots of the copies, so redoing recreates them with the
// Ids they were given here, and later steps that refer to them still find them.
Entity
DuplicateEntity(EditorContext& context, const Entity entity) {
   Scene& scene = context.scene;
   const std::vector<EntitySnapshot> originals = CaptureSubtree(scene, context.components, entity);
   const std::vector<Entity> copies = InstantiateCopies(scene, context.components, originals, scene.GetParent(entity));
   const Entity copy = copies.front();
   // A copy of an entity of a prefab instance, made within the instance, is an entity added to
   // it, not a second one made from the same prefab entity. Instances inside the copy are
   // copied whole, and stay instances.
   if (const Entity instanceRoot = FindPrefabInstanceRoot(scene, entity); !instanceRoot.IsNull() && instanceRoot != entity) {
      for (const Entity copied : copies) {
         if (scene.Has<PrefabSource>(copied) && FindPrefabInstanceRoot(scene, copied) == instanceRoot) {
            scene.Remove<PrefabSource>(copied);
         }
      }
   }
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

   if (!context.selection.IsNull() && (context.selection == entity || scene.IsAncestorOf(entity, context.selection))) {
      context.selection = {};
   }
   scene.DestroyEntity(entity);
   context.history.Record(std::move(edit));
}


bool
IsPrefabRoot(const EditorContext& context, const Entity entity) {
   return context.isPrefab && context.scene.GetParent(entity).IsNull();
}


Entity
GetTopLevelParent(const EditorContext& context) {
   if (!context.isPrefab) {
      return {};
   }
   try {
      return GetPrefabRoot(context.scene);
   } catch (const std::exception&) {
      return {};
   }
}


bool
CanReparent(const EditorContext& context, const Entity entity, const Entity newParent) {
   const Scene& scene = context.scene;
   if (newParent == entity || scene.GetParent(entity) == newParent) {
      return false;
   }
   if (context.isPrefab && newParent.IsNull()) {
      return false;
   }
   if (IsPrefabEntity(scene, entity) && !scene.Has<PrefabInstance>(entity)) {
      return false;
   }
   return newParent.IsNull() || !scene.IsAncestorOf(entity, newParent);
}


// Only the moved entity changes: its descendants' Transforms are relative to it, so they come
// along without being touched, and the step needs a snapshot of the one entity.
void
ReparentEntity(EditorContext& context, const Entity entity, const Entity newParent) {
   Scene& scene = context.scene;
   PKZL_ASSERT(CanReparent(context, entity, newParent), "ReparentEntity() needs a move CanReparent allows");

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
