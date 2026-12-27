#include "PikzelEd/EntityEdits.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/PrimitiveInstantiation.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Socket.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorContext.h"
#include "PikzelEd/EntityClipboard.h"
#include "PikzelEd/EntitySelection.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "PikzelEd/UndoHistory.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <optional>
#include <ranges>
#include <typeinfo>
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


// Captures instances before and after change, and records the step. An instance's entities are all
// below its root, so its subtree holds every entity a change to it can touch.
template<typename Change>
void
RecordInstancesEdit(EditorContext& context, const std::span<const Entity> instanceRoots, std::string description, std::vector<Id> subjects, Change&& change) {
   Scene& scene = context.scene;
   const auto capture = [&] {
      std::vector<EntitySnapshot> snapshots;
      for (const Entity root : instanceRoots) {
         if (scene.IsValid(root)) {
            snapshots.append_range(CaptureSubtree(scene, context.components, root));
         }
      }
      return snapshots;
   };
   std::vector<EntitySnapshot> before = capture();
   change();
   scene.UpdateWorldTransforms();
   RecordEntitiesEdit(context, std::move(description), std::move(before), capture(), std::move(subjects));
   context.selection.RemoveInvalid(scene);
   if (context.selection.IsEmpty() && scene.IsValid(instanceRoots.front())) {
      context.selection.Set(instanceRoots.front());
   }
}


// Captures entity and its descendants for making copies of them. An entity of a prefab instance,
// copied without the instance, is not a second one made from the same prefab entity but an entity of
// its own (added to the instance, if the copy is put there), so it loses its PrefabSource. Instances
// copied whole stay instances.
std::vector<EntitySnapshot>
CaptureForCopying(const EditorContext& context, const Entity entity) {
   const Scene& scene = context.scene;
   std::vector<EntitySnapshot> snapshots = CaptureSubtree(scene, context.components, entity);
   if (const Entity instanceRoot = FindPrefabInstanceRoot(scene, entity); !instanceRoot.IsNull() && instanceRoot != entity) {
      for (EntitySnapshot& snapshot : snapshots) {
         if (FindPrefabInstanceRoot(scene, scene.FindEntity(snapshot.id)) == instanceRoot) {
            std::erase_if(snapshot.components, [](const ComponentSnapshot& component) {
               return component.description->type == typeid(PrefabSource);
            });
         }
      }
   }
   return snapshots;
}


// Records a step that created roots and their descendants, holding a snapshot of each, so that
// redoing recreates them with the Ids they were given, and later steps that refer to them still find
// them. Redoing selects the roots.
void
RecordCreation(EditorContext& context, std::string description, const std::span<const Entity> roots) {
   SceneEdit edit{.description = std::move(description), .subjects = GetSubjects(context, roots)};
   for (const Entity root : roots) {
      for (EntitySnapshot& snapshot : CaptureSubtree(context.scene, context.components, root)) {
         edit.changes.push_back({.after = std::move(snapshot)});
      }
   }
   context.history.Record(std::move(edit));
}


// Destroys the topmost of entities, with their descendants, and records it as a step described by
// verb. Undoing recreates the subtrees from their snapshots, parents first, with the same Ids, so
// later steps that refer to any of their entities still find them.
void
DestroyEntities(EditorContext& context, const std::span<const Entity> entities, const std::string_view verb) {
   Scene& scene = context.scene;
   const std::vector<Entity> topmost = GetTopmostEntities(scene, entities);
   if (topmost.empty()) {
      return;
   }
   SceneEdit edit{.description = std::format("{} {}", verb, GetEntitiesLabel(scene, topmost)), .subjects = GetSubjects(context, topmost)};
   for (const Entity entity : topmost) {
      for (EntitySnapshot& snapshot : CaptureSubtree(scene, context.components, entity)) {
         edit.changes.push_back({.before = std::move(snapshot)});
      }
   }
   for (const Entity entity : topmost) {
      scene.DestroyEntity(entity);
   }
   context.selection.RemoveInvalid(scene);
   context.history.Record(std::move(edit));
}


bool
IsPrefabInstance(const ComponentSnapshot& component) {
   return component.description->type == typeid(PrefabInstance);
}


