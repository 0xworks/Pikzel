#pragma once

#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/JointLimits.h"

#include <rtm/types.h>

#include <cstdint>
#include <numbers>
#include <span>

// CCD, Cyclic Coordinate Descent (Wang and Chen, 1991; popularised for games by Chris Welman's
// thesis, 1993): a chain of any length turned towards a target one joint at a time.
//
//  1. Starting from the joint before the last, turn the joint by the shortest rotation that takes
//     the direction from it to the end of the chain onto the direction from it to the target.
//  2. Clamp the joint to its limit, if it has one (see JointLimits.h).
//  3. Move to the joint above, and repeat up to the root. That is one iteration.
//  4. Iterate until the end is within the tolerance of the target, or the iterations run out.
//
// Each step is the best a single joint can do on its own, and the whole is coordinate descent on
// the distance to the target, one joint (coordinate) at a time, cycling through them.
//
// Why CCD, beside FABRIK and two-bone IK
// --------------------------------------
// CCD turns joints, where FABRIK moves positions and only afterwards works out rotations. That
// makes limits easy: every step leaves a real rotation for one joint, which can be clamped at once,
// and the next step works from wherever the clamp left it, so the solve finds its way round a
// limit rather than ignoring it. FABRIK can only be bent into respecting limits, by reprojecting
// positions into cones on each pass. Each step is also cheap: one shortest arc per joint.
//
// The price is the shape. The joints nearest the end move first, and most, so an unlimited chain
// tends to curl at its tip and leave its root as it was, where FABRIK spreads the bend evenly.
// Limits help, as do two things here: a maximum angle per step (maxStepAngle), which stops the
// first joints swinging the whole way on the first iteration and shares the turn out over the
// iterations, and starting from the joint before the end (the end's own turn moves nothing). CCD
// converges slowly near the target, often needing more iterations than FABRIK for the same
// tolerance. For arms and legs, two-bone IK is exact, and cheaper still.
//
// Each solve starts from the chain as given, so the result depends only on its inputs.
namespace Pikzel {

struct CcdSettings {
   // Where the last joint should go, in model space.
   rtm::vector4f target;
   uint32_t maxIterations = 20;
   // How near the target the last joint must come to stop iterating, in model space units.
   float tolerance = 0.001f;
   // The most a joint turns in one step, in radians. Small values spread the turn along the
   // chain, at the cost of iterations.
   float maxStepAngle = std::numbers::pi_v<float>;
};

// Solves the chain of two or more joints (see IKChain.h) in model space, in place, keeping each
// joint within its limit, if limits are given (see IKChainLimits). Allocates only for chains
// longer than 32 joints, and only when they have limits.
IKResult SolveCcd(std::span<rtm::vqvf> chain, const CcdSettings& settings, const IKChainLimits& limits = {});

}
