#pragma once

#include "Pikzel/IK/JointLimits.h"

#include <string>
#include <vector>

namespace Pikzel {

class Skeleton;
struct RagdollDefinition;
struct RagdollJoint;

// One ragdoll joint's limits, for a rotation measured from restRotation.
IKJointLimit MakeIKJointLimit(const RagdollJoint& joint, const rtm::quatf& restRotation);

// A skeleton's IK joint limits (see IK/JointLimits.h) from a ragdoll's: one per joint of the
// skeleton, None for a joint without a ragdoll bone, and for the root bone, which has no joint.
//
// Limits are authored once, in a ragdoll asset, for both physics and IK. They are kept there
// rather than in a format of IK's own because they are the same numbers: how far a knee bends and
// a shoulder swings does not depend on whether physics or IK is turning it. Neither subsystem
// knows the other (IK depends on Core and RTM alone; physics knows nothing of skeletons), so the
// conversion lives here, in Scene, which knows both, and the skeleton.
//
// A ragdoll's joint holds a bone to its parent bone, which need not be the joint's parent in the
// skeleton: a spine of five joints may have three bones, the joints between riding rigidly with
// the bone below them. An IK limit is relative to the joint's parent in the skeleton, so the two
// agree only while the joints between keep their rest rotations. For a bone whose parent bone is
// the skeleton parent (knees, elbows, hips, shoulders, as usually fitted), they agree exactly.
//
// Each ragdoll angle is measured from the bind pose; the skeleton's rest pose is taken as that
// pose, as the RagdollSystem does. Bones whose joints the skeleton does not have are listed in
// missing and left out.
std::vector<IKJointLimit> MakeIKJointLimits(const RagdollDefinition& ragdoll, const Skeleton& skeleton, std::vector<std::string>* missing = nullptr);

}