// Brings the overrides in snapshots, just captured from the scene, up to date. They are found by
// comparing an instance with the version of the prefab it follows (see Scene/Prefab.h), and by the
// time the copy is pasted the prefab may have changed, when everything the new version changes would
// look like an override.
void
UpdateOverrides(EditorContext& context, std::vector<EntitySnapshot>& snapshots) {
   for (EntitySnapshot& snapshot : snapshots) {
      const auto instance = std::ranges::find_if(snapshot.components, IsPrefabInstance);
      if (instance == snapshot.components.end()) {
         continue;
      }
      const Entity root = context.scene.FindEntity(snapshot.id);
      if (const Scene* prefab = FindInstancePrefab(context, root); prefab != nullptr) {
         try {
            instance->value = FindPrefabOverrides(context.scene, context.components, root, *prefab);
         } catch (const std::exception& e) {
            PKZL_LOG_WARN("Cannot find what {} changes in its prefab: {}", GetEntityLabel(context.scene, root), e.what());
         }
      }
   }
}


// Brings the prefab instances among entities, which have just been pasted, up to date with their
// prefabs, as the scene's others are. One whose prefab cannot be loaded is left as it was copied.
void
UpdateInstances(EditorContext& context, const std::span<const Entity> entities) {
   Scene& scene = context.scene;
   for (const Entity entity : entities) {
      // Updating an instance can destroy one within it, if the prefab has lost the entity it was
      // under.
      if (!scene.IsValid(entity) || !scene.Has<PrefabInstance>(entity)) {
         continue;
      }
      if (const Scene* prefab = FindInstancePrefab(context, entity); prefab != nullptr) {
         try {
            UpdatePrefabInstance(scene, context.components, entity, *prefab);
         } catch (const std::exception& e) {
            PKZL_LOG_WARN("Cannot bring {} up to date with its prefab: {}", GetEntityLabel(scene, entity), e.what());
         }
      }
   }
}


bool
AreEqual(const Transform& a, const Transform& b) {
   return rtm::vector_all_equal3(a.Translation, b.Translation) && rtm::vector_all_equal(rtm::quat_to_vector(a.Rotation), rtm::quat_to_vector(b.Rotation)) && rtm::vector_all_equal3(a.Scale, b.Scale);
}


// Why entity cannot be moved under newParent, or among its siblings if that is its parent already (see
// GetMoveRefusal).
std::string_view
GetEntityMoveRefusal(const EditorContext& context, const Entity entity, const Entity newParent) {
   const Scene& scene = context.scene;
   if (!newParent.IsNull() && (newParent == entity || scene.IsAncestorOf(entity, newParent))) {
      return "An entity cannot be moved under itself or one of its own descendants";
   }
   if (context.isPrefab && newParent.IsNull()) {
      return "A prefab has exactly one root entity, so nothing else can be moved to the top";
   }
   if (IsPrefabEntity(scene, entity) && !scene.Has<PrefabInstance>(entity)) {
      return "An entity that a prefab instance has from its prefab cannot be moved, only the whole instance";
   }
   return {};
}


// The child of parent, or the root if parent is null, that entities moved before nextSibling will come
// after, leaving out those entities themselves. Null if they will be first.
Entity
FindPreviousSibling(const Scene& scene, const std::span<const Entity> moved, const Entity parent, const Entity nextSibling) {
   Entity previous;
   bool isBefore = true;
   const auto visit = [&](const Entity sibling) {
      isBefore = isBefore && sibling != nextSibling;
      if (isBefore && !std::ranges::contains(moved, sibling)) {
         previous = sibling;
      }
   };
   if (parent.IsNull()) {
      scene.ForEachRoot(visit);
   } else {
      scene.ForEachChild(parent, visit);
   }
   return previous;
}


// Moves entity under newParent, just after previousSibling (see Scene::PlaceChild), keeping its place in
// the world.
void
MoveUnderParent(EditorContext& context, const Entity entity, const Entity newParent, const Entity previousSibling) {
   Scene& scene = context.scene;
   // Nothing is worked out again for an entity that only changes places with its siblings: that would
   // round its Transform.
   if (scene.GetParent(entity) == newParent) {
      scene.PlaceChild(entity, newParent, previousSibling);
      return;
   }
   // The world transform is taken before moving, while it still comes from the old parent,
   // and expressed relative to the new one. An entity attached to a joint is instead carried to
   // the corresponding joint of the new parent's skeleton (see Socket).
   if (scene.Has<Socket>(entity)) {
      const Entity oldParent = scene.GetParent(entity);
      RetargetSocket(context, entity, oldParent, newParent);
      scene.PlaceChild(entity, newParent, previousSibling);
   } else {
      const Transform world = scene.ComputeWorldTransform(entity);
      const Transform newParentWorld = newParent.IsNull() ? Transform{} : scene.ComputeWorldTransform(newParent);
      scene.PlaceChild(entity, newParent, previousSibling);
      Transform& local = scene.Get<Transform>(entity);
      local = RelativeTransform(world, newParentWorld, local);
   }
}

}


