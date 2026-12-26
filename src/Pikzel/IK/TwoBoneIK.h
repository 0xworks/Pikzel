#pragma once

#include "Pikzel/IK/IKChain.h"

#include <rtm/types.h>

#include <optional>
#include <span>

// Two-bone IK: an arm or a leg reaching for a point, solved exactly.
//
// Three joints, A (shoulder or hip), B (elbow or knee) and C (wrist or ankle), and a target T
// for C. The bones have fixed lengths a = |AB| and b = |BC|; only the rotations of A and B
// change. With the distance d = |AT|, the triangle ABT has three known sides, and the law of
// cosines gives its angles:
//
//    cos(interior angle at B) = (a² + b² − d²) / (2ab)
//
//                B
//               / \            a = |AB|, b = |BC|
//            a /   \ b
//             /     \          d = |AT|, clamped to what the bones can span
//            A-------T
//                d
//
// The solve, in model space:
//
//  1. Bend B about the bend axis until the interior angle at B is the one above. A to C is now
//     exactly d.
//  2. Swing A by the shortest rotation that takes the direction AC onto AT. C is now on T.
//  3. Twist A about the line AT until B lies in the plane through A, T and the pole: the point
//     the elbow or knee should point towards. Without a pole the limb could reach T with its
//     elbow anywhere round that line; with none given, the swing keeps the bend the pose had,
//     which is usually what is wanted.
//
// The bend axis is the normal of the plane ABC as the pose has it, so a slightly bent arm keeps
// bending the way it was authored to. When the limb is straight, or folded shut, that plane does
// not exist, and the axis comes from the pole instead (the normal of the plane through the limb
// and the pole, signed so that B bends towards it), or failing that from the joint's own rest bend
// axis, which the caller works out from the skeleton's rest pose. These are the cases where
// careless solvers flip the elbow from one frame to the next.
//
// A target out of reach gives a straight limb pointing at it; one too close, a limb folded as far
// as its bones allow. The distance is clamped a hair short of both, so that the limb never locks
// perfectly straight, where the bend axis would be undefined.
namespace Pikzel {

struct TwoBoneIKSettings {
   // Where C should go, in model space.
   rtm::vector4f target;
   // The point in model space the middle joint should bend towards, if any.
   std::optional<rtm::vector4f> pole;
   // The model space rotation C should end with, for a hand that must grip a handle the right
   // way round, applied after the solve by targetRotationWeight. None leaves C turned with the
   // limb, as it was relative to B.
   std::optional<rtm::quatf> targetRotation;
   float targetRotationWeight = 1.0f;
   // The axis B bends about when the limb is straight, or folded shut, and the pole does not say:
   // a unit vector in B's own frame (turned by B's model space rotation to use it). None picks
   // one perpendicular to the limb.
   std::optional<rtm::vector4f> restBendAxis;
};

// Solves the chain of exactly three joints (A, B, C, each an ancestor of the next; see
// IKChain.h) in model space, in place. Leaves it as it is if a bone has no length (or
// is under 1e-7 long, too short to have a direction).
IKResult SolveTwoBoneIK(std::span<rtm::vqvf> chain, const TwoBoneIKSettings& settings);

}
