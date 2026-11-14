#pragma once

#include "Pikzel/Animation/Retarget.h"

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
// first. A character whose rig is named differently finds the mask's joints through the joint
// map from the skeleton the mask was authored against (see ResolveBoneMask).
//
// Joints the mask does not name have a weight of 0. So does a weight the mask names for a joint
// the skeleton does not have: it is simply not used, and reported by ResolveBoneMask, so the
// caller can say so.
namespace Pikzel {

struct BoneMask {
   // Each named joint's weight, from 0 (not at all) to 1 (fully).
   std::map<std::string, float, std::less<>> weights;

   bool operator==(const BoneMask&) const = default;
};

// Writes the mask's weight for each joint of skeleton into weights, one per joint, 0 for a joint
// it does not name. Weights are clamped to [0, 1], a NaN becoming 0. Returns the names of joints
// the mask names that the skeleton does not have.
//
// reference is the skeleton the mask was authored against, when skeleton is another: names are
// then found through the joint map between them (see FindRetargetedJoint), and a joint of skeleton
// that the map leaves out (a twist joint the reference has no counterpart for) takes its parent's
// weight, since it moves with its parent, rather than 0, which would hold it in the base pose
// while the limb it is part of follows the layer.
//
// Throws std::invalid_argument if weights is not of the skeleton's joint count.
std::vector<std::string> ResolveBoneMask(const BoneMask& mask, const Skeleton& skeleton, std::span<float> weights, const ReferenceSkeleton& reference = {});

}
