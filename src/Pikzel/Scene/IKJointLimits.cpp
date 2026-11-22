#include "Pikzel/Scene/IKJointLimits.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Physics/RagdollDefinition.h"

#include <rtm/vector4f.h>

#include <array>
#include <optional>

namespace Pikzel {

namespace {

rtm::vector4f
ToAxis(const std::array<float, 3>& value) {
   return rtm::vector_normalize3(rtm::vector_set(value[0], value[1], value[2]), rtm::vector_set(0.0f, 1.0f, 0.0f));
}

}


std::vector<IKJointLimit>
MakeIKJointLimits(const RagdollDefinition& ragdoll, const Skeleton& skeleton, std::vector<std::string>* missing) {
   std::vector<IKJointLimit> limits(skeleton.GetJointCount());
   const auto restPose = skeleton.GetRestPose();
   for (std::size_t i = 0; i < ragdoll.bones.size(); ++i) {
      const RagdollBone& bone = ragdoll.bones[i];
      const std::optional<uint16_t> joint = skeleton.FindJoint(bone.joint);
      if (!joint) {
         if (missing != nullptr) {
            missing->push_back(bone.joint);
         }
         continue;
      }
      // The root bone has no joint to limit.
      if (bone.parent.empty()) {
         continue;
      }
      const RagdollJoint& constraint = bone.constraint;
      IKJointLimit& limit = limits[*joint];
      limit.restRotation = restPose[*joint].rotation;
      limit.axis = ToAxis(constraint.axis);
      if (constraint.type == RagdollJointType::Hinge) {
         limit.type = IKJointLimitType::Hinge;
         limit.lowerAngle = constraint.lowerAngle;
         limit.upperAngle = constraint.upperAngle;
      } else {
         limit.type = IKJointLimitType::Ball;
         limit.coneAxis = constraint.coneAxis ? ToAxis(*constraint.coneAxis) : limit.axis;
         limit.coneAngle = constraint.coneAngle;
         limit.lowerAngle = constraint.lowerTwistAngle;
         limit.upperAngle = constraint.upperTwistAngle;
      }
   }
   return limits;
}

}
