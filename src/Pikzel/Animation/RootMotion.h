#pragma once

#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Playback.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <span>
#include <vector>

// Root motion: moving a character as a whole by the movement authored into its animation.
//
// A walk can be authored in place, with the game deciding how fast the character goes, or
// moving, with the animator deciding. Moving clips keep the feet planted: the character covers
// exactly the ground its stride does. But a moving clip played as it is drifts away from the
// character's entity and snaps back each time it loops. Root motion extraction fixes this by
// taking the movement out of one joint (the root, or the hips) and keeping it as a separate
// root track. The pose then plays in place relative to the entity, and the entity is moved by
// how far the root track moved in each update.
//
// Extraction happens at import (ExtractRootMotion), so the runtime only ever sees joint
// tracks and a root track. At runtime, GetRootMotion turns a step of playback into the
// movement the entity makes in that step.
//
// Transforms are combined with rtm::vqv_mul, in which the left transform is applied first:
// vqv_mul(local, parent) takes something from local space to its parent's. Root motion is
// always rotation and translation, with unit scale.
namespace Pikzel {

// Which part of the root joint's rotation becomes root motion.
enum class RootMotionRotation : uint8_t {
   // None: the joint keeps all of its rotation, and the character never turns.
   None,
   // Only turning about model space up (+y, glTF's up axis): the character turns as the clip
   // turns, and leaning or tilting stays in the pose. What most clips want.
   Yaw,
   // All of it, for clips such as a flip whose whole orientation should carry over.
   Full,
};

// Which parts of the root joint's movement become root motion. The rest stays in the pose.
//
// The axes are those of the space ExtractRootMotion is given. The importer gives it the
// model's axes (y up) even when the skeleton hangs from a node that turns it, such as an FBX
// "Armature" lying z-up (see ExtractClipRootMotion in PikzelAssetPipeline/ModelSplitter.cpp).
struct RootMotionMask {
   // The x, y and z of the joint's translation, in model space. The default takes horizontal
   // movement (x and z) and leaves the vertical in the pose, so that a walk's bob and a jump's
   // height stay where they are while the character moves across the ground.
   std::array<bool, 3> translationAxes = {true, false, true};
   RootMotionRotation rotation = RootMotionRotation::Yaw;

   bool operator==(const RootMotionMask&) const = default;
};

// Takes root motion out of a joint's frames, and returns the root track: where the character is
// at each frame, relative to where it was at the first.
//
// jointFrames is the joint's transform relative to its parent at each frame of a clip, and is
// changed to have the root motion removed. parentFrames is the parent's transform in model
// space at the same frames (identity for a root joint), and must be as long.
//
// The algorithm, for frame f, with M the joint's model space transform:
//
//    E[f] = the masked part of M[f]: its yaw (or none, or all of its rotation), and the chosen
//           axes of its translation
//    R[f] = inverse(E[0]) then E[f]    the root track: how far E has moved since the start
//    M[f] = M[f] then inverse(R[f])    the joint, relative to where the character now is
//
// Measuring from the first frame means the first frame's pose is unchanged: a character whose
// hips start a little forward of its origin keeps them there, rather than having them pulled
// back to it. The yaw of a rotation is its twist about the up axis: the quaternion's
// components along that axis, renormalized (a swing-twist decomposition).
std::vector<rtm::vqvf> ExtractRootMotion(std::span<rtm::vqvf> jointFrames, std::span<const rtm::vqvf> parentFrames, const RootMotionMask& mask);

// How far the character moves over a span of playback, in its own space at the span's start:
// the transform to apply before the entity's existing transform, so that "forwards" is
// wherever the character is facing. Identity for a clip with no root motion.
//
// The movement between two times a and b of the root track R is R[b] then inverse(R[a]),
// relative to where the character was at a. A span that loops is followed piece by piece:
//
//    forwards:   a to the end, then (loopCount - 1) whole clips, then the start to b
//    backwards:  a to the start, then (loopCount - 1) whole clips backwards, then the end to b
//
// using the root track at the clip's end, which is its last frame. A span with no movement,
// such as one starting where a scrub left the time, gives identity.
rtm::vqvf GetRootMotion(const Clip& clip, const PlaybackSpan& span);

// How fast the clip moves the character, on average, played once at its own speed: how far its
// root track goes from the clip's start to its end, divided by its duration, in the character's
// space at the start (so +z is forwards). Zero for a clip with no root motion, or no length.
//
// This is the speed to place the clip at in a blend space driven by the character's speed: there,
// playing it at full weight moves the character as fast as the gameplay asked for, and its feet
// keep to the ground. A clip that turns as it goes is averaged along the straight line from where
// it starts to where it ends, which is shorter than the path it walks.
rtm::vector4f GetRootMotionVelocity(const Clip& clip);

}
