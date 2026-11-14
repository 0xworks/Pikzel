#pragma once

#include "Pikzel/Scene/Components/Transform.h"

#include <string>

namespace Pikzel {

// Attaches an entity to a joint of the skeleton on its parent: a sword in a hand, a hat on a
// head, a light on a lantern carried by a character. The entity follows the joint as the
// skeleton is animated, and its Transform is its offset from the joint, in the joint's space.
//
// The skeleton is always the parent's (the SkeletonPose on the parent entity), so the
// hierarchy says what an entity is attached to, and the Socket only which joint. Godot's
// BoneAttachment3D and Unreal's sockets work the same way: attach to a parent, naming one of
// its bones. Moving an attached entity to another character of the same skeleton keeps its
// Transform, so it lands on the joint of the same name there, at the same offset; the editor
// carries it to a skeleton of another rig through the joint map (see RetargetAttachment).
//
// The joint is named, not numbered, for the same reasons as bone masks and IK nodes: a
// re-exported skeleton may number its joints differently, and the scene file stays readable.
//
// How it works. Scene puts the joint between the parent and the entity in the transform
// hierarchy: where an ordinary child's world transform combines its Transform with its
// parent's world transform, an attached entity's combines its Transform with JointTransform
// first (see Scene::ComputeParentWorldTransform). The AnimationSystem sets JointTransform at the
// end of each update, once every skeleton is posed, from the parent's pose. So the hierarchy
// does not need to know about skeletons, and everything that places entities through it (the
// renderer, picking, gizmos, IK targets) handles attached entities with no special case.
//
// A parent without a SkeletonPose, or whose skeleton has no joint of that name, leaves
// JointTransform the identity: the entity is placed as an ordinary child, and the missing
// joint is reported once. While the skeleton is loading, JointTransform keeps its last value.
struct Socket {
   std::string Joint;

   // Runtime state, written by AnimationSystem::Update and not saved.

   // The joint in the parent's space (its skeleton's model space), as last posed.
   Transform JointTransform;
};

}
