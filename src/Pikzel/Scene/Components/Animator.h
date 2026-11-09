#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <rtm/types.h>

#include <vector>

namespace Pikzel {

// Poses a skeleton, and with it every skinned mesh bound to that skeleton that is the
// entity itself or below it in the hierarchy.
//
// The skeleton's joints are not entities. The pose is the source of truth: it lives here,
// is written by the AnimationSystem, and is read directly by whatever needs it (the
// renderer, to skin meshes and draw the skeleton). Joints as entities would put every joint
// of every character through the transform hierarchy each frame, and send the pose through
// the ECS on its way to the GPU (see docs/Animation.md).
//
// The entity's space is the skeleton's model space: the space of its root joint's parent.
// When a model is placed in a scene (InstantiateModel), the Animator goes on the entity of
// the node the skeleton hangs from, so the skeleton's root joint is placed relative to it
// exactly as it was in the model.
//
// Skeleton is the only saved field. It is set when a model is instantiated, from the
// skeleton its skinned meshes are bound to, rather than chosen by hand, and kept so that the
// character goes on working if its meshes are swapped for others bound to the same skeleton.
struct Animator {
   AssetId Skeleton;

   // Runtime state, written by AnimationSystem::Update and not saved.

   // Each joint's transform in the entity's space, in the current pose: joint i of the
   // skeleton named by PoseSkeleton. Empty until that skeleton has loaded.
   std::vector<rtm::vqvf> ModelPose;
   // The skeleton ModelPose was made for. It differs from Skeleton for the moment between
   // Skeleton changing and the next update.
   AssetId PoseSkeleton;
};

}
