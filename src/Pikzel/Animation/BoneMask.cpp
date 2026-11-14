#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Skeleton.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>

namespace Pikzel {

std::vector<std::string> ResolveBoneMask(const BoneMask& mask, const Skeleton& skeleton, const std::span<float> weights, const ReferenceSkeleton& reference) {
   if (weights.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Resolving a bone mask for a skeleton of {} joints into {} weights", skeleton.GetJointCount(), weights.size()));
   }
   std::ranges::fill(weights, 0.0f);
   std::vector<std::string> missing;
   for (const auto& [name, weight] : mask.weights) {
      if (const std::optional<uint16_t> joint = FindRetargetedJoint(name, skeleton, reference)) {
         // Written out rather than std::clamp, which would let a NaN through: here it becomes 0.
         weights[*joint] = weight > 0.0f ? std::min(weight, 1.0f) : 0.0f;
      } else {
         missing.push_back(name);
      }
   }
   // Parents come first, so a parent's weight is final, inherited or not, before its children's.
   if (reference.retarget != nullptr) {
      const std::span<const uint16_t> parents = skeleton.GetParents();
      const std::span<const uint16_t> sourceJoints = reference.retarget->GetSourceJoints();
      for (std::size_t i = 0; i < weights.size(); ++i) {
         if (sourceJoints[i] == NoSourceJoint && parents[i] != NoParent) {
            weights[i] = weights[parents[i]];
         }
      }
   }
   return missing;
}

}
