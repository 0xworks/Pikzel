#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <rtm/types.h>

#include <optional>
#include <vector>

namespace Pikzel {

// A skeleton in the scene, and its current pose. It goes on the entity the skeleton hangs
// from, and poses every skinned mesh bound to that skeleton that is the entity itself or
// below it in the hierarchy.
//
// The skeleton's joints are not entities. The pose is the source of truth: it lives here,
// and is read directly by whatever needs it (the renderer, to skin meshes and draw the
// skeleton). Joints as entities would put every joint of every character through the
// transform hierarchy each frame, and send the pose through the ECS on its way to the GPU
// (see docs/Animation.md).
//
// The pose is in the space of the skeleton's model: the space of its root joint's parent,
// which is this component's entity. In a model that is often a node such as "Armature",
// carrying the exporter's change of axes and units, and the skeleton must be placed relative
// to it exactly as it was in the model, or the character would lie on its back at a hundred
// times its size.
//
// A skeleton is posed apart from what animates it. Each update, the AnimationSystem puts
// every SkeletonPose in its skeleton's rest pose, and an Animator at or above it then plays a
// clip over that (see Animator). Without an Animator the skeleton stands in its rest pose,
// and its meshes are still drawn. Ragdolls write the same pose once physics has moved the limbs
// (see Scene/RagdollSystem.h).
//
// Procedural animation (a script's own simulation, say) poses joints through JointOverrides
// rather than ModelPose. Gameplay runs before animation (see Scene/World.h), so a joint written
// straight into ModelPose by gameplay would be overwritten by the rest pose and the clip a moment
// later. An override is kept instead, and the AnimationSystem sets it over the pose once it has
// posed the skeleton, every update, until it is cleared. Overrides are in model space, like
// ModelPose; a joint that is not overridden keeps its place relative to its parent in the
// animated pose, so it follows an overridden parent, as a hand follows an arm that is turned.
// Being set after animation and before physics, overrides are what a ragdoll follows while it is
// animated, and what foot placement adjusts; a simulated ragdoll replaces them, as it replaces
// the animated pose.
//
// Skeleton is set when a model is instantiated, from the skeleton its skinned meshes are
// bound to, rather than chosen by hand, and kept so that the character goes on working if
// its meshes are swapped for others bound to the same skeleton.
struct SkeletonPose {
   AssetId Skeleton;

   // Runtime state, written by AnimationSystem::Update (and a simulated ragdoll's
   // RagdollSystem::UpdateAfterPhysics) and not saved.

   // Each joint's transform in the skeleton's model space (this entity's), in the current
   // pose: joint i of the skeleton named by PoseSkeleton. Empty until that skeleton has
   // loaded.
   std::vector<rtm::vqvf> ModelPose;
   // The skeleton ModelPose was made for. It differs from Skeleton for the moment between
   // Skeleton changing and the next update.
   AssetId PoseSkeleton;

   // Joints set by gameplay, in model space, which replace the animated pose's (see above): one
   // per joint of PoseSkeleton, empty for none, a joint without a value keeping its animated
   // place. Kept until cleared: the skeleton holds its procedural pose while the game is paused,
   // when gameplay does not run but the skeleton is still posed. The AnimationSystem clears them
   // if they no longer match the skeleton, and the World when play stops.
   std::vector<std::optional<rtm::vqvf>> JointOverrides;
};

}