Entity
CreateEntity(EditorContext& context, const Entity parent) {
   const Entity entity = context.scene.CreateEntity("Entity", parent);
   context.selection.Set(entity);

   SceneEdit edit{.description = "Create Entity"};
   edit.changes.push_back({.after = CaptureEntity(context.scene, context.components, entity)});
   context.history.Record(std::move(edit));
   return entity;
}


Entity
CreatePrimitive(EditorContext& context, const PrimitiveShape shape, const Entity parent) {
   const Entity entity = InstantiatePrimitive(context.scene, shape, parent);
   context.scene.UpdateWorldTransforms();
   context.selection.Set(entity);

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
   context.selection.Set(root);
   RecordCreation(context, std::format("Add {}", GetEntityLabel(scene, root)), {&root, 1});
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
   context.selection.Set(root);
   RecordCreation(context, std::format("Add {}", GetEntityLabel(scene, root)), {&root, 1});
   return root;
}


void
RevertPrefabChange(EditorContext& context, const std::span<const Entity> entities, const std::string_view component, const std::string_view field) {
   Scene& scene = context.scene;
   // Several of the entities may be in one instance.
   std::vector<Entity> roots;
   for (const Entity entity : entities) {
      const Entity root = FindPrefabInstanceRoot(scene, entity);
      if (!root.IsNull() && !std::ranges::contains(roots, root) && FindInstancePrefab(context, root) != nullptr) {
         roots.push_back(root);
      }
   }
   if (roots.empty()) {
      return;
   }
   const std::string label = GetEntitiesLabel(scene, entities);
   const std::string description = field.empty() ? std::format("Revert {} {}", label, component) : std::format("Revert {} {}.{}", label, component, field);
   std::vector<Id> subjects = entities.size() > 1 ? GetSubjects(context, entities) : std::vector<Id>();
   RecordInstancesEdit(context, roots, description, std::move(subjects), [&] {
      for (const Entity entity : entities) {
         const Entity root = scene.IsValid(entity) ? FindPrefabInstanceRoot(scene, entity) : Entity{};
         if (!std::ranges::contains(roots, root)) {
            continue;
         }
         // One that cannot be reverted must not stop the step being recorded for the others.
         try {
            RevertPrefabOverride(scene, context.components, root, *FindInstancePrefab(context, root), entity, component, field);
         } catch (const std::exception& e) {
            PKZL_LOG_WARN("Cannot revert {}: {}", GetEntityLabel(scene, entity), e.what());
         }
      }
   });
}


void
RevertPrefabChanges(EditorContext& context, const Entity instanceRoot) {
   const Scene* prefab = FindInstancePrefab(context, instanceRoot);
   if (prefab == nullptr) {
      return;
   }
   RecordInstancesEdit(context, {&instanceRoot, 1}, std::format("Revert {}", GetEntityLabel(context.scene, instanceRoot)), {}, [&] {
      RevertPrefabInstance(context.scene, context.components, instanceRoot, *prefab);
   });
}


