#include "Pikzel/IK/IKChain.h"
#include "Pikzel/Core/Assert.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <optional>

namespace Pikzel {

namespace {

bool
IsRoot(const std::span<const uint16_t> parents, const uint16_t joint) {
   return parents[joint] >= joint;
}


// The joint's model space transform, combining joint-local transforms down to it from stop, an
// ancestor whose model space transform is stopModel; or from the root, if stop is not one. Local
// first, then parent, as LocalToModel combines them, and in the same order: top down. vqv_mul is
// not associative when a scale is non-uniform, so combining bottom up instead would differ.
rtm::vqvf
CombineDownTo(const std::span<const uint16_t> parents, const std::span<const rtm::vqvf> localPose, const uint16_t joint, const uint16_t stop, const rtm::vqvf& stopModel) {
   if (IsRoot(parents, joint)) {
      return localPose[joint];
   }
   const uint16_t parent = parents[joint];
   const rtm::vqvf parentModel = parent == stop ? stopModel : CombineDownTo(parents, localPose, parent, stop, stopModel);
   return rtm::vqv_mul(localPose[joint], parentModel);
}

}


bool
IsAncestor(const std::span<const uint16_t> parents, const uint16_t ancestor, const uint16_t joint) {
   if (joint >= parents.size() || ancestor >= parents.size()) {
      return false;
   }
   // Parents come first, so the walk up only ever goes down in index, and can stop as soon as
   // it passes the ancestor.
   for (uint16_t current = joint; !IsRoot(parents, current) && parents[current] >= ancestor;) {
      current = parents[current];
      if (current == ancestor) {
         return true;
      }
   }
   return false;
}


bool
IsChain(const std::span<const uint16_t> parents, const std::span<const uint16_t> joints) {
   if (joints.empty() || std::ranges::any_of(joints, [&](const uint16_t joint) {
          return joint >= parents.size();
       })) {
      return false;
   }
   for (std::size_t i = 1; i < joints.size(); ++i) {
      if (!IsAncestor(parents, joints[i - 1], joints[i])) {
         return false;
      }
   }
   return true;
}


std::vector<uint16_t>
FindChain(const std::span<const uint16_t> parents, const uint16_t first, const uint16_t last) {
   if (first >= parents.size() || last >= parents.size() || (first != last && !IsAncestor(parents, first, last))) {
      return {};
   }
   std::vector<uint16_t> chain = {last};
   while (chain.back() != first) {
      chain.push_back(parents[chain.back()]);
   }
   std::ranges::reverse(chain);
   return chain;
}


void
ChainToModel(const std::span<const uint16_t> parents, const std::span<const rtm::vqvf> localPose, const std::span<const uint16_t> chain, const std::span<rtm::vqvf> model) {
   PKZL_CORE_ASSERT(model.size() == chain.size() && IsChain(parents, chain), "ChainToModel needs a chain, and one model transform per joint of it");
   PKZL_CORE_ASSERT(localPose.size() == parents.size(), "ChainToModel needs one joint-local transform per joint");
   // NoParent stands for "no stop": no joint has it as an ancestor.
   model[0] = CombineDownTo(parents, localPose, chain[0], UINT16_MAX, rtm::vqv_identity());
   for (std::size_t i = 1; i < chain.size(); ++i) {
      model[i] = CombineDownTo(parents, localPose, chain[i], chain[i - 1], model[i - 1]);
   }
}


// With quaternions in RTM's order (quat_mul(a, b) applies a, then b), a joint's model rotation is
// quat_mul(local, parentModel), so
//
//    local       = quat_mul(model, conjugate(parentModel))
//    parentModel = quat_mul(conjugate(local), model)
//
// A solver turns a joint by a model space rotation D applied after it (see RotateChain), so
// solved = quat_mul(before, D), and D = quat_mul(conjugate(before), solved). Every joint below
// is turned by the same D, which is how the solved rotation of a parent that is not in the chain
// is found: its rotation before, from the second formula, then turned by the D of the chain
// joint above it.
void
WriteChainToPose(const std::span<const uint16_t> chain, const std::span<const rtm::vqvf> before, const std::span<const rtm::vqvf> solved, const float weight, const std::span<rtm::vqvf> localPose) {
   PKZL_CORE_ASSERT(before.size() == chain.size() && solved.size() == chain.size(), "WriteChainToPose needs one transform before and after per joint of the chain");
   if (weight <= 0.0f) {
      return;
   }
   rtm::quatf aboveTurn = rtm::quat_identity();
   for (std::size_t i = 0; i < chain.size(); ++i) {
      rtm::vqvf& local = localPose[chain[i]];
      const rtm::quatf parentBefore = rtm::quat_mul(rtm::quat_conjugate(local.rotation), before[i].rotation);
      const rtm::quatf parentSolved = rtm::quat_mul(parentBefore, aboveTurn);
      const rtm::quatf solvedLocal = rtm::quat_normalize(rtm::quat_mul(solved[i].rotation, rtm::quat_conjugate(parentSolved)));
      // quat_lerp takes the shorter way round and normalizes, as BlendPoses does.
      local.rotation = weight >= 1.0f ? solvedLocal : rtm::quat_lerp(local.rotation, solvedLocal, weight);
      aboveTurn = rtm::quat_mul(rtm::quat_conjugate(before[i].rotation), solved[i].rotation);
   }
}


void
ApplyChainToModelPose(const std::span<const uint16_t> parents, const std::span<const uint16_t> chain, const std::span<const rtm::vqvf> before, const std::span<const rtm::vqvf> solved, const std::span<rtm::vqvf> modelPose) {
   PKZL_CORE_ASSERT(before.size() == chain.size() && solved.size() == chain.size() && IsChain(parents, chain) && modelPose.size() == parents.size(), "ApplyChainToModelPose needs a chain, one transform before and after per joint of it, and a transform per joint");
   // Joints below the first come after it, as parents come before their children.
   for (std::size_t joint = chain[0] + 1; joint < modelPose.size(); ++joint) {
      if (std::ranges::contains(chain, static_cast<uint16_t>(joint))) {
         continue;
      }
      // The nearest chain joint above, if the joint is below the chain at all.
      std::optional<std::size_t> carrier;
      for (uint16_t current = static_cast<uint16_t>(joint); !IsRoot(parents, current) && parents[current] >= chain[0];) {
         current = parents[current];
         if (const auto found = std::ranges::find(chain, current); found != chain.end()) {
            carrier = static_cast<std::size_t>(found - chain.begin());
            break;
         }
      }
      if (!carrier) {
         continue;
      }
      // Rigidly with the carrier: turned by its turn D about where it was, then moved to where it
      // is now (see WriteChainToPose for D).
      const rtm::quatf turn = rtm::quat_mul(rtm::quat_conjugate(before[*carrier].rotation), solved[*carrier].rotation);
      rtm::vqvf& transform = modelPose[joint];
      transform.rotation = rtm::quat_normalize(rtm::quat_mul(transform.rotation, turn));
      transform.translation = rtm::vector_add(solved[*carrier].translation, rtm::quat_mul_vector3(rtm::vector_sub(transform.translation, before[*carrier].translation), turn));
   }
   for (std::size_t i = 0; i < chain.size(); ++i) {
      modelPose[chain[i]] = solved[i];
   }
}


void
RotateChain(const std::span<rtm::vqvf> chain, const std::size_t first, const rtm::quatf& rotation) {
   PKZL_CORE_ASSERT(first < chain.size(), "RotateChain from a joint that is not in the chain");
   const rtm::vector4f pivot = chain[first].translation;
   for (std::size_t i = first; i < chain.size(); ++i) {
      chain[i].rotation = rtm::quat_normalize(rtm::quat_mul(chain[i].rotation, rotation));
      chain[i].translation = rtm::vector_add(pivot, rtm::quat_mul_vector3(rtm::vector_sub(chain[i].translation, pivot), rotation));
   }
}

}
