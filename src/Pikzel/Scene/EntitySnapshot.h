#pragma once

#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Entity.h"

#include <any>
#include <span>
#include <vector>

// Copies of an entity's state that can be put back into a scene later.
//
// A snapshot holds an entity's Id, its parent's Id, and a copy of each of its components whose
// type is in the ComponentRegistry. Restoring one makes the scene match it again: the entity is
// recreated with the same Id if it no longer exists, moved back under its parent, and given
// exactly the registered components the snapshot holds, with their values. Components of
// unregistered types are left as they are, as are Id, Hierarchy and WorldTransform, which
// Scene manages or derives.
//
// Entities are named by Id, not by Entity handle, because a handle does not survive its entity
// being destroyed and recreated: the new entity may be given a different storage slot. The Id
// is the same, so anything holding snapshots (the editor's undo history, for one) can refer to
// an entity across any number of deletions and recreations.
//
// The copies are whole component values, held in std::any and made through the registry's
// copy and assign functions, so this works for any registered component without knowing its
// type. Copying whole components rather than individual fields keeps it simple, and components
// are small; it does mean that a snapshot of a component that refers to other data (a
// MeshInstance's mesh handle, say) refers to the same data when restored, which must still
// exist then.
namespace Pikzel {

class ComponentRegistry;
class Scene;
struct ComponentDescription;

struct ComponentSnapshot {
   // Points into the registry the snapshot was captured with, which must outlive it.
   const ComponentDescription* description = nullptr;
   std::any value;
};

struct EntitySnapshot {
   Id id;
   // Zero for a root entity.
   Id parent;
   // In the order the components are registered.
   std::vector<ComponentSnapshot> components;
};

// Captures entity, which must be valid.
EntitySnapshot CaptureEntity(const Scene& scene, const ComponentRegistry& registry, Entity entity);

// Captures entity and all of its descendants, parents before their children and children in
// sibling order: the order they can be restored in, since a parent must exist before its
// children can be recreated under it.
std::vector<EntitySnapshot> CaptureSubtree(const Scene& scene, const ComponentRegistry& registry, Entity entity);

// Makes the scene match snapshot, which must have been captured with the same registry, and
// returns the entity. The snapshot's parent, if it has one, must exist in the scene.
//
// An entity that is recreated, or moved to another parent, becomes its parent's last child,
// as the scene keeps no other record of sibling order. Restoring a whole subtree in the order
// CaptureSubtree returns therefore recreates it with its children in their original order.
Entity RestoreEntity(Scene& scene, const ComponentRegistry& registry, const EntitySnapshot& snapshot);

// Creates copies of the entities in snapshots, which must be in CaptureSubtree's order (each
// parent before its children) and captured with the same registry, and returns them in the
// same order. This is what duplicating, pasting and (later) instantiating prefabs need.
//
// Unlike RestoreEntity, it makes new entities, each with a fresh Id, and leaves the originals
// alone. A copy whose original's parent is also being copied goes under that parent's copy;
// the others (the roots of the copied subtrees) go under parent, or become roots if it is null.
//
// References between entities are rewritten as the copied set requires (see
// RemapEntityReferences): a reference to an entity in snapshots points at that entity's copy,
// so a copied joint connects to the copy of its body, not the original; a reference to anything
// else still points where it did, so a copied camera follows the same player. References to
// entities that are not in the scene stay as they are, unresolved.
std::vector<Entity> InstantiateCopies(Scene& scene, const ComponentRegistry& registry, std::span<const EntitySnapshot> snapshots, Entity parent);

// Captures every entity in the scene: each root followed by its subtree, in CaptureSubtree's
// order, so the result can be restored front to back.
std::vector<EntitySnapshot> CaptureScene(const Scene& scene, const ComponentRegistry& registry);

// Makes the whole scene match snapshots, which CaptureScene took with the same registry:
// restores every entity in them, then destroys every entity they do not mention.
//
// The scene is changed in place rather than rebuilt, so entities that still exist keep their
// Entity handles and their place in storage, and only what changed is created or destroyed.
// That is what lets the editor stop playing a scene without losing its selection, or the
// order its hierarchy panel lists entities in.
void RestoreScene(Scene& scene, const ComponentRegistry& registry, std::span<const EntitySnapshot> snapshots);

}
