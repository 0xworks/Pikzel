#include "Pikzel/IK/AimIK.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// A target nearer its joint than this has no direction to aim in.
constexpr float s_MinDistance = 1e-6f;

// The ray is taken to pass through the target if it misses by no more than this, as a fraction of
// the target's distance from the first joint: a tenth of a millimetre at a metre.
constexpr float s_ReachedTolerance = 1e-4f;

struct Ray {
   rtm::vector4f origin;
   rtm::vector4f direction;
};


Ray
FindRay(const rtm::vqvf& last, const rtm::vector4f& aimAxis, const rtm::vector4f& offset) {
   // The offset is a point in the joint's space, scaled and turned with it; the axis a direction.
   return {.origin = rtm::vqv_mul_point3(offset, last), .direction = rtm::vector_normalize3(rtm::quat_mul_vector3(aimAxis, last.rotation))};
}


// How far the target is from the ray: from the nearest point of the ray, which starts at its
// origin and goes one way.
float
DistanceFromRay(const Ray& ray, const rtm::vector4f& target) {
   const rtm::vector4f toTarget = rtm::vector_sub(target, ray.origin);
   const float along = std::max(static_cast<float>(rtm::vector_dot3(toTarget, ray.direction)), 0.0f);
   return rtm::vector_distance3(target, rtm::vector_add(ray.origin, rtm::vector_mul(ray.direction, along)));
}


struct AimJointSettings {
   rtm::vector4f target;
   rtm::vector4f aimAxis;
   rtm::vector4f offset;
   rtm::vector4f upAxis;
   const std::optional<rtm::vector4f>* pole = nullptr;
   float weight = 1.0f;
};


// q − J for chain[index] (see AimIK.h): the point of the last joint's ray ahead of p at the
// target's distance from the joint, relative to the joint.
rtm::vector4f
FindPointOnSphere(const std::span<const rtm::vqvf> chain, const std::size_t index, const rtm::vector4f& aimAxis, const rtm::vector4f& offset, const float targetDistance) {
   const Ray ray = FindRay(chain.back(), aimAxis, offset);
   const rtm::vector4f toOrigin = rtm::vector_sub(ray.origin, chain[index].translation);
   const rtm::vector4f nearest = rtm::vector_sub(toOrigin, rtm::vector_mul(ray.direction, static_cast<float>(rtm::vector_dot3(toOrigin, ray.direction))));
   const float nearestSquared = rtm::vector_length_squared3(nearest);
   const float ahead = std::sqrt(std::max(targetDistance * targetDistance - nearestSquared, 0.0f));
   return rtm::vector_add(nearest, rtm::vector_mul(ray.direction, ahead));
}


// Turns chain[index], and the joints after it, so that the last joint's ray points at the target
// (see AimIK.h), by weight's share of the turn.
void
AimJoint(const std::span<rtm::vqvf> chain, const std::size_t index, const AimJointSettings& settings) {
   const rtm::vector4f joint = chain[index].translation;
   const rtm::vector4f toTarget = rtm::vector_sub(settings.target, joint);
   const float targetDistance = rtm::vector_length3(toTarget);
   if (targetDistance < s_MinDistance) {
      return;
   }
   rtm::quatf turn = ShortestArc(FindPointOnSphere(chain, index, settings.aimAxis, settings.offset, targetDistance), toTarget);

   // Roll about the line to the target until the up axis faces the pole as nearly as it can.
   if (settings.pole->has_value()) {
      const rtm::vector4f line = rtm::vector_normalize3(toTarget);
      const rtm::vector4f up = rtm::quat_mul_vector3(settings.upAxis, rtm::quat_mul(chain.back().rotation, turn));
      if (const std::optional<float> roll = AngleAbout(line, up, rtm::vector_sub(**settings.pole, joint))) {
         turn = rtm::quat_mul(turn, rtm::quat_from_axis_angle(line, *roll));
      }
   }

   // Part of the turn: interpolated from no turn at all.
   const float weight = std::clamp(settings.weight, 0.0f, 1.0f);
   if (weight > 0.0f) {
      RotateChain(chain, index, weight >= 1.0f ? turn : rtm::quat_lerp(rtm::quat_identity(), turn, weight));
   }
}


// The maximum angle (see AimIK.h): if the first joint, turning alone, would turn the ray by more
// than maxAngle to reach the target, moves the target round, about the first joint, to where that
// turn cut short would leave the ray pointing. Returns whether it did.
bool
LimitTarget(const std::span<const rtm::vqvf> chain, const AimIKSettings& settings, rtm::vector4f& target) {
   const rtm::vector4f joint = chain.front().translation;
   const rtm::vector4f toTarget = rtm::vector_sub(target, joint);
   const float targetDistance = rtm::vector_length3(toTarget);
   if (targetDistance < s_MinDistance) {
      return false;
   }
   const rtm::vector4f onSphere = FindPointOnSphere(chain, 0, settings.aimAxis, settings.offset, targetDistance);
   const rtm::quatf turn = ShortestArc(onSphere, toTarget);
   const float maxAngle = std::max(settings.maxAngle, 0.0f);
   if (rtm::quat_get_angle(turn) <= maxAngle) {
      return false;
   }
   target = rtm::vector_add(joint, rtm::quat_mul_vector3(onSphere, rtm::quat_from_axis_angle(rtm::quat_get_axis(turn), maxAngle)));
   return true;
}

}


IKResult
SolveAimIK(const std::span<rtm::vqvf> chain, const std::span<const float> weights, const AimIKSettings& settings) {
   PKZL_CORE_ASSERT(!chain.empty() && weights.size() == chain.size(), "Aim IK needs a chain, and a weight per joint of it");
   AimJointSettings jointSettings{.target = settings.target, .aimAxis = settings.aimAxis, .offset = settings.offset, .upAxis = settings.upAxis, .pole = &settings.pole};
   const bool isLimited = LimitTarget(chain, settings, jointSettings.target);
   for (std::size_t i = 0; i < chain.size(); ++i) {
      AimJointSettings joint = jointSettings;
      joint.weight = weights[i];
      AimJoint(chain, i, joint);
   }
   const float error = DistanceFromRay(FindRay(chain.back(), settings.aimAxis, settings.offset), settings.target);
   return {.isReached = !isLimited && error <= s_ReachedTolerance * rtm::vector_distance3(chain.front().translation, settings.target), .error = error};
}

}