// A topological sort over the union of the two hierarchies, which is what makes one order serve
// both ways: an entity is placed once its parent on each side, if that parent is in the step at
// all, has been. Steps are small (one instance, or a few), so repeated passes are quick enough
// and simpler than building the graph.
void
RecordEntitiesEdit(EditorContext& context, std::string description, std::vector<EntitySnapshot> before, std::vector<EntitySnapshot> after, std::vector<Id> subjects) {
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

   SceneEdit edit{.description = std::move(description), .subjects = std::move(subjects)};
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


// The step's before is the whole scene as it was, so undoing it puts everything back, whatever
// contents changed.
void
ReplaceSceneContents(EditorContext& context, const Scene& contents, std::string description) {
   Scene& scene = context.scene;
   std::vector<EntitySnapshot> before = CaptureScene(scene, context.components);
   std::vector<EntitySnapshot> after = CaptureScene(contents, context.components);
   RestoreScene(scene, context.components, after);
   scene.UpdateWorldTransforms();
   RecordEntitiesEdit(context, std::move(description), std::move(before), std::move(after));
   context.selection.RemoveInvalid(scene);
}


// All the subtrees are copied together, so that references from one to another are found and pointed
// at the copies. InstantiateCopies puts them all under one parent, so they are made as roots and
// then moved under their own, which leaves their Transforms alone.
std::vector<Entity>
DuplicateEntities(EditorContext& context, const std::span<const Entity> entities) {
   PKZL_ASSERT(GetRootRefusal(context, entities).empty(), "DuplicateEntities() needs entities GetRootRefusal allows");
   Scene& scene = context.scene;
   const std::vector<Entity> originals = GetTopmostEntities(scene, entities);
   if (originals.empty()) {
      return {};
   }
   std::vector<EntitySnapshot> snapshots;
   std::vector<std::size_t> rootIndices;
   for (const Entity original : originals) {
      rootIndices.push_back(snapshots.size());
      snapshots.append_range(CaptureForCopying(context, original));
   }
   const std::vector<Entity> copies = InstantiateCopies(scene, context.components, snapshots, {});
   std::vector<Entity> roots;
   Entity activeCopy;
   for (const auto [original, rootIndex] : std::views::zip(originals, rootIndices)) {
      const Entity root = copies[rootIndex];
      if (const Entity parent = scene.GetParent(original); !parent.IsNull()) {
         scene.SetParent(root, parent);
      }
      roots.push_back(root);
      if (original == context.selection.GetActive()) {
         activeCopy = root;
      }
   }
   scene.UpdateWorldTransforms();
   std::string description = std::format("Duplicate {}", GetEntitiesLabel(scene, originals));
   context.selection.Set(roots);
   if (!activeCopy.IsNull()) {
      context.selection.SetActive(activeCopy);
   }
   RecordCreation(context, std::move(description), roots);
   return roots;
}


void
DeleteEntities(EditorContext& context, const std::span<const Entity> entities) {
   PKZL_ASSERT(GetRootRefusal(context, entities).empty(), "DeleteEntities() needs entities GetRootRefusal allows");
   DestroyEntities(context, entities, "Delete");
}


void
CopyEntities(EditorContext& context, const std::span<const Entity> entities) {
   const Scene& scene = context.scene;
   const std::vector<Entity> originals = GetTopmostEntities(scene, entities);
   if (originals.empty()) {
      return;
   }
   context.clipboard.subtrees.clear();
   for (const Entity original : originals) {
      std::vector<EntitySnapshot> snapshots = CaptureForCopying(context, original);
      UpdateOverrides(context, snapshots);
      const Entity parent = scene.GetParent(original);
      context.clipboard.subtrees.push_back({
         .snapshots = std::move(snapshots),
         .parentWorld = parent.IsNull() ? Transform{} : scene.ComputeWorldTransform(parent),
         .isActive = original == context.selection.GetActive(),
      });
   }
}


void
CutEntities(EditorContext& context, const std::span<const Entity> entities) {
   PKZL_ASSERT(GetRootRefusal(context, entities).empty(), "CutEntities() needs entities GetRootRefusal allows");
   CopyEntities(context, entities);
   DestroyEntities(context, entities, "Cut");
}


// All the subtrees are copied together, as in DuplicateEntities, for the references between them.
std::vector<Entity>
PasteEntities(EditorContext& context) {
   PKZL_ASSERT(GetPasteRefusal(context).empty(), "PasteEntities() needs a paste GetPasteRefusal allows");
   const EntityClipboard& clipboard = context.clipboard;
   if (clipboard.subtrees.empty()) {
      return {};
   }
   Scene& scene = context.scene;
   const Entity active = context.selection.GetActive();
   const Entity parent = active.IsNull() || scene.GetParent(active).IsNull() ? GetTopLevelParent(context) : scene.GetParent(active);
   const Transform parentWorld = parent.IsNull() ? Transform{} : scene.ComputeWorldTransform(parent);

   std::vector<EntitySnapshot> snapshots;
   std::vector<std::size_t> rootIndices;
   for (const EntityClipboard::Subtree& subtree : clipboard.subtrees) {
      rootIndices.push_back(snapshots.size());
      snapshots.append_range(subtree.snapshots);
   }
   const std::vector<Entity> copies = InstantiateCopies(scene, context.components, snapshots, parent);

   std::vector<Entity> roots;
   Entity activeCopy;
   for (const auto [subtree, rootIndex] : std::views::zip(clipboard.subtrees, rootIndices)) {
      const Entity root = copies[rootIndex];
      // Under a parent placed as the old one was, the Transform is right as it is, and working it
      // out again would only round it.
      if (!scene.Has<Socket>(root) && !AreEqual(subtree.parentWorld, parentWorld)) {
         Transform& local = scene.Get<Transform>(root);
         local = RelativeTransform(CombineTransforms(local, subtree.parentWorld), parentWorld, local);
      }
      roots.push_back(root);
      if (subtree.isActive) {
         activeCopy = root;
      }
   }
   UpdateInstances(context, copies);
   scene.UpdateWorldTransforms();
   context.selection.Set(roots);
   if (!activeCopy.IsNull()) {
      context.selection.SetActive(activeCopy);
   }
   RecordCreation(context, std::format("Paste {}", GetEntitiesLabel(scene, roots)), roots);
   return roots;
}


std::string_view
GetPasteRefusal(const EditorContext& context) {
   if (!context.isPrefab) {
      return {};
   }
   const bool hasInstance = std::ranges::any_of(context.clipboard.subtrees, [](const EntityClipboard::Subtree& subtree) {
      return std::ranges::any_of(subtree.snapshots, [](const EntitySnapshot& snapshot) {
         return std::ranges::any_of(snapshot.components, IsPrefabInstance);
      });
   });
   if (hasInstance) {
      return "A prefab cannot hold instances of prefabs yet, and what was copied has one";
   }
   if (GetTopLevelParent(context).IsNull()) {
      return "The prefab does not have exactly one root entity to paste under";
   }
   return {};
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


std::string_view
GetRootRefusal(const EditorContext& context, const std::span<const Entity> entities) {
   const bool hasRoot = std::ranges::any_of(entities, [&context](const Entity entity) {
      return IsPrefabRoot(context, entity);
   });
   return hasRoot ? "A prefab has exactly one root entity, which cannot be cut, deleted or duplicated" : std::string_view();
}


std::string_view
GetMoveRefusal(const EditorContext& context, const std::span<const Entity> entities, const Entity newParent, const Entity nextSibling) {
   const Scene& scene = context.scene;
   const std::vector<Entity> moved = GetTopmostEntities(scene, entities);
   for (const Entity entity : moved) {
      if (const std::string_view refusal = GetEntityMoveRefusal(context, entity, newParent); !refusal.empty()) {
         return refusal;
      }
   }
   // They are where they would go if each already comes after the one it would be placed after.
   Entity previous = FindPreviousSibling(scene, moved, newParent, nextSibling);
   for (const Entity entity : moved) {
      const Hierarchy& hierarchy = scene.Get<const Hierarchy>(entity);
      if (hierarchy.Parent != newParent || hierarchy.PrevSibling != previous) {
         return {};
      }
      previous = entity;
   }
   return "Already there";
}


// Only the moved entities change: their descendants' Transforms are relative to them, so they come
// along without being touched, and the step needs a snapshot of each moved entity alone. Nor does it
// need their old and new siblings, which stay in order among themselves (see RestoreEntities). All are
// captured before any is moved, and again once all have been, as moving one changes what the others come
// after.
void
MoveEntities(EditorContext& context, const std::span<const Entity> entities, const Entity newParent, const Entity nextSibling) {
   PKZL_ASSERT(GetMoveRefusal(context, entities, newParent, nextSibling).empty(), "MoveEntities() needs a move GetMoveRefusal allows");
   Scene& scene = context.scene;
   PKZL_ASSERT(nextSibling.IsNull() || scene.GetParent(nextSibling) == newParent, "MoveEntities() needs a next sibling that is a child of the new parent, or none");
   const std::vector<Entity> moved = GetTopmostEntities(scene, entities);
   if (moved.empty()) {
      return;
   }
   const bool isReorder = std::ranges::all_of(moved, [&](const Entity entity) {
      return scene.GetParent(entity) == newParent;
   });
   SceneEdit edit{.description = std::format("{} {}", isReorder ? "Reorder" : "Reparent", GetEntitiesLabel(scene, moved)), .subjects = GetSubjects(context, moved)};
   for (const Entity entity : moved) {
      edit.changes.push_back({.before = CaptureEntity(scene, context.components, entity)});
   }
   Entity previous = FindPreviousSibling(scene, moved, newParent, nextSibling);
   for (const Entity entity : moved) {
      MoveUnderParent(context, entity, newParent, previous);
      previous = entity;
   }
   for (const auto [entity, change] : std::views::zip(moved, edit.changes)) {
      change.after = CaptureEntity(scene, context.components, entity);
   }
   context.history.Record(std::move(edit));
}

}
