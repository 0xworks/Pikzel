#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/AimIK.h"
#include "Pikzel/IK/Ccd.h"
#include "Pikzel/IK/Dls.h"
#include "Pikzel/IK/Fabrik.h"
#include "Pikzel/IK/TwoBoneIK.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <format>

namespace Pikzel {

// The IK subsystem takes a root's parent to be any value not below its own index, which the
// Skeleton's NoParent always is.
static_assert(NoParent == UINT16_MAX);

namespace {

// Finds a joint by name, through the reference skeleton if there is one (see
// FindRetargetedJoint), or says why it cannot.
std::optional<uint16_t>
FindNamedJoint(const Skeleton& skeleton, const ReferenceSkeleton& reference, const std::string& name, std::string& problem) {
   if (name.empty()) {
      problem = "No joint is named";
      return std::nullopt;
   }
   const std::optional<uint16_t> joint = FindRetargetedJoint(name, skeleton, reference);
   if (!joint) {
      problem = reference.skeleton != nullptr ? std::format("The skeleton has no joint '{}', and none that the graph's skeleton's joint of that name maps to", name) : std::format("The skeleton has no joint '{}'", name);
   }
   return joint;
}


rtm::vector4f
ToVector(const std::array<float, 3>& value) {
   return rtm::vector_set(value[0], value[1], value[2]);
}


// A unit axis, or fallback if the authored one has no length.
rtm::vector4f
ToAxis(const std::array<float, 3>& value, const rtm::vector4f& fallback) {
   return rtm::vector_normalize3(ToVector(value), fallback);
}


ResolvedIKChain
ResolveTwoBone(const AnimationIK& ik, const Skeleton& skeleton, const ReferenceSkeleton& reference) {
   ResolvedIKChain resolved;
   const std::span<const uint16_t> parents = skeleton.GetParents();
   const std::optional<uint16_t> end = FindNamedJoint(skeleton, reference, ik.joints.empty() ? std::string() : ik.joints[0], resolved.problem);
   if (!end) {
      return resolved;
   }
   std::optional<uint16_t> middle;
   if (ik.joints.size() > 1 && !ik.joints[1].empty()) {
      middle = FindNamedJoint(skeleton, reference, ik.joints[1], resolved.problem);
      if (!middle) {
         return resolved;
      }
      if (!IsAncestor(parents, *middle, *end)) {
         resolved.problem = std::format("The middle joint '{}' is not above the end joint '{}'", ik.joints[1], ik.joints[0]);
         return resolved;
      }
   } else if (parents[*end] != NoParent) {
      middle = parents[*end];
   }
   if (!middle || parents[*middle] == NoParent) {
      resolved.problem = std::format("The end joint '{}' needs two joints above it", ik.joints[0]);
      return resolved;
   }
   resolved.joints = {parents[*middle], *middle, *end};

   // The rest pose's bend, in the middle joint's own space, so that it turns with the joint.
   const std::span<const rtm::vqvf> rest = skeleton.GetModelRestPose();
   const rtm::vector4f a = rest[resolved.joints[0]].translation;
   const rtm::vector4f b = rest[resolved.joints[1]].translation;
   const rtm::vector4f c = rest[resolved.joints[2]].translation;
   const rtm::vector4f bend = rtm::vector_cross3(rtm::vector_sub(b, a), rtm::vector_sub(c, b));
   if (rtm::vector_length3(bend) > 1e-3f * rtm::vector_distance3(a, b) * rtm::vector_distance3(b, c)) {
      resolved.restBendAxis = rtm::quat_mul_vector3(rtm::vector_normalize3(bend), rtm::quat_conjugate(rest[resolved.joints[1]].rotation));
   }
   return resolved;
}


// A chain from the first joint named to the last, of at least minLength joints.
ResolvedIKChain
ResolveFirstToLast(const AnimationIK& ik, const Skeleton& skeleton, const ReferenceSkeleton& reference, const std::size_t minLength) {
   ResolvedIKChain resolved;
   if (ik.joints.size() != 2) {
      resolved.problem = "Name the chain's first and last joints";
      return resolved;
   }
   const std::optional<uint16_t> first = FindNamedJoint(skeleton, reference, ik.joints[0], resolved.problem);
   const std::optional<uint16_t> last = first ? FindNamedJoint(skeleton, reference, ik.joints[1], resolved.problem) : std::nullopt;
   if (!last) {
      return resolved;
   }
   std::vector<uint16_t> chain = FindChain(skeleton.GetParents(), *first, *last);
   if (chain.empty()) {
      resolved.problem = std::format("The first joint '{}' is not above the last joint '{}'", ik.joints[0], ik.joints[1]);
   } else if (chain.size() < minLength) {
      resolved.problem = std::format("The chain from '{}' to '{}' needs at least {} joints", ik.joints[0], ik.joints[1], minLength);
   } else {
      resolved.joints = std::move(chain);
   }
   return resolved;
}

}


std::vector<ResolvedIKChain>
ResolveIKChains(const std::span<const AnimationIK> iks, const Skeleton& skeleton, const ReferenceSkeleton& reference) {
   std::vector<ResolvedIKChain> chains;
   chains.reserve(iks.size());
   for (const AnimationIK& ik : iks) {
      switch (ik.solver) {
         case IKSolverKind::TwoBone:
            chains.push_back(ResolveTwoBone(ik, skeleton, reference));
            break;
         case IKSolverKind::Aim:
            chains.push_back(ResolveFirstToLast(ik, skeleton, reference, 1));
            break;
         case IKSolverKind::Fabrik:
         case IKSolverKind::Ccd:
         case IKSolverKind::Dls:
            chains.push_back(ResolveFirstToLast(ik, skeleton, reference, 2));
            break;
      }
   }
   return chains;
}


IKResult
ApplyIK(const AnimationIK& ik, const ResolvedIKChain& chain, const Skeleton& skeleton, const AnimationIKGoal& goal, const float weight, const std::span<rtm::vqvf> pose, AnimationIKScratch& scratch, const std::span<const IKJointLimit> jointLimits) {
   PKZL_CORE_ASSERT(!chain.joints.empty(), "ApplyIK on a chain that was not resolved");
   PKZL_CORE_ASSERT(jointLimits.empty() || jointLimits.size() == skeleton.GetJointCount(), "ApplyIK needs a joint limit per joint of the skeleton, or none");
   const std::size_t count = chain.joints.size();
   scratch.transforms.resize(2 * count);
   const std::span<rtm::vqvf> before(scratch.transforms.data(), count);
   const std::span<rtm::vqvf> solved(scratch.transforms.data() + count, count);
   ChainToModel(skeleton.GetParents(), pose, chain.joints, before);
   std::ranges::copy(before, solved.begin());

   // The chain's limits, picked out of the skeleton's, with each joint's parent's rotation as the
   // pose has it, for the solvers that respect them.
   IKChainLimits limits;
   if (ik.isLimited && !jointLimits.empty() && (ik.solver == IKSolverKind::Ccd || ik.solver == IKSolverKind::Dls)) {
      scratch.limits.resize(count);
      scratch.parentRotations.resize(count);
      for (std::size_t i = 0; i < count; ++i) {
         scratch.limits[i] = jointLimits[chain.joints[i]];
      }
      ChainParentRotations(pose, chain.joints, before, scratch.parentRotations);
      limits = {.joints = scratch.limits, .parentRotations = scratch.parentRotations};
   }

   const rtm::vector4f aimAxis = ToAxis(ik.aimAxis, rtm::vector_set(0.0f, 0.0f, 1.0f));
   const rtm::vector4f upAxis = ToAxis(ik.upAxis, rtm::vector_set(0.0f, 1.0f, 0.0f));
   IKResult result;
   switch (ik.solver) {
      case IKSolverKind::TwoBone:
         result = SolveTwoBoneIK(solved, {
                                            .target = goal.position,
                                            .pole = goal.pole,
                                            .targetRotation = goal.rotation,
                                            .targetRotationWeight = goal.rotationWeight,
                                            .restBendAxis = chain.restBendAxis,
                                         });
         break;
      case IKSolverKind::Aim: {
         // Each joint but the last takes the chain weight's share of what is left; the last the
         // rest. Chains are short, so the weights fit on the stack.
         std::array<float, 64> inlineWeights;
         std::vector<float> heapWeights;
         std::span<float> weights(inlineWeights.data(), std::min(count, inlineWeights.size()));
         if (count > inlineWeights.size()) {
            heapWeights.resize(count);
            weights = heapWeights;
         }
         std::ranges::fill(weights, std::clamp(ik.chainWeight, 0.0f, 1.0f));
         weights.back() = 1.0f;
         result = SolveAimIK(solved, weights, {.target = goal.position, .aimAxis = aimAxis, .offset = ToVector(ik.offset), .upAxis = upAxis, .pole = goal.pole, .maxAngle = ik.maxAngle});
         break;
      }
      case IKSolverKind::Fabrik:
         result = SolveFabrik(solved, {.target = goal.position, .maxIterations = ik.iterations, .tolerance = ik.tolerance});
         break;
      case IKSolverKind::Ccd:
         result = SolveCcd(solved, {.target = goal.position, .maxIterations = ik.iterations, .tolerance = ik.tolerance, .maxStepAngle = ik.maxStepAngle}, limits);
         break;
      case IKSolverKind::Dls: {
         const IKConstraint constraint{.joint = count - 1, .position = goal.position, .rotation = goal.rotation, .rotationWeight = ik.rotationWeight};
         result = SolveDls(solved, std::span(&constraint, 1), {.maxIterations = ik.iterations, .tolerance = ik.tolerance, .damping = ik.damping, .maxStepAngle = ik.maxStepAngle}, limits);
         break;
      }
   }
   WriteChainToPose(chain.joints, before, solved, weight, pose);
   return result;
}

}
