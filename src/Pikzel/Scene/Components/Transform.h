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

// The transform from the entity's space to the scene's, given the entity's local Transform and
// its parent's world transform: how the hierarchy combines transforms.
//
// The parts are combined separately, rather than by multiplying matrices:
//
//    rotation    = local rotation, then parent rotation
//    scale       = local scale * parent scale, axis by axis
//    translation = local translation, scaled by the parent's scale, rotated by the parent's
//                  rotation, then offset by the parent's translation
//
// For most transforms this is the same as multiplying their matrices. It differs when the
// parent has non-uniform scale and the child is rotated relative to it. Multiplying matrices
// then stretches the child along the parent's axes, which are not the child's, and the result
// is shear: the child's axes are no longer perpendicular, a box becomes a parallelogram, and
// there is no Transform that describes the result, so it cannot be edited as one. Combining
// the parts instead applies the parent's scale along the child's own axes. The world
// transform is then always a Transform, with perpendicular axes, so the entity can be shown
// and edited in world space without loss (see RelativeTransform). A parent's scale still
// spreads its children out and sizes them; it just never skews them. Unreal Engine's
// FTransform combines transforms the same way, while Unity and Godot multiply matrices and
// allow shear.
//
// This is rtm::vqv_mul. When either scale has a negative component (a mirror), RTM combines
// through matrices instead, so that the mirror stays on the parent's axis where it was
// authored, then removes the scale. That matches multiplying matrices exactly when the
// parent's scale has the same size on every axis, as a mirrored copy usually does.
Transform CombineTransforms(const Transform& local, const Transform& parent);

// The inverse of CombineTransforms: the local Transform that, combined with parent, gives world.
// This is how something placed in world space (by a gizmo, a physics engine, or reparenting)
// is stored relative to its parent.
//
// Each part is undone separately, without inverting a matrix, so the result is exact, with
// no shear to approximate. Where an axis of the parent's scale is zero, nothing on that axis
// can be recovered (every child translation along it lands in the same place), and the
// translation and scale on that axis are taken from fallback, usually the entity's current
// Transform.
Transform RelativeTransform(const Transform& world, const Transform& parent, const Transform& fallback);

// The Transform's matrix, with row vectors: scale, then rotation, then translation.
rtm::matrix3x4f MatrixFromTransform(const Transform& transform);

// Splits an affine matrix (row vectors, as WorldTransform) into the Transform that makes it:
// the inverse of MatrixFromTransform.
//
// Not every affine matrix is a Transform. Scale applied before rotation can only stretch along
// the entity's own axes, so a Transform's matrix always has perpendicular axes. A matrix with
// shear (axes not perpendicular) has no exact Transform. The hierarchy never produces one
// (see CombineTransforms), but imported or hand-made matrices can. The closest Transform is
// returned instead: the axes' lengths are the scale, and the rotation is that of the axes
// after they are made perpendicular again (see the definition).
//
// A mirroring matrix (negative determinant) gets a negative X scale, since a rotation cannot
// mirror. The same mirror could equally be put on another axis, or on all three; the X axis
// is a convention. Axes of zero length are given a scale of zero, and do not contribute to
// the rotation.
Transform TransformFromMatrix(const rtm::matrix3x4f& matrix);

// The transform from the entity's local space to the scene's (world) space: its Transform
// combined with those of all its ancestors (see CombineTransforms). Kept as a matrix because
// that is what the renderer uses; it always has perpendicular axes, so it is also a Transform
// (Scene::ComputeWorldTransform gives that form).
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
// (CreateEntity, SetParent, PlaceChild and DestroyEntity). Everyone else reads them: Scene
// hands out Hierarchy only as const.
//
// Entities without a parent are roots. They are linked to each other as siblings are, so they
// have an order too; Scene holds the ends of their list (see Scene::ForEachRoot).
struct Hierarchy {
   Entity Parent;
   Entity FirstChild;
   Entity PrevSibling;
   Entity NextSibling;
};

}
