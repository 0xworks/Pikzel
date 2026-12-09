#pragma once

#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/JointLimits.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <limits>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <vector>

// IK in animation graphs: the compiled form of an IK node, and the adapter that turns a skeleton
// and a pose into the chains the IK subsystem solves (see IK/IKChain.h).
//
// An IK node takes a pose and gives it back with one chain corrected, so it composes with
// everything else a graph does: after a state machine it corrects whatever state plays, inside a
// state only that state. Several IK nodes in a row run in order, each seeing the last one's result.
//
// Joints by name
// --------------
// A compiled IK node names its joints, as a bone mask does, and for the same reasons (see
// BoneMask.h): a re-exported skeleton may number its joints differently, and one graph plays on
// several skeletons of the same rig. Whoever plays the graph resolves the names against each
// skeleton once (ResolveIKChains), and keeps the result for as long as both last. The names are
// those of the skeleton the graph was authored against, and on a skeleton of another rig, named
// differently, each is found through the joint map from that one (see FindRetargetedJoint). A name the
// skeleton does not have, or joints that do not make a chain, leave the node out: its input pose
// passes through unchanged, as a bone mask leaves out joints a skeleton lacks, so the character
// keeps animating while the problem is fixed.
//
// Targets
// -------
// What a node reaches for are values in the graph's value slots, in the skeleton's model space: a
// position is three slots, a rotation four. They are written on the node, set through Vector3 and
// Quaternion graph inputs, or are the outputs of Target Transform nodes, which whoever plays the
// graph fills in from entities before evaluating it (see AnimationSystem), so that the graph never
// reads the scene. A Target Transform's outputs have values only while its target has an entity:
// a node whose position comes from one without is left out, and a rotation or pole from one
// without counts as unlinked.
namespace Pikzel {

class Skeleton;

// No value slot: an IK node's pole or target rotation that is not linked.
inline constexpr uint32_t NoValueSlot = std::numeric_limits<uint32_t>::max();

// Not an output of a Target Transform node.
inline constexpr uint32_t NoTarget = std::numeric_limits<uint32_t>::max();

// Where one of an IK node's values comes from: the first of its value slots (see
// CompiledAnimationGraph), and, for an output of a Target Transform node, which one (an index
// into CompiledAnimationGraph::GetTargetTransforms), as the value is there only while that
// node's target has an entity.
struct AnimationIKValue {
   uint32_t slot = NoValueSlot;
   uint32_t target = NoTarget;

   bool operator==(const AnimationIKValue&) const = default;
};

enum class IKSolverKind : uint8_t {
   TwoBone,
   Aim,
   Fabrik,
   Ccd,
   Dls,
};

// One IK node of a compiled graph, kept apart from the node as its joints vary in number.
struct AnimationIK {
   IKSolverKind solver = IKSolverKind::TwoBone;
   // The joints, by name, as the solver needs them:
   //  - Two-bone: the end joint, and optionally a middle joint, overriding the end's parent (for a
   //    rig with twist joints between them). The chain is the middle joint's parent, the middle
   //    joint and the end joint.
   //  - Aim: the chain's first and last joints, the same joint for one turning alone.
   //  - FABRIK, CCD and damped least squares: the chain's first and last joints.
   std::vector<std::string> joints;
   // The target position, always in slots, and the target rotation (Two-bone and damped least
   // squares only) and pole, which have NoValueSlot when they are not linked.
   AnimationIKValue position;
   AnimationIKValue rotation;
   AnimationIKValue pole;
   // Two-bone: the value slot (see CompiledAnimationGraph) of how far the end joint turns to the
   // target rotation, from 0 to 1. NoValueSlot for the other solvers.
   uint32_t targetRotationWeight = NoValueSlot;
   // Aim: the axis to point at the target, the axis to roll towards the pole, and the offset of
   // the ray from the last joint, in the last joint's own space.
   std::array<float, 3> aimAxis = {0.0f, 0.0f, 1.0f};
   std::array<float, 3> upAxis = {0.0f, 1.0f, 0.0f};
   std::array<float, 3> offset = {};
   // Aim: how far the ray may turn from the pose, in radians, measured about the first joint.
   float maxAngle = std::numbers::pi_v<float>;
   // Aim: each joint but the last turns by this share of what is left to turn; the last does the
   // rest.
   float chainWeight = 0.5f;
   // FABRIK, CCD and damped least squares.
   uint32_t iterations = 10;
   float tolerance = 0.001f;
   // CCD and damped least squares: the most a joint turns in one step, in radians.
   float maxStepAngle = std::numbers::pi_v<float>;
   // Damped least squares: lambda as a fraction of the chain's length, and how much the target
   // rotation counts against the target position (see IK/Dls.h).
   float damping = 0.05f;
   float rotationWeight = 1.0f;
   // CCD and damped least squares: whether the chain keeps within the joint limits whoever plays
   // the graph gives (see AnimationIKInputs::jointLimits).
   bool isLimited = true;

