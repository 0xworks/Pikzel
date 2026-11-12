#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Skeleton.h"

#include <algorithm>
#include <cstdint>
#include <format>
#include <optional>
#include <stdexcept>

namespace Pikzel {

std::vector<std::string> ResolveBoneMask(const BoneMask& mask, const Skeleton& skeleton, const std::span<float> weights) {
   if (weights.size() != skeleton.GetJointCount()) {
      throw std::invalid_argument(std::format("Resolving a bone mask for a skeleton of {} joints into {} weights", skeleton.GetJointCount(), weights.size()));
   }
   std::ranges::fill(weights, 0.0f);
   std::vector<std::string> missing;
   for (const auto& [name, weight] : mask.weights) {
      if (const std::optional<uint16_t> joint = skeleton.FindJoint(name)) {
         // Written out rather than std::clamp, which would let a NaN through: here it becomes 0.
         weights[*joint] = weight > 0.0f ? std::min(weight, 1.0f) : 0.0f;
      } else {
         missing.push_back(name);
      }
   }
   return missing;
}

}
