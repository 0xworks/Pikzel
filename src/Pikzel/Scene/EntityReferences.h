#pragma once

#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Entity.h"

#include <string_view>
#include <unordered_map>
#include <vector>

// References from one entity's components to other entities: a camera's target, a joint's
// connected body, the entities an Animator's graph follows.
//
// A component holds such a reference as the target's Id, never as an Entity handle, in a field
// with FieldHint::Entity (an Id, or an IdMap of them). A handle names a storage slot, which is
// only good for one run of the program and, within one run, for one life of the entity: undoing
// a deletion recreates the entity with its Id but perhaps in another slot. An Id stays the same
// through saving, loading, undo and play mode, so a reference held as one needs no fixing up
// when any of those recreate its target. The price is a lookup (Scene::FindEntity, a hash map)
// wherever the reference is followed, which systems that follow many each frame can cache.
//
// Most of the time, then, nothing needs to happen to references at all. These functions cover
// the two cases that do need something: finding references whose target is not in the scene
// (after loading a file, say), and pointing the references of copied entities at the copies.
// See "Entity references" in docs/Scene.md.
namespace Pikzel {

class Scene;

// Calls visit with each non-null entity reference in component, which is described by
// description: each Id field with FieldHint::Entity, each Id of an IdMap field with it, those in
// the elements of List fields, and any that the description's visitEntityReferences finds where
// fields cannot describe them (a Script's field values). visit may change the Id it is given.
void ForEachEntityReference(const ComponentDescription& description, void* component, const EntityReferenceVisitor& visit);

// A reference to an entity that is not in the scene.
struct UnresolvedEntityReference {
   // The entity whose component holds the reference.
   Entity entity;
   // The component's name, as registered.
   std::string_view component;
   Id target;
};

// The references in the scene's registered components whose target is not in the scene, in no
// particular order.
//
// One is not an error in itself. The target may have been deleted and be about to come back
// through undo, or the file it was saved in may have been merged by hand. So these are kept as
// they are, and code that follows a reference treats an Id it cannot find as no entity; this is
// how tools find them, to report them.
std::vector<UnresolvedEntityReference> FindUnresolvedEntityReferences(const Scene& scene, const ComponentRegistry& registry);

// Rewrites the references held by entity's registered components: each one whose target is a
// key of newIds is pointed at the corresponding value, and the rest are left as they are.
//
// Copying a set of entities uses it with a table from each original's Id to its copy's, so that
// references within the set point at the copies, and references outside it still point at the
// original targets (see InstantiateCopies in EntitySnapshot.h).
void RemapEntityReferences(Scene& scene, const ComponentRegistry& registry, Entity entity, const std::unordered_map<Id, Id>& newIds);

}