   bool operator==(const AnimationIK&) const = default;
};

// An IK node's joints resolved against one skeleton.
struct ResolvedIKChain {
   // The chain the solver moves (see IK/IKChain.h), root first. Empty if the node's joints could
   // not be resolved, which leaves the node out.
   std::vector<uint16_t> joints;
   // Two-bone: the axis the middle joint bends about in the rest pose, in its own space, for
   // when the posed limb is straight (see TwoBoneIK.h); none if the rest pose is straight too.
   std::optional<rtm::vector4f> restBendAxis;
   // Why the joints could not be resolved, for reporting. Empty if they were.
   std::string problem;
};

// Resolves each IK node's joints against the skeleton, one ResolvedIKChain per entry of iks. The
// names are those of the graph's own skeleton, which reference gives when the skeleton differs
// from it, so that each name is found through the joint map from one to the other (see
// FindRetargetedJoint).
std::vector<ResolvedIKChain> ResolveIKChains(std::span<const AnimationIK> iks, const Skeleton& skeleton, const ReferenceSkeleton& reference = {});

// What IK nodes need from whoever plays the graph, for one evaluation.
struct AnimationIKInputs {
   // One per IK node of the graph (CompiledAnimationGraph::GetIKs), from ResolveIKChains for the
   // skeleton being posed. Empty leaves every IK node out.
   std::span<const ResolvedIKChain> chains;
   // One per target input of the graph (CompiledAnimationGraph::GetTargetInputs), in the
   // skeleton's model space, or nothing for one with no entity. Empty gives every target input
   // none. Target Transform nodes give their position and rotation.
   std::span<const std::optional<rtm::vqvf>> targets;
   // One per joint of the skeleton being posed, or empty for none: how far each may turn, which
   // CCD and damped least squares nodes keep within (unless their isLimited is off). Each limit
   // is relative to the joint's parent in the skeleton (see IK/JointLimits.h). A character's
   // limits come from a ragdoll asset (see MakeIKJointLimits in Scene/IKJointLimits.h).
   std::span<const IKJointLimit> jointLimits;
};

// What one IK node reaches for, in the skeleton's model space.
struct AnimationIKGoal {
   rtm::vector4f position;
   // Two-bone and damped least squares: the rotation the end joint takes, if any.
   std::optional<rtm::quatf> rotation;
   // Two-bone: how far the end joint turns to the rotation, from 0 to 1.
   float rotationWeight = 1.0f;
   std::optional<rtm::vector4f> pole;
};

// What ApplyIK works in while it solves, kept by the caller so that it allocates only once.
struct AnimationIKScratch {
   // The chain's model space transforms, before and as solved.
   std::vector<rtm::vqvf> transforms;
   // The chain's joints' limits and their parents' rotations (see IKChainLimits).
   std::vector<IKJointLimit> limits;
   std::vector<rtm::quatf> parentRotations;
};

// Solves the IK node's chain against the joint-local pose, in place, blending the result in by
// weight (see WriteChainToPose). jointLimits holds a limit per joint of the skeleton, or is empty
// for none; only CCD and damped least squares use them. chain must have been resolved for
// skeleton, and not be empty.
IKResult ApplyIK(const AnimationIK& ik, const ResolvedIKChain& chain, const Skeleton& skeleton, const AnimationIKGoal& goal, float weight, std::span<rtm::vqvf> pose, AnimationIKScratch& scratch, std::span<const IKJointLimit> jointLimits = {});

}
