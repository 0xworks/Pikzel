#pragma once

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Entity.h"

#include <entt/entity/registry.hpp>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <utility>

// A collection of entities and their components: a game level, an editor document, or a
// model being previewed.
//
// Scene is the engine's interface to the ECS. Underneath it is an EnTT registry, which
// stores each component type in its own sparse set (see docs/EcsStorage.md for why). The
// registry never leaves this class: callers see Entity handles and their own component
// types, so EnTT could be replaced without changing code that uses scenes. This header has
// to include EnTT, because the component functions are templates, but nothing in its
// interface exposes EnTT types.
//
// Scene owns the transform hierarchy (see Hierarchy in Components/Transform.h) and keeps its links
// consistent, which is why entities are created, re-parented and destroyed only through it.
//
// Threading: a Scene is not internally synchronised. Use it from one thread at a time.
// Adding or removing components, and creating or destroying entities, must not happen while
// an Each() over the affected components is running.
namespace Pikzel {

// Components that every entity has (see Components/Identity.h and Components/Transform.h). Scene adds them when it creates an
// entity, and they cannot be added again or removed.
template<typename T>
concept CoreComponent = std::same_as<std::remove_const_t<T>, Id> || std::same_as<std::remove_const_t<T>, Transform> || std::same_as<std::remove_const_t<T>, WorldTransform> || std::same_as<std::remove_const_t<T>, Hierarchy>;

// Components that only Scene may change, because it keeps other data consistent with them:
// the Id map, and the links on both sides of the hierarchy. Everyone else gets them as const.
template<typename T>
concept SceneManagedComponent = std::same_as<T, Id> || std::same_as<T, Hierarchy>;

class Scene {
public:
   // Ids are drawn from a generator seeded from std::random_device, so they differ between
   // runs, as they must for scenes created at different times to never share an Id.
   Scene();

   // Seeds the Id generator explicitly, so the same sequence of entity creations produces
   // the same Ids every time. For tests and reproducible tools, not for scenes that will be
   // saved alongside others.
   explicit Scene(uint64_t idSeed);

   // A scene owns its entities and components, so copying one would be expensive and is
   // rarely what is wanted. Moving is cheap. Entity handles stay valid in the moved-to scene.
   // The moved-from one can only be assigned to or destroyed.
   Scene(const Scene&) = delete;
   Scene& operator=(const Scene&) = delete;
   Scene(Scene&&) = default;
   Scene& operator=(Scene&&) = default;

   // Creates an entity with the core components: a new Id, an identity Transform and
   // WorldTransform, and a place in the hierarchy as the last child of parent (or as the last
   // root if parent is null). parent, if not null, must be valid.
   Entity CreateEntity(Entity parent = {});

   // As above, and also gives the entity a Name.
   Entity CreateEntity(std::string name, Entity parent = {});

   // Creates an entity with a given Id, for recreating entities that were saved. The Id
   // must not be zero, and must not belong to any entity already in the scene.
   Entity CreateEntityWithId(Id id, Entity parent = {});

   // Destroys the entity, and all of its descendants. Handles to any of them become invalid.
   void DestroyEntity(Entity entity);

   // Whether the handle refers to a live entity of this scene. False for null handles and
   // for handles to destroyed entities.
   bool IsValid(Entity entity) const;

   // The entity with the given Id, or null if there is none.
   Entity FindEntity(Id id) const;

   std::size_t GetEntityCount() const;

   // The entity whose raw handle (Entity::GetHandle) is handle, or null if no live entity has
   // it. For handles that went somewhere as plain numbers and came back, such as the entity
   // ids the renderer draws for picking. A handle includes the entity's version, so one kept
   // after its entity was destroyed does not find a new entity in the same slot.
   Entity FindEntityByHandle(uint32_t handle) const;

   // Attaches a component, constructed from args, and returns it. The entity must not have
   // one already. Aggregate components are easiest to pass whole:
   //    scene.Add<Light>(entity, Light{.Type = LightType::Spot, .Intensity = 500.0f});
   // (Light is in Components/Light.h.)
   //
   // A component type with no data members (a "tag", used only to mark entities so queries
   // can select them) is stored without any memory per entity, and Add returns nothing.
   template<typename T, typename... Args>
   decltype(auto) Add(const Entity entity, Args&&... args) {
      static_assert(!CoreComponent<T>, "Core components are added by CreateEntity");
      PKZL_CORE_ASSERT(IsValid(entity), "Add() needs a valid entity");
      PKZL_CORE_ASSERT(!Has<T>(entity), "The entity already has this component");
      return m_Registry.emplace<T>(ToEntt(entity), std::forward<Args>(args)...);
   }

