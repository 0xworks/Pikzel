#pragma once

#include <rtm/types.h>

#include <span>

// Blending: combining two poses, or two steps of root motion, into one by a weight.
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
