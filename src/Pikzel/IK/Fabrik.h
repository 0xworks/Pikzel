#pragma once

#include "Pikzel/IK/IKChain.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>

// FABRIK, Forward And Backward Reaching IK (Aristidou and Lasenby, 2011): a chain of any length
// curved towards a target, solved by moving joint positions rather than turning angles.
//
//  1. Backward: put the last joint on the target, then walk towards the root, putting each joint
//     on the line to the joint after it, at its bone's length from it.
//  2. Forward: put the root back where it started, then walk out, putting each joint on the line
//     towards where it now is, at its bone's length from the joint before it.
//  3. Repeat until the last joint is within the tolerance of the target, or the iterations run
//     out.
//
// Each pass keeps every bone its length, and a reachable target is usually reached in a few
// iterations. A target further than the chain's whole length is detected before iterating, and
// gives a straight chain pointing at it, as two-bone IK does.
//
// Straight chains
// ---------------
// Both passes move joints along lines through other joints, so a straight chain whose target is on
// its own line, nearer than its reach, would stay on that line for ever: at best folding flat, and
// usually not reaching. Such a chain (or one already folded flat along the line) is bent into an
// arch before iterating. Nothing says which way, so it bends towards the first joint's own X axis,
// or its Y axis if the chain lies along X. That turns with the joint, so the chain does not flip
// from frame to frame as the character turns. A pose with a slight bend of its own, or a target a
// little to one side, chooses the way instead.
//
// From positions back to rotations
// --------------------------------
// A pose needs rotations, and a bone's new direction says nothing about how the bone is twisted
// about itself. So, for each joint from the root out, the joint is turned by the shortest rotation
// from the direction of its bone (towards the next joint) to the bone's solved direction. That
// keeps the pose's twist, which the animator authored, and turns each bone no more than it must.
// The order matters: turning a joint moves every joint after it, so each bone's direction is
// measured after the joints before it have been turned, by which time the bone starts exactly
// where the solve put it.
//
// FABRIK suits tails, tentacles and spines, where a smooth, stable curve towards a target matters
// more than an exact answer. For arms and legs, two-bone IK is exact and cheaper.
//
// Each solve starts from the chain as given, not from the last frame's solution, so the result
// depends on nothing but its inputs: scrubbing in the editor gives the same pose each time.
// Starting from the last solution (warm starting) would save iterations, if profiling shows they
// matter.
namespace Pikzel {

struct FabrikSettings {
   // Where the last joint should go, in model space.
   rtm::vector4f target;
   uint32_t maxIterations = 10;
   // How near the target the last joint must come to stop iterating, in model space units.
   float tolerance = 0.001f;
};

// Solves the chain of two or more joints (see IKChain.h) in model space, in place. Allocates
// only for chains longer than 32 joints.
IKResult SolveFabrik(std::span<rtm::vqvf> chain, const FabrikSettings& settings);

}
