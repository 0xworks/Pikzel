#pragma once

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <vector>

// Chains: the joints an IK solver moves, picked out of a skeleton's pose, and the conversions
// between the joint-local pose that animation blends and the model space that IK solves in.
//
// The IK subsystem depends on Core and RTM, and nothing else. It does not include the animation
// system, not even its Skeleton: a skeleton reaches it as two spans, each joint's parent and each
// joint's joint-local transform, so that IK can be used, studied and tested on its own (by a
// tool, or later by physics for a ragdoll's limbs). The parents follow the Skeleton's rule:
// parents come before children, parents[i] < i, and a root's parent is any value not less than
// its own index (the Skeleton's NoParent is the largest uint16_t, which always is).
//
// A chain is a list of joints, root first, each an ancestor of the next: a shoulder, an elbow, a
// wrist. Usually each is the parent of the next, but not always: a forearm twist joint between
// an elbow and a wrist is left out of a two-bone chain, and simply follows the elbow. Solvers
// move a chain rigidly, joint by joint, so whatever lies between two of its joints keeps its
// joint-local transform and is carried along, as everything below the chain is.
//
// Solving in model space
// ----------------------
// IK is geometry: "put the hand on this point" is a statement about positions, which are only
// comparable in one space. Animation, though, blends joint-local poses. So a solve is
//
//    1. ChainToModel: the chain's joints in model space, combining joint-local transforms down
//       from the root. Only the chain and its ancestors, not the whole pose: a few transforms.
//    2. A solver turns the joints in model space (see TwoBoneIK.h, AimIK.h, Fabrik.h).
//    3. WriteChainToPose: each joint's new model space rotation turned back into a joint-local
//       one, and blended with the pose's own by a weight.
//
// Solvers only ever rotate joints. Translations and scales stay as the pose had them, so a limb
// is never stretched or squashed. That holds whatever the scale of the skeleton: transforms are
// combined part by part (rtm::vqv_mul, as the scene's CombineTransforms), so a child's offset
// from its parent is scaled along the parent's own axes and then rotated, and turning the parent
// turns the offset without changing its length. Non-uniform scale on a chain is no problem for
// that reason, which a matrix hierarchy, where scale and rotation shear, could not say. Negative
// scale (a mirror) is the exception: RTM combines mirrored transforms through matrices, and the
// rotation written back is then not exact.
namespace Pikzel {

// What a solve achieved.
struct IKResult {
   // Whether the end of the chain reached the target (for an aim, whether the aim ray passes
   // through it), within the solver's tolerance. False for a target out of reach, past a limit,
   // or that the solver could do nothing with.
   bool isReached = false;
   // How far the end of the chain is from the target after the solve, at full weight, in model
   // space units: for an aim, the distance from the target to the aim ray.
   float error = 0.0f;
   // How many iterations an iterative solver took. 0 for the solvers with closed-form answers.
   uint32_t iterations = 0;
};

// Whether ancestor is joint's parent, or its parent's parent, and so on. A joint is not its own
// ancestor.
bool IsAncestor(std::span<const uint16_t> parents, uint16_t ancestor, uint16_t joint);

// Whether every joint is a joint of parents, and each is an ancestor of the next. A chain of one
// joint is a chain; an empty list is not.
bool IsChain(std::span<const uint16_t> parents, std::span<const uint16_t> joints);

// Every joint from first down to last, root first: last, its parent, and so on up to first,
// reversed. Empty if first is not last or an ancestor of it, or either is not a joint.
std::vector<uint16_t> FindChain(std::span<const uint16_t> parents, uint16_t first, uint16_t last);

// Writes each chain joint's transform in model space into model, one per joint of chain, from
// the joint-local pose: the first joint's by combining its ancestors' transforms down from the
// root, and each later one's by combining down from the joint before it. The result is exactly
// what converting the whole pose would give for those joints (LocalToModel in the animation
// system), as the same transforms are combined in the same order. chain must be a chain (see
// IsChain).
void ChainToModel(std::span<const uint16_t> parents, std::span<const rtm::vqvf> localPose, std::span<const uint16_t> chain, std::span<rtm::vqvf> model);

// Writes a solve back into the joint-local pose. before holds the chain's model space transforms
// as ChainToModel gave them, solved the same after a solver turned them; one each per joint of
// chain. Each chain joint is given the joint-local rotation that turns it as solved, relative to
// its parent as solved, blended from its rotation in the pose by weight (0 changes nothing, 1
// gives the solve), as BlendPoses blends rotations. Blending joint-local rotations rather than
// targets keeps the limb's shape on the way: blending the target instead would drag the hand
// along a straight line through the body. Translations and scales are left as they are.
//
// A chain joint's parent need not be the joint before it (see above). Its parent's solved
// rotation is then worked out from how far the solve turned the joint before it, which turned
// everything between them with it.
void WriteChainToPose(std::span<const uint16_t> chain, std::span<const rtm::vqvf> before, std::span<const rtm::vqvf> solved, float weight, std::span<rtm::vqvf> localPose);

// Writes a solve into a model space pose, for code that keeps only a pose's model space
// transforms (a post-process after animation, such as foot placement). before and solved are as
// for WriteChainToPose. Each chain joint takes its solved transform, and every other joint below
// the chain's first joint is carried rigidly with the nearest chain joint above it, as solvers
// turn joints (see RotateChain): toes with the ankle, a twist joint with the elbow above it. There
// is no weight: blend the goal instead, or the pose afterwards.
void ApplyChainToModelPose(std::span<const uint16_t> parents, std::span<const uint16_t> chain, std::span<const rtm::vqvf> before, std::span<const rtm::vqvf> solved, std::span<rtm::vqvf> modelPose);

// Turns chain[first] and every chain joint after it by rotation, in model space, about
// chain[first]'s position: rigidly, as turning a joint carries everything below it. This is the
// one way solvers move joints.
void RotateChain(std::span<rtm::vqvf> chain, std::size_t first, const rtm::quatf& rotation);

}