   // Removes a component. The entity must have one.
   template<typename T>
   void Remove(const Entity entity) {
      static_assert(!CoreComponent<T>, "Core components cannot be removed");
      PKZL_CORE_ASSERT(IsValid(entity), "Remove() needs a valid entity");
      PKZL_CORE_ASSERT(Has<T>(entity), "The entity does not have this component");
      m_Registry.erase<T>(ToEntt(entity));
   }

   template<typename T>
   bool Has(const Entity entity) const {
      PKZL_CORE_ASSERT(IsValid(entity), "Has() needs a valid entity");
      return m_Registry.all_of<T>(ToEntt(entity));
   }

   // Returns a component, which the entity must have. The reference stays valid until a
   // component of the same type is added to or removed from any entity in the scene, since
   // either can move the type's storage.
   template<typename T>
   T& Get(const Entity entity) {
      static_assert(!SceneManagedComponent<T>, "Id and Hierarchy are changed only by Scene. Get them as const.");
      PKZL_CORE_ASSERT(IsValid(entity), "Get() needs a valid entity");
      PKZL_CORE_ASSERT(Has<std::remove_const_t<T>>(entity), "The entity does not have this component");
      return m_Registry.get<T>(ToEntt(entity));
   }

   template<typename T>
   const T& Get(const Entity entity) const {
      PKZL_CORE_ASSERT(IsValid(entity), "Get() needs a valid entity");
      PKZL_CORE_ASSERT(Has<std::remove_const_t<T>>(entity), "The entity does not have this component");
      return m_Registry.get<const std::remove_const_t<T>>(ToEntt(entity));
   }

   // Returns a component, or nullptr if the entity does not have one.
   template<typename T>
   T* TryGet(const Entity entity) {
      static_assert(!SceneManagedComponent<T>, "Id and Hierarchy are changed only by Scene. Get them as const.");
      PKZL_CORE_ASSERT(IsValid(entity), "TryGet() needs a valid entity");
      return m_Registry.try_get<T>(ToEntt(entity));
   }

   template<typename T>
   const T* TryGet(const Entity entity) const {
      PKZL_CORE_ASSERT(IsValid(entity), "TryGet() needs a valid entity");
      return m_Registry.try_get<const std::remove_const_t<T>>(ToEntt(entity));
   }

   // Calls func(entity, components...) for every entity that has all of Components, for
   // example:
   //    scene.Each<const MeshInstance, const WorldTransform>([&](Entity entity, const MeshInstance& mesh, const WorldTransform& world) { ... });
   //
   // Components listed as const are passed by const reference and the rest by mutable
   // reference. That makes the list a statement of what the loop reads and what it writes,
   // which is what a job system will need to decide which loops can run at the same time
   // (see docs/EcsStorage.md). Tag components select entities but, having no data, are not
   // passed to func.
   //
   // The order of the entities is unspecified. func must not add or remove any of the
   // listed component types, or create or destroy entities.
   template<typename... Components, typename Func>
   void Each(Func&& func) {
      static_assert(sizeof...(Components) > 0, "Each() needs at least one component type");
      static_assert(!(SceneManagedComponent<Components> || ...), "Id and Hierarchy are changed only by Scene. List them as const.");
      m_Registry.view<Components...>().each([&func](const entt::entity entity, auto&... components) {
         func(FromEntt(entity), components...);
      });
   }

   template<typename... Components, typename Func>
   void Each(Func&& func) const {
      static_assert(sizeof...(Components) > 0, "Each() needs at least one component type");
      static_assert((std::is_const_v<Components> && ...), "Each() on a const Scene can only read components: list them as const");
      m_Registry.view<Components...>().each([&func](const entt::entity entity, auto&... components) {
         func(FromEntt(entity), components...);
      });
   }

   // Makes child the last child of parent, or the last root if parent is null. If parent is its
   // parent already, it keeps its place among its siblings. The child keeps its
   // Transform, which is now relative to the new parent, so it moves in the world if the old
   // and new parents differ in placement. To keep its place in the world instead, set its
   // Transform to RelativeTransform(ComputeWorldTransform(child), the new parent's world
   // transform, ...) as well. Moving it into its own subtree is a programmer
   // error, as that would make the hierarchy a cycle.
   void SetParent(Entity child, Entity parent);

   // As SetParent, but puts child just after previousSibling, which must be another child of parent
   // (or another root if parent is null), or first if previousSibling is null. With child's own parent, it
   // only changes the order.
   void PlaceChild(Entity child, Entity parent, Entity previousSibling);

