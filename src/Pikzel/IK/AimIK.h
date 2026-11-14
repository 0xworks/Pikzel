#pragma once

#include "Pikzel/IK/IKChain.h"

#include <rtm/types.h>

#include <numbers>
#include <optional>
#include <span>

// Aim IK: turning joints so that something they carry points at a target.
//
// At its simplest, one joint (a head, an eye, a turret) turns so that an axis of it points at the
// target: the shortest rotation from where the axis points now to the direction of the target, a
// look-at. Aim IK generalises that to a chain, turning a little at each joint (the spine, then the
// neck, then the head; or the spine and arms for a weapon) so that a ray carried by the last joint
// points at the target. Two things make it harder than turning one joint.
//
// Distribution. Each joint, from the root out, aims the ray as a whole, and takes only its weight's
// share of the turn that would need: the spine turns a little, and the joints after it do the
// rest, each with what remains. A last joint of weight 1 finishes the job.
//
// The offset. What should point at the target is often not a joint's axis but a ray from a point
// offset from it: a muzzle, an eye. When the ray does not pass through the joint, turning the
// joint until its axis points at the target leaves the ray parallel to that line, and the target
// missed by the offset. The right rotation puts the target on the ray, and is found from one
// observation: turning about the joint J moves every point of the ray on a sphere around J.
//
//             t                       The target t is at distance |t| from J. Of the points on
//            /                        the ray's line, q is the one ahead at that same distance:
//           /   q                     it lies on the sphere through t. Turning J by the shortest
//          /   /                      rotation from q onto t moves q to t, and with it the whole
//         /   /  ray                  ray, which then passes through the target.
//        /   /
//       J---p                         p, the point of the line nearest J, is at distance r. Then
//                                     q = p + sqrt(|t|² − r²) along the ray.
//
// A target nearer J than r cannot be put on the ray at all, as no point of the ray comes that
// close; the ray is then turned to pass as near it as it can (q = p). With no offset, p is J and
// q is simply |t| along the axis: the shortest rotation onto the target, the look-at.
//
// The maximum angle. A head turned 180° to look behind the character is a horror film, not a game.
// A maximum angle stops the turn short: if the first joint, turning alone, would have to turn the
// ray by more than the maximum to reach the target, the target is first moved round, about the
// first joint, to where the turn cut short would leave the ray pointing, and the chain aims at that
// instead. For a single joint this is exactly the turn stopped at the maximum. For a chain, whose
// joints turn about different points, the angle is measured about the first joint, which keeps it
// one simple setting, and the ray ends up very nearly that far round.
//
// Roll. Both leave the joint free to roll about the line to the target. Given a pole, a point in
// model space, each joint also rolls about that line until an up axis of the last joint points as
// nearly towards the pole as it can, as a camera's look-at uses an up direction. Rolling about the
// line from the joint to the target moves neither, so the target stays on the ray.
//
// ozz-animation's aim IK job is a well documented implementation of the same problem, offset
// included (https://guillaumeblanc.github.io/ozz-animation/). This is not a translation of it.
namespace Pikzel {

struct AimIKSettings {
   // What the ray should point at, in model space.
   rtm::vector4f target;
   // The ray, in the last joint's own space: from offset along aimAxis (a unit vector).
   rtm::vector4f aimAxis;
   rtm::vector4f offset;
   // An axis of the last joint (a unit vector in its own space) to roll towards the pole, if any.
   rtm::vector4f upAxis;
   std::optional<rtm::vector4f> pole;
   // The furthest the ray may turn from where the pose points it, in radians, measured about the
   // first joint. A target further round is followed only that far.
   float maxAngle = std::numbers::pi_v<float>;
};

// Solves the chain (see IKChain.h) in model space, in place. weights holds each joint's share
// of what is left to turn when its turn comes, from 0 to 1, one per joint of chain.
IKResult SolveAimIK(std::span<rtm::vqvf> chain, std::span<const float> weights, const AimIKSettings& settings);

}
