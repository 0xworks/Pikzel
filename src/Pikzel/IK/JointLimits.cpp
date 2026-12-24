#include "Pikzel/IK/JointLimits.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKChain.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// Below this, the twist part of a rotation is taken to have no direction: the rotation turns the
// axis by half a turn, and every twist is as good as another.
constexpr float s_MinTwistLength = 1e-6f;


// A quaternion with w >= 0: the same rotation, turning the short way round, so that its angle is
// at most half a turn.
rtm::quatf
ShortWay(const rtm::quatf& rotation) {
   return rtm::quat_get_w(rotation) < 0.0f ? rtm::quat_neg(rotation) : rotation;
}


// Clamps a swing (a rotation about an axis perpendicular to the bone) to at most maxAngle.
rtm::quatf
ClampSwing(const rtm::quatf& swing, const float maxAngle) {
   const rtm::quatf shortSwing = ShortWay(swing);
   const rtm::vector4f vector = rtm::quat_to_vector(shortSwing);
   const float sine = rtm::vector_length3(vector);
   const float angle = 2.0f * std::atan2(sine, rtm::quat_get_w(shortSwing));
   if (angle <= maxAngle || sine < s_MinTwistLength) {
      return swing;
   }
   return rtm::quat_from_axis_angle(rtm::vector_div(vector, rtm::vector_set(sine)), maxAngle);
}

}


SwingTwist
DecomposeSwingTwist(const rtm::quatf& rotation, const rtm::vector4f& axis) {
   const rtm::vector4f vector = rtm::quat_to_vector(rotation);
   const rtm::vector4f along = rtm::vector_mul(axis, static_cast<float>(rtm::vector_dot3(vector, axis)));
   rtm::quatf twist = rtm::quat_set(rtm::vector_get_x(along), rtm::vector_get_y(along), rtm::vector_get_z(along), rtm::quat_get_w(rotation));
   const float length = rtm::quat_length(twist);
   twist = length < s_MinTwistLength ? rtm::quat_identity() : rtm::quat_mul(twist, 1.0f / length);
   // rotation = twist, then swing, so swing = conjugate(twist), then rotation.
   return {.swing = rtm::quat_normalize(rtm::quat_mul(rtm::quat_conjugate(twist), rotation)), .twist = twist};
}


float
GetTwistAngle(const rtm::quatf& twist, const rtm::vector4f& axis) {
   const rtm::quatf shortTwist = ShortWay(twist);
   return 2.0f * std::atan2(static_cast<float>(rtm::vector_dot3(rtm::quat_to_vector(shortTwist), axis)), rtm::quat_get_w(shortTwist));
}


rtm::quatf
ApplyJointLimit(const IKJointLimit& limit, const rtm::quatf& localRotation) {
   if (limit.type == IKJointLimitType::None) {
      return localRotation;
   }
   // q, the rotation in the joint's own frame from rest: local = quat_mul(q, rest).
   const rtm::quatf q = rtm::quat_mul(localRotation, rtm::quat_conjugate(limit.restRotation));

   if (limit.type == IKJointLimitType::Hinge) {
      const SwingTwist parts = DecomposeSwingTwist(q, limit.axis);
      const float angle = std::clamp(GetTwistAngle(parts.twist, limit.axis), limit.lowerAngle, limit.upperAngle);
      return rtm::quat_normalize(rtm::quat_mul(rtm::quat_from_axis_angle(limit.axis, angle), limit.restRotation));
   }

   // Ball: measured from the cone's centre, m = q · conjugate(S), S turning the axis onto it.
   const rtm::quatf toCone = ShortestArc(limit.axis, limit.coneAxis);
   const rtm::quatf m = rtm::quat_mul(q, rtm::quat_conjugate(toCone));
   const SwingTwist parts = DecomposeSwingTwist(m, limit.axis);
   const float twistAngle = GetTwistAngle(parts.twist, limit.axis);
   const float clampedTwist = std::clamp(twistAngle, limit.lowerAngle, limit.upperAngle);
   const rtm::quatf swing = ClampSwing(parts.swing, limit.coneAngle);
   if (clampedTwist == twistAngle && rtm::quat_near_equal(swing, parts.swing, 0.0f)) {
      return localRotation;
   }
   const rtm::quatf twist = rtm::quat_from_axis_angle(limit.axis, clampedTwist);
   const rtm::quatf clampedQ = rtm::quat_mul(rtm::quat_mul(twist, swing), toCone);
   return rtm::quat_normalize(rtm::quat_mul(clampedQ, limit.restRotation));
}


void
ChainParentRotations(const std::span<const rtm::vqvf> localPose, const std::span<const uint16_t> chain, const std::span<const rtm::vqvf> model, const std::span<rtm::quatf> parentRotations) {
   PKZL_CORE_ASSERT(model.size() == chain.size() && parentRotations.size() == chain.size(), "ChainParentRotations needs one model transform and one parent rotation per joint of the chain");
   // model = quat_mul(local, parentModel), so parentModel = quat_mul(conjugate(local), model). A
   // root's local rotation is its model rotation, which gives the identity.
   for (std::size_t i = 0; i < chain.size(); ++i) {
      parentRotations[i] = rtm::quat_normalize(rtm::quat_mul(rtm::quat_conjugate(localPose[chain[i]].rotation), model[i].rotation));
   }
}


void
ClampChainJoint(const std::span<rtm::vqvf> chain, const std::span<const rtm::vqvf> start, const IKChainLimits& limits, const std::size_t index) {
   if (limits.joints.empty() || limits.joints[index].type == IKJointLimitType::None) {
      return;
   }
   PKZL_CORE_ASSERT(limits.joints.size() == chain.size() && limits.parentRotations.size() == chain.size(), "A chain's limits need one limit and one parent rotation per joint");
   // The parent now: as it was, turned by however far the solve has turned the chain joint above
   // it (see IKChainLimits), D = quat_mul(conjugate(start), now).
   rtm::quatf parent = limits.parentRotations[index];
   if (index > 0) {
      parent = rtm::quat_mul(parent, rtm::quat_mul(rtm::quat_conjugate(start[index - 1].rotation), chain[index - 1].rotation));
   }
   const rtm::quatf local = rtm::quat_normalize(rtm::quat_mul(chain[index].rotation, rtm::quat_conjugate(parent)));
   const rtm::quatf clamped = ApplyJointLimit(limits.joints[index], local);
   if (rtm::quat_near_equal(clamped, local, 0.0f)) {
      return;
   }
   const rtm::quatf model = rtm::quat_mul(clamped, parent);
   RotateChain(chain, index, rtm::quat_mul(rtm::quat_conjugate(chain[index].rotation), model));
}

}
