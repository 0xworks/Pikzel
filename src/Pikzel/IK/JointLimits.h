#pragma once

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <numbers>
#include <span>

// Joint limits: how far each joint of a chain may turn, for the solvers that can respect them
// (CCD and damped least squares; see Ccd.h and Dls.h).
//
// Swing and twist
// ---------------
// A joint's rotation is described relative to its rest rotation (its rotation relative to its
// parent in the skeleton's rest pose), as a rotation q in the joint's own frame:
//
//    local = rest · q       (q applied first: rtm::quat_mul(q, rest))
//
// and q is split into a twist, about the bone's own axis, then a swing, which moves that axis:
//
//    q = twist · swing      (rtm::quat_mul(twist, swing))
//
// The swing is about an axis perpendicular to the bone, so it is all of q that moves the bone's
// axis, and the twist all of q that does not. That is how anatomy describes a shoulder or a hip
// (how far the arm lifts, in any direction, and how far it rolls about itself), and how physics
// engines describe ragdoll joints, which is why ragdoll assets keep their limits this way (see
// Physics/RagdollDefinition.h), and IK can use the same numbers.
//
// The split is found without trigonometry. For a unit axis a and q = (v, w), the twist is the
// part of q about a, (a (v · a), w), normalized; the swing is what is left, conjugate(twist)
// applied before q. When q turns a by exactly half a turn the twist is undefined (any twist
// with that swing gives the same axis), and is taken as none.
//
// A ball joint limits the swing to a cone, of half angle coneAngle, and the twist to a range. The
// cone need not be centred on the bone's rest direction: a shoulder swings further forwards than
// backwards, so coneAxis, in the joint's frame, may move its centre (see RagdollJoint::coneAxis).
// Then the swing is measured from the cone's centre: q is first taken relative to the rotation S
// that turns the axis onto the cone's centre, m = q · conjugate(S), and m is split and clamped.
//
// A hinge (a knee, an elbow) turns about its axis alone: its swing is dropped, and its twist,
// the hinge's angle, clamped to a range.
//
// Clamping the swing and twist separately is not the nearest rotation within the limit in every
// case, but it is close, always lands inside, and leaves alone a rotation that is already inside,
// which is what an iterative solver needs: it clamps after every step, and the next step works
// from wherever the clamp left the joint.
namespace Pikzel {

// Four bytes, so that IKJointLimit, with its three 16-byte vectors and three floats, is 64 bytes
// with no padding.
enum class IKJointLimitType : uint32_t {
   // The joint turns freely.
   None,
   // Swing within a cone, twist within a range.
   Ball,
   // Turns about its axis within a range, and no other way.
   Hinge,
};

struct IKJointLimit {
   // The joint's rotation relative to its parent that the angles are measured from: its rest
   // rotation, usually.
   rtm::quatf restRotation = rtm::quat_identity();
   // The bone's twist axis (Ball) or the hinge's axle (Hinge): a unit vector in the joint's own
   // frame, turning with it.
   rtm::vector4f axis = rtm::vector_set(0.0f, 1.0f, 0.0f);
   // Ball: the centre of the cone, a unit vector in the joint's frame at rest, and its half angle,
   // from 0 to pi radians. The axis at rest must be within the cone.
   rtm::vector4f coneAxis = rtm::vector_set(0.0f, 1.0f, 0.0f);
   float coneAngle = std::numbers::pi_v<float>;
   // Ball: the twist's range; Hinge: the angle's, turning right-handed about the axis. Radians,
   // within half a turn either way.
   float lowerAngle = -std::numbers::pi_v<float>;
   float upperAngle = std::numbers::pi_v<float>;
   IKJointLimitType type = IKJointLimitType::None;
};

// A rotation split into its twist about an axis and the swing of that axis (see above):
// rotation = rtm::quat_mul(twist, swing).
struct SwingTwist {
   rtm::quatf swing;
   rtm::quatf twist;
};

// Splits rotation into a twist about axis (unit length) and a swing (see above).
SwingTwist DecomposeSwingTwist(const rtm::quatf& rotation, const rtm::vector4f& axis);

// A twist's angle about axis, in (-pi, pi].
float GetTwistAngle(const rtm::quatf& twist, const rtm::vector4f& axis);

// The joint-local rotation (relative to the joint's parent) nearest localRotation that the limit
// allows (see above). localRotation itself if it is within the limit, or the limit is None.
rtm::quatf ApplyJointLimit(const IKJointLimit& limit, const rtm::quatf& localRotation);

// The limits of a chain's joints for a solver, and what it needs to work out each joint's
// rotation relative to its parent as it turns the chain: one each per joint of the chain.
// Empty limits leave every joint free.
//
// A limit is about a joint's rotation relative to its parent, but a solver works in model space,
// on the chain alone. The chain's first joint's parent does not move during a solve; a later
// joint's parent is the joint before it in the chain, or a joint between them, which turns
// rigidly with that joint (see IKChain.h). So knowing each parent's model space rotation before
// the solve is enough to know it at every step: before, turned by however far the solve has
// turned the chain joint above it. ChainParentRotations gives them.
struct IKChainLimits {
   std::span<const IKJointLimit> joints;
   std::span<const rtm::quatf> parentRotations;
};

// Writes each chain joint's parent's model space rotation into parentRotations, from the
// joint-local pose and the chain's model space transforms (as ChainToModel gave them): one per
// joint of chain. A root's parent is model space itself, the identity.
void ChainParentRotations(std::span<const rtm::vqvf> localPose, std::span<const uint16_t> chain, std::span<const rtm::vqvf> model, std::span<rtm::quatf> parentRotations);

// Clamps chain[index] to its limit, if it has one, turning it and the joints after it rigidly
// (RotateChain), so that the joints after it keep their rotations relative to it. start holds the
// chain's model space transforms when the solve began, which with limits.parentRotations gives
// the parent's rotation now (see IKChainLimits). For solvers.
void ClampChainJoint(std::span<rtm::vqvf> chain, std::span<const rtm::vqvf> start, const IKChainLimits& limits, std::size_t index);

}
