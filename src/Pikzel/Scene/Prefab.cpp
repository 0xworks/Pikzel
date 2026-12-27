#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/EntityReferences.h"
#include "Pikzel/Scene/EntitySnapshot.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <exception>
#include <format>
#include <optional>
#include <ranges>
#include <stdexcept>
#include <string>
#include <typeinfo>
#include <unordered_set>
#include <utility>

namespace Pikzel {

namespace {

// PrefabInstance and PrefabSource describe how entities relate to a prefab, so they are never
// copied from a prefab to an instance, compared, or written into a prefab.
bool
IsPrefabComponent(const ComponentDescription& description) {
   return description.type == typeid(PrefabInstance) || description.type == typeid(PrefabSource);
}


// The entities of one instance, other than its root, by how they relate to the prefab.
struct InstanceEntities {
   // Each prefab entity's entity in the instance.
   std::unordered_map<Id, Entity> bySource;
   // Every entity added in the instance, parents first, and the highest of them: those whose
   // parent is not added too.
   std::vector<Entity> added;
   std::vector<Entity> addedRoots;
   // The roots of other instances placed in this one. Their entities belong to them, and are not
   // looked at: an instance stops where another starts.
   std::vector<Entity> nestedRoots;
   // Entities whose PrefabSource is already taken by another entity of the instance, as when an
   // entity of an instance is duplicated within it. They are treated as added.
   std::vector<Entity> duplicates;
};


std::vector<Entity>
GetChildren(const Scene& scene, const Entity parent) {
   std::vector<Entity> children;
   scene.ForEachChild(parent, [&children](const Entity child) {
      children.push_back(child);
   });
   return children;
}


InstanceEntities
MapInstance(const Scene& scene, const Entity root) {
   InstanceEntities instance;
   // Depth first, parents first, as everywhere else. isAdded is whether an ancestor below the root
   // was added, which makes the entity part of what was added, whatever it holds.
   struct Item {
      Entity entity;
      bool isAdded = false;
   };
   std::vector<Item> stack;
   const std::vector<Entity> rootChildren = GetChildren(scene, root);
   for (const Entity child : rootChildren | std::views::reverse) {
      stack.push_back({child, false});
   }
   while (!stack.empty()) {
      const auto [entity, isUnderAdded] = stack.back();
      stack.pop_back();
      if (scene.Has<PrefabInstance>(entity)) {
         instance.nestedRoots.push_back(entity);
         continue;
      }
      bool isAdded = isUnderAdded;
      if (!isAdded) {
         if (const PrefabSource* source = scene.TryGet<PrefabSource>(entity)) {
            if (!instance.bySource.emplace(source->Entity, entity).second) {
               instance.duplicates.push_back(entity);
               isAdded = true;
            }
         } else {
            isAdded = true;
         }
         if (isAdded) {
            instance.addedRoots.push_back(entity);
         }
      }
      if (isAdded) {
         instance.added.push_back(entity);
      }
      const std::vector<Entity> children = GetChildren(scene, entity);
      for (const Entity child : children | std::views::reverse) {
         stack.push_back({child, isAdded});
      }
   }
   return instance;
}


// One prefab entity, as the instance would have it if it had changed nothing.
struct ExpectedEntity {
   Id source;
   // Zero for the prefab's root.
   Id sourceParent;
   // In ExpectedInstance::scene, with the Id it has, or would be given, in the instance.
   Entity entity;
};

// What the prefab makes of the instance: every prefab entity, with the Ids the instance's
// entities have (or would be given), the prefab's components with references between its
// entities pointing at those Ids, and the instance root's Transform. Comparing the instance with
// it finds the overrides, and copying from it updates the instance. Built in a scene of its own
// because components are reached through scenes: that is what makes a prefab component's value,
// copied into the instance, and an instance component's value comparable without knowing their
// types.
struct ExpectedInstance {
   Scene scene{0};
   // In the prefab's order, parents first; the root first.
   std::vector<ExpectedEntity> entities;
};


ExpectedInstance
BuildExpected(const Scene& scene, const ComponentRegistry& registry, const Entity root, const InstanceEntities& instance, const Scene& prefab) {
   const std::vector<EntitySnapshot> snapshots = CaptureSubtree(prefab, registry, GetPrefabRoot(prefab));
   const Id rootId = scene.Get<const Id>(root);

   ExpectedInstance expected;
   expected.entities.reserve(snapshots.size());
   std::unordered_map<Id, Id> instanceIds;
   instanceIds.reserve(snapshots.size());
   for (const EntitySnapshot& snapshot : snapshots) {
      const bool isRoot = expected.entities.empty();
      Id id;
      if (isRoot) {
         // The root is the instance's root whatever its PrefabSource says, so an instance follows
         // its prefab even if the prefab's root was replaced.
         id = rootId;
      } else if (const auto found = instance.bySource.find(snapshot.id); found != instance.bySource.end()) {
         id = scene.Get<const Id>(found->second);
      } else {
         id = DeriveId(rootId, snapshot.id);
         if (!scene.FindEntity(id).IsNull()) {
            throw std::runtime_error(std::format("the Id {} for prefab entity {} in the instance {} belongs to another entity", id, snapshot.id, rootId));
         }
      }
      instanceIds.emplace(snapshot.id, id);

      const Entity parent = isRoot ? Entity{} : expected.scene.FindEntity(instanceIds.at(snapshot.parent));
      const Entity entity = expected.scene.CreateEntityWithId(id, parent);
      for (const ComponentSnapshot& component : snapshot.components) {
         if (!IsPrefabComponent(*component.description)) {
            component.description->assign(expected.scene, entity, component.value);
         }
      }
      expected.entities.push_back({.source = snapshot.id, .sourceParent = isRoot ? Id{} : snapshot.parent, .entity = entity});
   }

   expected.scene.Get<Transform>(expected.entities.front().entity) = scene.Get<const Transform>(root);
   for (const ExpectedEntity& entity : expected.entities) {
      RemapEntityReferences(expected.scene, registry, entity.entity, instanceIds);
   }
   return expected;
}


// Fields are compared as they would be saved, which covers every field type with no case of its
// own here, and treats values that save the same (two empty lists, say) as the same.
bool
AreFieldsEqual(const FieldDescription& field, const void* a, const void* b) {
   const bool isAAbsent = IsFieldValueAbsent(field, a);
   const bool isBAbsent = IsFieldValueAbsent(field, b);
   if (isAAbsent || isBAbsent) {
      return isAAbsent == isBAbsent;
   }
   return WriteField(field, a, {}) == WriteField(field, b, {});
}


// A field's value, kept while the component it is in is replaced: empty for a value that is
// absent (see IsFieldValueAbsent), which saving cannot hold.
struct KeptField {
   const FieldDescription* field = nullptr;
   std::optional<Json> value;
};


void
RestoreField(const KeptField& kept, void* component) {
   if (kept.value) {
      ReadField(*kept.field, *kept.value, component, kept.field->name, {});
   } else if (kept.field->type == FieldType::OptionalFloat) {
      kept.field->Get<std::optional<float>>(component).reset();
   } else if (kept.field->type == FieldType::JsonObject) {
      kept.field->Get<std::string>(component).clear();
   }
}


// Sets entity's components to the expected ones, except those the record keeps as the instance's.
void
UpdateComponents(Scene& scene, const ComponentRegistry& registry, const PrefabInstance& record, const Id source, const Entity entity, const Scene& expected, const Entity expectedEntity, const bool isRoot) {
   for (const ComponentDescription& description : registry.GetComponents()) {
      if (IsPrefabComponent(description) || (isRoot && description.type == typeid(Transform))) {
         continue;
      }
      const auto isThisComponent = [&](const auto& entry) {
         return entry.Entity == source && entry.Component == description.name;
      };
      const bool canRemove = !description.isCore && description.has(scene, entity);
      if (std::ranges::any_of(record.RemovedComponents, isThisComponent)) {
         if (canRemove) {
            description.remove(scene, entity);
         }
         continue;
      }
      if (std::ranges::any_of(record.Overrides, [&](const PrefabOverride& entry) {
             return isThisComponent(entry) && entry.Field.empty();
          })) {
         continue;
      }
      const std::any value = description.copy(expected, expectedEntity);
      if (!value.has_value()) {
         if (canRemove) {
            description.remove(scene, entity);
         }
         continue;
      }

      std::vector<KeptField> kept;
      if (const void* current = description.tryGetConst(scene, entity)) {
         for (const PrefabOverride& entry : record.Overrides) {
            if (!isThisComponent(entry)) {
               continue;
            }
            const FieldDescription* field = description.FindField(entry.Field);
            if (field == nullptr || !field->settings.isSaved) {
               continue;
            }
            kept.push_back({.field = field, .value = IsFieldValueAbsent(*field, current) ? std::nullopt : std::optional(WriteField(*field, current, {}))});
         }
      }
      description.assign(scene, entity, value);
      void* updated = description.tryGet(scene, entity);
      for (const KeptField& field : kept) {
         RestoreField(field, updated);
      }
   }
}


// Puts the children of each entity made from the prefab in the prefab's order, given the entity made
// from each prefab entity. What the instance added among them (entities, and other instances) has no
// place in the prefab, so each keeps the one it has relative to the children made from the prefab: after
// the one it follows, whichever way that one moves, or at the start if it follows none.
void
OrderChildren(Scene& scene, const std::vector<ExpectedEntity>& prefabEntities, const std::unordered_map<Id, Entity>& made) {
   std::unordered_map<Entity, std::vector<Entity>> madeChildren;
   std::unordered_set<Entity> madeEntities;
   for (const ExpectedEntity& wanted : prefabEntities) {
      if (const auto found = made.find(wanted.source); found != made.end() && wanted.sourceParent.Value != 0) {
         madeChildren[made.at(wanted.sourceParent)].push_back(found->second);
         madeEntities.insert(found->second);
      }
   }

   for (const auto& [parent, ordered] : madeChildren) {
      // The added children, by the one made from the prefab that they follow: null at the start.
      std::unordered_map<Entity, std::vector<Entity>> followers;
      Entity followed;
      for (const Entity child : GetChildren(scene, parent)) {
         if (madeEntities.contains(child)) {
            followed = child;
         } else {
            followers[followed].push_back(child);
         }
      }

      Entity previous;
      const auto placeNext = [&](const Entity child) {
         scene.PlaceChild(child, parent, previous);
         previous = child;
      };
      std::ranges::for_each(followers[{}], placeNext);
      for (const Entity child : ordered) {
         placeNext(child);
         std::ranges::for_each(followers[child], placeNext);
      }
   }
}


// The instance's root and its entities, parents first, not including other instances placed in
// it.
std::vector<Entity>
CollectInstance(const Scene& scene, const Entity root) {
   std::vector<Entity> entities;
   std::vector<Entity> stack = {root};
   while (!stack.empty()) {
      const Entity entity = stack.back();
      stack.pop_back();
      if (entity != root && scene.Has<PrefabInstance>(entity)) {
         continue;
      }
      entities.push_back(entity);
      stack.append_range(GetChildren(scene, entity) | std::views::reverse);
   }
   return entities;
}

}


Entity
GetPrefabRoot(const Scene& prefab) {
   Entity root;
   std::size_t rootCount = 0;
   prefab.ForEachRoot([&](const Entity entity) {
      root = entity;
      ++rootCount;
   });
   if (rootCount != 1) {
      throw std::runtime_error(std::format("a prefab must have exactly one root entity, but this one has {}", rootCount));
   }
   return root;
}


Entity
InstantiatePrefab(Scene& scene, const ComponentRegistry& registry, const Scene& prefab, const AssetId prefabId, const Entity parent) {
   // An instance is made by making its root and updating it: the update creates every other
   // entity, as it would ones the prefab gained, so there is one way entities come from a prefab.
   const Entity prefabRoot = GetPrefabRoot(prefab);
   const Entity root = scene.CreateEntity(parent);
   scene.Get<Transform>(root) = prefab.Get<const Transform>(prefabRoot);
   scene.Add<PrefabInstance>(root, PrefabInstance{.Prefab = prefabId});
   scene.Add<PrefabSource>(root, PrefabSource{.Entity = prefab.Get<const Id>(prefabRoot)});
   UpdatePrefabInstance(scene, registry, root, prefab);
   return root;
}


Entity
FindPrefabInstanceRoot(const Scene& scene, Entity entity) {
   while (!entity.IsNull()) {
      if (scene.Has<PrefabInstance>(entity)) {
         return entity;
      }
      entity = scene.GetParent(entity);
   }
   return {};
}


std::vector<Entity>
FindPrefabInstances(const Scene& scene, const AssetId prefab) {
   std::vector<Entity> roots;
   scene.Each<const PrefabInstance>([&](const Entity entity, const PrefabInstance& instance) {
      if (prefab.IsNull() || instance.Prefab == prefab) {
         roots.push_back(entity);
      }
   });
   return roots;
}


bool
IsPrefabEntity(const Scene& scene, const Entity entity) {
   return scene.Has<PrefabSource>(entity);
}


PrefabInstance
FindPrefabOverrides(const Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab) {
   const InstanceEntities instance = MapInstance(scene, instanceRoot);
   const ExpectedInstance expected = BuildExpected(scene, registry, instanceRoot, instance, prefab);
   const PrefabInstance& record = scene.Get<const PrefabInstance>(instanceRoot);

   PrefabInstance recorded{.Prefab = record.Prefab};
   for (const PrefabOverride& entry : record.Overrides) {
      if (registry.Find(entry.Component) == nullptr) {
         recorded.Overrides.push_back(entry);
      }
   }
   for (const PrefabComponentRemoval& entry : record.RemovedComponents) {
      if (registry.Find(entry.Component) == nullptr) {
         recorded.RemovedComponents.push_back(entry);
      }
   }

   // A deleted entity's descendants went with it, so only the highest is recorded.
   std::unordered_set<Id> missing;
   for (const ExpectedEntity& wanted : expected.entities) {
      Entity entity = instanceRoot;
      if (wanted.sourceParent.Value != 0) {
         const auto found = instance.bySource.find(wanted.source);
         if (found == instance.bySource.end()) {
            if (!missing.contains(wanted.sourceParent)) {
               recorded.RemovedEntities.push_back({.Entity = wanted.source});
            }
            missing.insert(wanted.source);
            continue;
         }
         entity = found->second;
      }

      for (const ComponentDescription& description : registry.GetComponents()) {
         if (IsPrefabComponent(description)) {
            continue;
         }
         const void* expectedComponent = description.tryGetConst(expected.scene, wanted.entity);
         const void* component = description.tryGetConst(scene, entity);
         const std::string name(description.name);
         if (expectedComponent == nullptr && component == nullptr) {
            continue;
         }
         if (component == nullptr) {
            recorded.RemovedComponents.push_back({.Entity = wanted.source, .Component = name});
         } else if (expectedComponent == nullptr) {
            recorded.Overrides.push_back({.Entity = wanted.source, .Component = name});
         } else {
            for (const FieldDescription& field : description.fields) {
               if (field.settings.isSaved && !AreFieldsEqual(field, component, expectedComponent)) {
                  recorded.Overrides.push_back({.Entity = wanted.source, .Component = name, .Field = std::string(field.name)});
               }
            }
         }
      }
   }
   return recorded;
}


void
RecordPrefabOverrides(Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab) {
   PrefabInstance recorded = FindPrefabOverrides(scene, registry, instanceRoot, prefab);
   scene.Get<PrefabInstance>(instanceRoot) = std::move(recorded);
}


void
UpdatePrefabInstance(Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab) {
   const InstanceEntities instance = MapInstance(scene, instanceRoot);
   const ExpectedInstance expected = BuildExpected(scene, registry, instanceRoot, instance, prefab);
   const PrefabInstance record = scene.Get<const PrefabInstance>(instanceRoot);

   // A duplicated prefab entity is an added entity, from now on in its components too.
   for (const Entity duplicate : instance.duplicates) {
      scene.Remove<PrefabSource>(duplicate);
   }

   std::unordered_set<Id> removed;
   for (const PrefabEntityRemoval& entry : record.RemovedEntities) {
      removed.insert(entry.Entity);
   }

   // Parents first, so each entity's parent is in place before it, and an entity is skipped when
   // its parent was (removed, or below a removed one). Moving an entity under its parent cannot
   // make a cycle, for the reason RestoreScene gives: the parent's ancestors up to the root are
   // all in place already, and cannot include the entity.
   std::unordered_map<Id, Entity> made;
   for (const ExpectedEntity& wanted : expected.entities) {
      Entity entity = instanceRoot;
      const bool isRoot = wanted.sourceParent.Value == 0;
      if (!isRoot) {
         const auto parentFound = made.find(wanted.sourceParent);
         if (removed.contains(wanted.source) || parentFound == made.end()) {
            continue;
         }
         const Entity parent = parentFound->second;
         if (const auto found = instance.bySource.find(wanted.source); found != instance.bySource.end()) {
            entity = found->second;
            if (scene.GetParent(entity) != parent) {
               scene.SetParent(entity, parent);
            }
         } else {
            entity = scene.CreateEntityWithId(expected.scene.Get<const Id>(wanted.entity), parent);
            scene.Add<PrefabSource>(entity, PrefabSource{.Entity = wanted.source});
         }
      } else if (PrefabSource* rootSource = scene.TryGet<PrefabSource>(instanceRoot)) {
         rootSource->Entity = wanted.source;
      } else {
         scene.Add<PrefabSource>(instanceRoot, PrefabSource{.Entity = wanted.source});
      }
      made.emplace(wanted.source, entity);
      UpdateComponents(scene, registry, record, wanted.source, entity, expected.scene, wanted.entity, isRoot);
   }

   // Entities whose prefab entity is gone, or that the instance removed. Destroying one takes its
   // descendants, entities added below it included; none of the entities kept are among them,
   // since each was moved under a kept parent above.
   for (const auto& [source, entity] : instance.bySource) {
      const auto found = made.find(source);
      if ((found == made.end() || found->second != entity) && scene.IsValid(entity)) {
         scene.DestroyEntity(entity);
      }
   }
   OrderChildren(scene, expected.entities, made);
}


std::size_t
UpdatePrefabInstances(Scene& scene, const ComponentRegistry& registry, const PrefabLookup& lookup) {
   std::unordered_map<AssetId, const Scene*> prefabs;
   std::size_t updatedCount = 0;
   for (const Entity root : FindPrefabInstances(scene)) {
      // An instance placed in another goes if the entity it was below did.
      if (!scene.IsValid(root)) {
         continue;
      }
      const AssetId prefabId = scene.Get<const PrefabInstance>(root).Prefab;
      auto [found, isNew] = prefabs.try_emplace(prefabId, nullptr);
      if (isNew) {
         found->second = lookup(prefabId);
      }
      if (found->second == nullptr) {
         continue;
      }
      // One instance that cannot be updated leaves the rest of the scene usable.
      try {
         UpdatePrefabInstance(scene, registry, root, *found->second);
         ++updatedCount;
      } catch (const std::exception& e) {
         PKZL_CORE_LOG_WARN("Could not update the instance {} of prefab {}: {}", scene.Get<const Id>(root), prefabId, e.what());
      }
   }
   return updatedCount;
}


MadePrefab
MakePrefab(const Scene& scene, const ComponentRegistry& registry, const Entity entity) {
   MadePrefab made;
   const std::vector<EntitySnapshot> snapshots = CaptureSubtree(scene, registry, entity);
   const std::vector<Entity> copies = InstantiateCopies(made.prefab, registry, snapshots, {});
   for (std::size_t i = 0; i < copies.size(); ++i) {
      made.prefabIds.emplace(snapshots[i].id, made.prefab.Get<const Id>(copies[i]));
      if (made.prefab.Has<PrefabInstance>(copies[i])) {
         made.prefab.Remove<PrefabInstance>(copies[i]);
         ++made.unpackedInstanceCount;
      }
      if (made.prefab.Has<PrefabSource>(copies[i])) {
         made.prefab.Remove<PrefabSource>(copies[i]);
      }
   }
   made.prefab.Get<Transform>(copies.front()).Translation = rtm::vector_zero();
   made.prefab.UpdateWorldTransforms();
   return made;
}


void
ConvertToPrefabInstance(Scene& scene, const Entity entity, const MadePrefab& made, const AssetId prefabId) {
   std::vector<Entity> stack = {entity};
   while (!stack.empty()) {
      const Entity current = stack.back();
      stack.pop_back();
      stack.append_range(GetChildren(scene, current));
      if (current != entity && scene.Has<PrefabInstance>(current)) {
         scene.Remove<PrefabInstance>(current);
      }
      const Id source = made.prefabIds.at(scene.Get<const Id>(current));
      if (PrefabSource* existing = scene.TryGet<PrefabSource>(current)) {
         existing->Entity = source;
      } else {
         scene.Add<PrefabSource>(current, PrefabSource{.Entity = source});
      }
   }
   if (PrefabInstance* existing = scene.TryGet<PrefabInstance>(entity)) {
      *existing = PrefabInstance{.Prefab = prefabId};
   } else {
      scene.Add<PrefabInstance>(entity, PrefabInstance{.Prefab = prefabId});
   }
}


Scene
ApplyPrefabInstance(Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab) {
   const InstanceEntities instance = MapInstance(scene, instanceRoot);
   for (const Entity duplicate : instance.duplicates) {
      scene.Remove<PrefabSource>(duplicate);
   }
   const Entity prefabRoot = GetPrefabRoot(prefab);

   // Prefab entities keep their Ids in the prefab, so every other instance's entities, and their
   // overrides, still match them; added entities get new ones.
   Scene result;
   std::unordered_map<Id, Id> prefabIds;
   for (const Entity entity : CollectInstance(scene, instanceRoot)) {
      Entity parent;
      if (entity != instanceRoot) {
         parent = result.FindEntity(prefabIds.at(scene.Get<const Id>(scene.GetParent(entity))));
      }
      Entity copy;
      if (entity == instanceRoot) {
         copy = result.CreateEntityWithId(prefab.Get<const Id>(prefabRoot));
      } else if (const PrefabSource* source = scene.TryGet<PrefabSource>(entity); source != nullptr && instance.bySource.at(source->Entity) == entity) {
         copy = result.CreateEntityWithId(source->Entity, parent);
      } else {
         copy = result.CreateEntity(parent);
      }
      for (const ComponentSnapshot& component : CaptureEntity(scene, registry, entity).components) {
         if (!IsPrefabComponent(*component.description)) {
            component.description->assign(result, copy, component.value);
         }
      }
      prefabIds.emplace(scene.Get<const Id>(entity), result.Get<const Id>(copy));
   }

   const Entity resultRoot = result.FindEntity(prefab.Get<const Id>(prefabRoot));
   result.Get<Transform>(resultRoot) = prefab.Get<const Transform>(prefabRoot);
   for (const auto& [instanceId, prefabId] : prefabIds) {
      RemapEntityReferences(result, registry, result.FindEntity(prefabId), prefabIds);
   }
   result.UpdateWorldTransforms();

   // The instance now matches the new version exactly.
   for (const Entity added : instance.added) {
      scene.Add<PrefabSource>(added, PrefabSource{.Entity = prefabIds.at(scene.Get<const Id>(added))});
   }
   PrefabInstance& record = scene.Get<PrefabInstance>(instanceRoot);
   record = PrefabInstance{.Prefab = record.Prefab};
   return result;
}


void
RevertPrefabOverride(Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab, const Entity entity, const std::string_view component, const std::string_view field) {
   const PrefabSource* source = scene.TryGet<PrefabSource>(entity);
   if (source == nullptr) {
      return;
   }
   const Id sourceId = source->Entity;
   RecordPrefabOverrides(scene, registry, instanceRoot, prefab);
   PrefabInstance& record = scene.Get<PrefabInstance>(instanceRoot);
   std::erase_if(record.Overrides, [&](const PrefabOverride& entry) {
      return entry.Entity == sourceId && entry.Component == component && (field.empty() || entry.Field == field);
   });
   if (field.empty()) {
      std::erase_if(record.RemovedComponents, [&](const PrefabComponentRemoval& entry) {
         return entry.Entity == sourceId && entry.Component == component;
      });
   }
   UpdatePrefabInstance(scene, registry, instanceRoot, prefab);
}


void
RevertPrefabInstance(Scene& scene, const ComponentRegistry& registry, const Entity instanceRoot, const Scene& prefab) {
   const InstanceEntities instance = MapInstance(scene, instanceRoot);
   for (const Entity entity : instance.addedRoots) {
      scene.DestroyEntity(entity);
   }
   for (const Entity entity : instance.nestedRoots) {
      if (scene.IsValid(entity)) {
         scene.DestroyEntity(entity);
      }
   }
   PrefabInstance& record = scene.Get<PrefabInstance>(instanceRoot);
   record = PrefabInstance{.Prefab = record.Prefab};
   UpdatePrefabInstance(scene, registry, instanceRoot, prefab);
}

}
