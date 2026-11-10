#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <string>
#include <vector>

namespace Pikzel {

class Scene;

// An event a clip passed in an update (see ClipEvent).
struct AnimationEvent {
   std::string name;
   // The clip it came from.
   AssetId clip;
};

// Plays a clip on a skeleton (a SkeletonPose). It goes on the entity that is the character:
// the one that root motion moves, and that tools and scripts look for. The skeleton it
// animates is found, not named (see FindAnimatedSkeleton): the SkeletonPose on the
// Animator's own entity, or else the first one below it that no other Animator is nearer to.
// When a model is placed in a scene (InstantiateModel), the Animator goes on the model's root
// entity, and its SkeletonPose on the entity the skeleton hangs from, below it.
//
// For now an Animator plays one clip, or leaves the skeleton in its rest pose if it has none.
// Animation graphs, which blend and choose between clips, come later (see
// docs/AnimationBrief.md).
//
// A clip with root motion plays in place, and the Animator's entity is moved by how far the
// clip moved instead: RootMotion, which AnimationSystem::ApplyRootMotion adds to its
// Transform (see Animation/RootMotion.h).
//
// Clip starts as the model's first clip for the skeleton, and can be changed.
struct Animator {
   // A clip made for the skeleton. Null for the rest pose.
   AssetId Clip;
   // 1 plays the clip as authored, 2 twice as fast, and a negative speed backwards.
   float Speed = 1.0f;
   bool IsLooping = true;

   // Runtime state, written by AnimationSystem::Update and not saved.

   // How far through the clip it is, from 0 (its start) to 1 (its end). Setting it moves the
   // clip there, as scrubbing a timeline does, without counting as playback.
   float Time = 0.0f;
   // Multiplies Speed, for tools to pause (0) or reverse (-1) playback without changing the
   // saved speed, as the editor's timeline does.
   float PlaybackRate = 1.0f;

   // How far the clip's root motion moved the character in the last update, in the space of
   // the skeleton's model (its SkeletonPose entity's). Identity for a clip without root
   // motion, a paused clip, or a time set directly.
   rtm::vqvf RootMotion = {rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)};
   // The events the clip passed in the last update, in the order it passed them. Cleared at
   // the start of each update; read them before the next.
   std::vector<AnimationEvent> Events;
};

// The entity whose SkeletonPose the Animator on animatorEntity plays: animatorEntity itself
// if it has one, or else the first entity below it with one, depth-first in child order,
// leaving out entities below another Animator, which animates those. Null if there is none.
//
// Found rather than saved as a reference, so that there is nothing to set up or to go stale:
// a character's Animator is above its skeleton, and that is all it needs.
Entity FindAnimatedSkeleton(const Scene& scene, Entity animatorEntity);

}
