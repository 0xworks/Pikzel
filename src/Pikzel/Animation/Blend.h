#pragma once

#include <rtm/types.h>

#include <span>

// Blending: combining two poses, or two steps of root motion, into one by a weight, and
// adding an additive pose to another.
//
// A weight of 0 gives the first input and 1 the second; in between, each part of each joint is
// interpolated on its own, as a clip interpolates between its frames (see SampleClip):
// translation and scale linearly, rotation by normalized linear interpolation (nlerp) along the
// shorter way round. Slerp would turn at an even rate as the weight changes, where nlerp turns a
// little faster in the middle, but blend weights are rarely moved at an even rate anyway, and
// nlerp is cheaper and, unlike slerp, gives the same result whatever order several poses are
// blended in. At the angles poses are blended across the difference cannot be seen.
//
// Poses are blended joint-local, joint by joint, rather than in model space. Blending local
// rotations keeps every bone its length and the hierarchy intact, where blending model space
// positions would pull bones apart; and it needs no pass up the hierarchy.
//
// Bone masks
// ----------
// A blend can be limited to some joints by a bone mask: a weight per joint, from 0 to 1, that
// scales the blend's weight for that joint, so that a layer of waving can be laid over a walk
// on the arm and shoulder only. The weights are per joint, rather than "this joint and every
// joint below it", so that a mask can take both arms but not the spine between them, and can
// fade in along a chain (spine 0.3, 0.6, then 1 at the chest) rather than starting with a
// crease. A mask is authored as weights by joint name (see BoneMask.h) and resolved to one
// weight per joint of a skeleton before it is used here.
//
// Additive poses
// --------------
// An additive pose holds, for each joint, a difference from a reference pose rather than a
// pose of its own: how far a lean, a breath or a flinch moves the joint from wherever it is.
// Adding it to any pose (the base) applies the same movement there, so one lean serves an
// idle, a walk and a run. Additive clips are made at import (see MakeAdditiveClip in Clip.h),
// by taking a reference pose out of every frame:
//
//    rotation:     d = a * inverse(r)      added as   d * base
//    translation:  d = a - r               added as   base + d
//    scale:        d = a / r               added as   base * d
//
// (a is the clip's value and r the reference's; quaternions are in the usual mathematical
// order, where d * base applies base, then d.) Applied at a weight w, the difference is scaled
// first: the rotation interpolated from no rotation towards d, the translation multiplied by
// w, the scale interpolated from 1 towards d. At w = 1, with the reference pose as the base,
// adding gives the clip back exactly.
//
// The rotation is applied in the joint's parent's space (d * base rather than base * d): the
// joint turns about the axes the difference was measured in, whichever way the base has it
// facing. This is the usual choice (Unreal's local-space additives work this way), and it
// keeps the formulas above the exact inverse of one another.
//
// A joint of an additive pose that holds no difference is at identity (no rotation, no
// translation, unit scale), which adds nothing. That is why an additive clip is sampled from
// identity rather than from the rest pose (see SampleClip).
namespace Pikzel {

// Weights within this of 0 or 1 count as exactly 0 or 1. A blend at such a weight does not use
// the input that would not visibly contribute, so that it is neither sampled nor played (see
// AnimationGraphInstance).
inline constexpr float NegligibleBlendWeight = 0.001f;

// Writes the blend of poses a and b by weight into result. All three must have the same number
// of joints. result may be a or b, to blend in place. weight is not clamped: blend weights
// outside [0, 1] extrapolate, which a caller may want, and clamping is the caller's choice.
//
// Throws std::invalid_argument if the poses differ in length.
void BlendPoses(std::span<const rtm::vqvf> a, std::span<const rtm::vqvf> b, float weight, std::span<rtm::vqvf> result);

// As above, through a bone mask: each joint is blended by weight times its weight in mask. An
// empty mask is no mask, blending every joint by weight. A joint whose weight comes to 0 is
// copied from a unchanged.
//
// Throws std::invalid_argument if the poses differ in length, or the mask is neither empty nor
// of their length.
void BlendPoses(std::span<const rtm::vqvf> a, std::span<const rtm::vqvf> b, float weight, std::span<const float> mask, std::span<rtm::vqvf> result);

// Writes base with the additive pose added to it at weight (see "Additive poses" above),
// through a bone mask as for BlendPoses (empty for every joint), into result, which may be base
// or additive. weight is not clamped: above 1 exaggerates the difference, and below 0 turns it
// round.
//
// Throws std::invalid_argument if the poses differ in length, or the mask is neither empty nor
// of their length.
void ApplyAdditive(std::span<const rtm::vqvf> base, std::span<const rtm::vqvf> additive, float weight, std::span<const float> mask, std::span<rtm::vqvf> result);

// The blend of two steps of root motion (see RootMotion.h) by weight, which, unlike blending
// poses, keeps the character's speed.
//
// Interpolating two movements in different directions shortens the result: a step of 1 m
// forwards blended half and half with a step of 1 m to the side is a step of (0.5, 0.5), about
// 0.71 m. A character blending from walking forwards to strafing would slow down by almost a
// third halfway through, which is hard to notice in a test and obvious in play. So the
// direction and the distance are blended apart: the direction from the interpolated movement,
// the distance by interpolating the two distances. Halfway from forwards to the side is then
// 1 m along the diagonal.
//
// Rotation is blended as in BlendPoses. Root motion has no scale, and the result has unit scale.
// Two movements that cancel (equal and opposite, at half weight) give no movement, as there is
// no direction to keep.
rtm::vqvf BlendRootMotion(const rtm::vqvf& a, const rtm::vqvf& b, float weight);

}
