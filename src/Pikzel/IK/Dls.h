#pragma once

#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/JointLimits.h"

#include <rtm/types.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Damped least squares: a chain turned towards several weighted goals at once, positions and
// rotations, by linearising it and stepping, a Jacobian method (Wampler, 1986; Nakamura and
// Hanafusa, 1986). Buss's "Introduction to Inverse Kinematics with Jacobian Transpose,
// Pseudoinverse and Damped Least Squares methods" (2004) is the clearest account.
//
// The Jacobian
// ------------
// Give every joint of the chain three small turns, about model space's x, y and z axes: the
// chain's angles θ, three per joint. Stack every goal's error into one vector e: for a position
// goal on a joint, the difference t − p between the target and where the joint is (three
// numbers); for a rotation goal, the rotation from where the joint is turned to where it should
// be, as an axis times an angle (three more). The Jacobian J is how e changes for a small change
// of θ: one column per angle, one row per error. Turning joint j by a small angle about a unit
// axis a moves a point p below it by a × (p − pⱼ), and turns everything below it about a, so
//
//    position rows, for a goal on a joint below j:     a × (p − pⱼ)
//    rotation rows, for a goal on j or a joint below:  a
//    zero for a goal on a joint above j, which j does not move.
//
// For small steps, Δe ≈ J Δθ, and the step that would remove the error is the solution of
// J Δθ = e. There are usually more angles than errors (a chain of four joints has twelve angles
// for one goal's three numbers), so there are many solutions, and the least squares one, the
// smallest Δθ, is the pseudoinverse's: Δθ = Jᵀ (J Jᵀ)⁻¹ e.
//
// Damping
// -------
// Near a singularity, a straight arm say, where no turn moves the hand along the arm, J Jᵀ is
// nearly singular and the pseudoinverse asks for enormous turns to achieve tiny movements: the
// arm thrashes. Damped least squares minimises ‖J Δθ − e‖² + λ² ‖Δθ‖² instead, trading a little
// accuracy for small steps, which gives
//
//    Δθ = Jᵀ (J Jᵀ + λ² I)⁻¹ e
//
// Damping cannot help at an exact singularity with the goal along the singular direction: a
// perfectly straight chain whose target lies on its own line, nearer than its length. There no
// turn moves the end towards the target at all, Jᵀ e = 0, and the step is zero: the solve stays
// put. Any bend gets it moving, and an animated pose is almost never exactly straight; two-bone IK
// meets the same problem, and solves it with the rest pose's bend (see TwoBoneIK.h).
//
// J Jᵀ + λ² I is symmetric and positive definite for any λ > 0, so it can always be solved, here
// by a Cholesky factorisation. It is only as large as the number of errors (three or six per
// goal), whatever the length of the chain. λ is the one setting: too small and the chain thrashes
// near singular poses, too large and it creeps towards the goals. It is given as a fraction of the
// chain's length (damping), so that one value suits a skeleton in metres and one in centimetres.
// For the same reason a rotation's error, an angle, is multiplied by the chain's length, making it
// the distance a point at the end of the chain would travel, comparable with a position's error.
//
// Weights
// -------
// Each goal has weights for its position and its rotation. Multiplying a goal's rows of J and e by
// the square root of its weight makes the least squares weigh its squared error by the weight, so
// goals that cannot all be met (a hand reaching while the elbow keeps clear of the body) are met
// in proportion. A goal on a joint in the middle of the chain is as easy as one on its end, which
// is something no other solver here can do.
//
// Each iteration takes one step, applied from the end of the chain towards its root, so that each
// joint turns about the pivot the Jacobian was worked out for (turning a joint moves the joints
// below it, never those above). A step is limited to maxStepAngle per joint, as the
// linearisation only holds for small turns, and then each joint is clamped to its limit, if it
// has one (see JointLimits.h). Clamping after a step is a projection: the next linearisation
// starts from inside the limits, and the solve slides along them.
//
// Against the other solvers
// -------------------------
// Two-bone IK is exact and cheap, for a limb of two bones and one goal. FABRIK and CCD each take
// one position goal for the end of a chain, and are cheap per iteration. Damped least squares
// costs more per iteration (building J, and solving a system as large as the goals' errors) and
// usually needs more iterations, as damping slows it near the goal, but it is the only one that
// takes several goals, rotations as well as positions, weighted against each other, and it spreads
// the turn smoothly along the chain rather than curling its end as CCD does. It is the road to
// full-body IK, where every goal (both hands, both feet, the head) pulls on one body.
//
// Each solve starts from the chain as given, so the result depends only on its inputs.
namespace Pikzel {

// One goal for a joint of the chain: a position, a rotation (in model space), or both.
struct IKConstraint {
   // The joint's index in the chain.
   std::size_t joint = 0;
   std::optional<rtm::vector4f> position;
   std::optional<rtm::quatf> rotation;
   float positionWeight = 1.0f;
   float rotationWeight = 1.0f;
};

struct DlsSettings {
   uint32_t maxIterations = 30;
   // How near every goal must be to stop iterating, in model space units: a position's distance,
   // or a rotation's angle times the chain's length (see "Damping" above).
   float tolerance = 0.001f;
   // λ, as a fraction of the chain's length.
   float damping = 0.05f;
   // The most a joint turns in one step, in radians.
   float maxStepAngle = 0.5f;
};

// Solves the chain of two or more joints (see IKChain.h) in model space, in place, towards the
// constraints, each on one of its joints, keeping each joint within its limit, if limits are given
// (see IKChainLimits). The result's error is the largest goal's error, as tolerance measures it.
// Allocates only for many constraints on long chains.
IKResult SolveDls(std::span<rtm::vqvf> chain, std::span<const IKConstraint> constraints, const DlsSettings& settings, const IKChainLimits& limits = {});

}