   // The entity's parent, or null for a root.
   Entity GetParent(Entity entity) const;

   // Whether ancestor is entity's parent, its parent's parent, and so on. An entity is not
   // its own ancestor.
   bool IsAncestorOf(Entity ancestor, Entity entity) const;

   // Calls func(child) for each child of parent, in order. func must not change the
   // hierarchy.
   template<std::invocable<Entity> Func>
   void ForEachChild(const Entity parent, Func&& func) const {
      ForEachSibling(Get<Hierarchy>(parent).FirstChild, func);
   }

   // Calls func(root) for each entity without a parent, in order. func must not change the
   // hierarchy.
   template<std::invocable<Entity> Func>
   void ForEachRoot(Func&& func) const {
      ForEachSibling(m_FirstRoot, func);
   }

   // Computes every entity's WorldTransform from the Transforms of it and its ancestors, and
   // the joints of those attached to joints (see Socket). Call it after changing Transforms or
   // the hierarchy, and before anything reads WorldTransform.
   void UpdateWorldTransforms();

   // The entity's world transform, computed now from the Transforms of it and its ancestors
   // (see CombineTransforms). Unlike WorldTransform, it reflects changes made since the last
   // UpdateWorldTransforms, which is what code that edits transforms part way through a frame
   // (an editor gizmo, say) needs. It walks up the hierarchy, so it costs one combination per
   // ancestor: for single entities, not for updating a whole scene.
   //
   // Returned as a Transform rather than a matrix so that it can be edited in world space and
   // turned back into a local Transform exactly, with RelativeTransform.
   Transform ComputeWorldTransform(Entity entity) const;

   // As ComputeWorldTransform, as a matrix: the same as WorldTransform after an update.
   rtm::matrix3x4f ComputeWorldMatrix(Entity entity) const;

   // The world transform that the entity's Transform is relative to: its parent's world
   // transform, through the joint it is attached to if it has a Socket, or the identity for a
   // root. Code that places an entity in world space (a gizmo, say) turns the result back into
   // its Transform with RelativeTransform(world, ComputeParentWorldTransform(entity), ...).
   Transform ComputeParentWorldTransform(Entity entity) const;

private:
   static entt::entity ToEntt(const Entity entity) {
      return static_cast<entt::entity>(entity.m_Handle);
   }

   static Entity FromEntt(const entt::entity entity) {
      static_assert(std::same_as<std::underlying_type_t<entt::entity>, uint32_t>, "Entity holds EnTT's identifier as a uint32_t");
      static_assert(static_cast<uint32_t>(static_cast<entt::entity>(entt::null)) == Entity::s_NullHandle, "Entity's null value must match EnTT's");
      return Entity{static_cast<uint32_t>(entity)};
   }

   // The transform a child's Transform is relative to, given its parent's world transform: the
   // same, or, for a child attached to a joint, the joint's transform combined with it.
   Transform ToChildSpace(Entity child, const Transform& parentWorld) const;

   // Creates an entity with the core components and registers its Id.
   Entity CreateEntityInternal(Id id, Entity parent);

   // Returns a new Id: random, non-zero and not used by any entity in the scene.
   Id GenerateId();

   // Calls func for first and each sibling after it.
   template<typename Func>
   void ForEachSibling(const Entity first, Func& func) const {
      Entity sibling = first;
      while (!sibling.IsNull()) {
         const Entity next = Get<Hierarchy>(sibling).NextSibling;
         func(sibling);
         sibling = next;
      }
   }

   // The last child of parent, or the last root if parent is null. Null if there are none.
   Entity GetLastChild(Entity parent) const;

   // Links child into the hierarchy under parent (or as a root), just after previousSibling or, if
   // that is null, first. child must currently be unlinked.
   void Link(Entity child, Entity parent, Entity previousSibling);

   // Removes child from its parent's list of children, or from the list of roots, leaving it in
   // neither. Its own children stay attached to it.
   void Unlink(Entity child);

   // The only mutable access to Hierarchy.
   Hierarchy& GetHierarchy(Entity entity);

private:
   entt::registry m_Registry;

   // The reverse of each entity's Id component, so that FindEntity does not have to search.
   // Kept in step by CreateEntityInternal and DestroyEntity. Its size is the entity count.
   std::unordered_map<Id, Entity> m_EntitiesById;

   // The ends of the list of roots. A parent has no link to its last child, but the last root is
   // worth one: a scene can have thousands of roots, and loading one creates every entity as a root
   // first.
   Entity m_FirstRoot;
   Entity m_LastRoot;

   std::mt19937_64 m_IdGenerator;
};

}
