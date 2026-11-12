#pragma once

#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

// Bone masks: which joints a blend or an additive layer applies to, and how much (see "Bone
// masks" in Blend.h).
//
// A mask is authored against a skeleton, but stores its weights by joint name rather than by
// index, as every reference to a joint outside a skeleton's own data does. A skeleton made
// again from a re-exported model may number its joints differently, and a character whose
// skeleton is another of the same rig (its joints named alike) can use a mask authored on the
// first. Later, retargeting will map names between rigs that are named differently.
//
// Joints the mask does not name have a weight of 0. So does a weight the mask names for a joint
// the skeleton does not have: it is simply not used, and reported by ResolveBoneMask, so the
// caller can say so.
namespace Pikzel {

class Skeleton;

struct BoneMask {
   // Each named joint's weight, from 0 (not at all) to 1 (fully).
   std::map<std::string, float, std::less<>> weights;

   bool operator==(const BoneMask&) const = default;
};

// Writes the mask's weight for each joint of skeleton into weights, one per joint, 0 for a joint
// it does not name. Weights are clamped to [0, 1], a NaN becoming 0. Returns the names of joints
// the mask names that the skeleton does not have.
//
// Throws std::invalid_argument if weights is not of the skeleton's joint count.
std::vector<std::string> ResolveBoneMask(const BoneMask& mask, const Skeleton& skeleton, std::span<float> weights);

}
