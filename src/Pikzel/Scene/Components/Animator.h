#pragma once

#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace Pikzel {

class Scene;

enum class AnimationEventKind : uint8_t {
   // A clip passed one of its events (see ClipEvent).
   Clip,
   // A state machine began a transition into a state.
   StateEntered,
   // A state machine finished a transition out of a state.
   StateExited,
};

// Something the animation did in an update.
struct AnimationEvent {
   AnimationEventKind kind = AnimationEventKind::Clip;
   // The clip event's name, or the state's.
   std::string name;
   // The clip a clip event came from. Null for a state's events.
   AssetId clip;
   // For a state entered, how much of the update it has already played, in seconds of game time:
   // the whole update, or, if the state left played to its end first (an inertialized At End
   // transition), the rest of it. Gameplay that takes over from a move's root motion as the move
   // ends moves the character for this long, or it would stand still for the rest of the frame.
   // 0 for the other kinds.
   float timeInState = 0.0f;
};

// Plays a clip on a skeleton (a SkeletonPose). It goes on the entity that is the character:
// the one that root motion moves, and that tools and scripts look for. The skeleton it
// animates is found, not named (see FindAnimatedSkeleton): the SkeletonPose on the
// Animator's own entity, or else the first one below it that no other Animator is nearer to.
// When a model is placed in a scene (InstantiateModel), the Animator goes on the model's root
// entity, and its SkeletonPose on the entity the skeleton hangs from, below it.
//
// An Animator plays an animation graph (see Animation/AnimationNodes.h), or, for something as
// simple as a prop that only ever plays one clip, a single clip, with no graph to make. The graph
// takes precedence: with a Graph set, Clip, IsLooping and Time are not used, as the graph's own
// nodes say what plays and how. With neither, the skeleton stands in its rest pose.
//
// A clip with root motion plays in place, and the Animator's entity is moved by how far the
// clip moved instead: RootMotion, which AnimationSystem::ApplyRootMotion adds to its
// Transform (see Animation/RootMotion.h). With IsRootMotionApplied off, the clip still plays in
// place but the entity is not moved: something else moves the character (a gameplay system at a
// speed of its own, say), and the animation only shows it.
//
// Clip starts as the model's first clip for the skeleton, and can be changed.
struct Animator {
   // An animation graph whose clips were made for the skeleton. Null to play Clip instead.
   AssetId Graph;
   // A clip made for the skeleton, played when there is no Graph. Null for the rest pose.
   AssetId Clip;
   // 1 plays the clip as authored, 2 twice as fast, and a negative speed backwards. With a
   // graph, it scales the graph's time: every clip in it plays at its own speed times this.
   float Speed = 1.0f;
   bool IsLooping = true;
   // Whether the clips' root motion moves the entity (see above). Off for a character whose
   // movement is decided by gameplay rather than by its animation.
   bool IsRootMotionApplied = true;
   // Values for the graph's Float and Bool inputs, by name, set by the editor (and saved) or by
   // gameplay; a Bool as 1 or 0. An input not named here has the graph's default. Names the graph
   // does not have, because an input was renamed or removed, are kept, so that nothing is lost if
   // the change is undone, and ignored.
   std::map<std::string, float> Inputs;
   // Values for the graph's Vector3 and Quaternion inputs, by name, in the same way: a point in the
   // skeleton's model space for this character's IK to reach for, say. A Quaternion is kept as
   // set, and normalized when used.
   std::map<std::string, rtm::vector4f> Vector3Inputs;
   std::map<std::string, rtm::quatf> QuaternionInputs;
   // Clips for the graph's clip inputs, by name, in the same way: this character's walk, say,
   // for a locomotion graph that many characters share. A clip input not named here plays the
   // graph's default clip.
   std::map<std::string, AssetId> ClipInputs;
   // Entities for the graph's target inputs, by name, by their Ids: each target input follows its
   // entity, whose world transform the animation system reads each update and takes into the
   // skeleton's model space, for the graph's Target Transform nodes to give to IK nodes. A target
   // input not named here, or whose entity is gone, has no target, and the IK nodes reaching for
   // it do nothing.
   std::map<std::string, Id> Targets;
   // A ragdoll asset (see Physics/RagdollDefinition.h) whose joint limits the graph's CCD and
   // damped least squares IK nodes keep the character's joints within: usually the character's
   // own ragdoll, so that limits are authored once for physics and IK. Null for no limits.
   AssetId JointLimits;

   // Runtime state, written by AnimationSystem::Update and not saved.

   // The graph's trigger inputs to fire in the next update, by name: gameplay adds a "Jump" here
   // for the graph to see in that update and no other. Not saved, as a trigger is a moment, not
   // a setting. The update clears it once the graph has seen it.
   std::vector<std::string> Triggers;
   // Fixed world space transforms for the graph's target inputs, by name, set by gameplay for a
   // point that is no entity (a spot on a wall a hand reaches for). They take precedence over
   // Targets, as what gameplay asks for now. Not saved: they are gameplay's to keep.
   std::map<std::string, Transform> TargetTransforms;
   // Where the character should be when a warp window of each name ends, in world space, set by
   // gameplay before a move whose clip has warp windows (see Animation/MotionWarping.h): the top
   // of the wall measured for a climb, say. The transform is the Animator entity's, as it should
   // be at the window's end: its position, and which way it faces. Its scale is ignored. A
   // window with no target of its name plays as authored. Not saved, and not cleared by the
   // animation system: gameplay removes a target once the move is done with it.
   std::map<std::string, Transform> WarpTargets;

   // How far through the clip it is, from 0 (its start) to 1 (its end). Setting it moves the
   // clip there, as scrubbing a timeline does, without counting as playback. Not used with a
   // graph, whose clips each keep their own time.
   float Time = 0.0f;
   // Multiplies Speed, for tools to pause (0) or reverse (-1) playback without changing the
   // saved speed, as the editor's clip viewer does.
   float PlaybackRate = 1.0f;

   // How far the clip's root motion moved the character in the last update, in the space of
   // the skeleton's model (its SkeletonPose entity's). Identity for a clip without root
   // motion, a paused clip, or a time set directly.
   rtm::vqvf RootMotion = {rtm::quat_identity(), rtm::vector_zero(), rtm::vector_set(1.0f)};
   // The events the clip, or graph, passed in the last update, in the order it passed them. Cleared at
   // the start of each update; read them before the next.
   std::vector<AnimationEvent> Events;
   // The curves of the pose made in the last update, blended as the pose was (see
   // Animation/Curves.h). FindCurveValue looks one up.
   CurveValues Curves;
};

// The entity whose SkeletonPose the Animator on animatorEntity plays: animatorEntity itself
// if it has one, or else the first entity below it with one, depth-first in child order,
// leaving out entities below another Animator, which animates those. Null if there is none.
//
// Found rather than saved as a reference, so that there is nothing to set up or to go stale:
// a character's Animator is above its skeleton, and that is all it needs.
Entity FindAnimatedSkeleton(const Scene& scene, Entity animatorEntity);

}
