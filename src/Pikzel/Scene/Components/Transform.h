#pragma once

#include "Pikzel/Scene/Entity.h"

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

// Components that place an entity in the scene: its local Transform, its place in the
// transform Hierarchy that the Transform is relative to, and the WorldTransform derived from
// both. All three are core components: every entity has them.
namespace Pikzel {

// The entity's transform relative to its parent, or to the scene if it has no parent.
//
// Kept as separate rotation, translation and scale rather than a matrix, because that is
// the form that animation, physics and editor gizmos work on: each changes one part at a
// time. The components mean the same as in NodeData::localTransform, and apply in the
// order scale, then rotation, then translation. The w components of Translation and Scale
// are unused.
struct Transform {
   rtm::vector4f Translation = rtm::vector_zero();
   rtm::quatf Rotation = rtm::quat_identity();
   rtm::vector4f Scale = rtm::vector_set(1.0f);
};

// The transform from the entity's local space to the scene's (world) space: its Transform
// combined with those of all its ancestors.
//
// Derived data. Scene::UpdateWorldTransforms computes it for every entity, and nothing else
// should write it. It is only up to date after that call: changing a Transform or the
// hierarchy does not update it immediately. Recomputing in one pass, rather than on every
// change, keeps changes cheap and gives a single place that a job system can later run in
// parallel.
//
// Uses RTM's row-vector convention, like the rest of the engine: a local point p is taken
// to world space with p * Matrix.
struct WorldTransform {
   rtm::matrix3x4f Matrix = rtm::matrix_identity();
};

// The entity's place in the transform hierarchy.
//
// The hierarchy is stored inside the components, as links between entities: each entity
// points at its parent, its first child and its previous and next siblings, so a parent's
// children form a doubly linked list. Compared with a list of children on each parent,
// every entity's Hierarchy is the same small size, with no heap allocation, and attaching,
// detaching or reordering a child changes a fixed number of links. Walking the children
// means following NextSibling from FirstChild.
//
// The links must stay consistent on both sides, so they are only ever changed by Scene
// (CreateEntity, SetParent and DestroyEntity). Everyone else reads them: Scene hands out
// Hierarchy only as const.
//
// Entities without a parent are roots. Roots are not linked to each other; they are found
// by querying for a null Parent.
struct Hierarchy {
   Entity Parent;
   Entity FirstChild;
   Entity PrevSibling;
   Entity NextSibling;
};

}
