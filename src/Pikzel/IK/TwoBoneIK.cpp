#include "Pikzel/IK/TwoBoneIK.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

namespace {

// How short of full extension, and of fully folded, the limb is held, as a fraction of its
// length: about a degree and a half of bend at the elbow for an arm of equal bones.
constexpr float s_ReachMargin = 2e-4f;

// Below this, as a fraction of the bones' lengths multiplied, a cross product is taken to have
// no direction: the bones are within about a twentieth of a degree of a straight line.
constexpr float s_StraightThreshold = 1e-3f;

// A bone shorter than this is taken to have no length, as its direction would be mostly rounding
// error. IK works in model space, where a millimetre is 1e-3.
constexpr float s_MinBoneLength = 1e-7f;


float
Angle(const float cosine) {
   return std::acos(std::clamp(cosine, -1.0f, 1.0f));
}


// The axis B bends about (see TwoBoneIK.h), signed so that bending by a positive angle about it
// makes the limb fold, carrying B to the side of the line AC the pose or the pole puts it on.
rtm::vector4f
FindBendAxis(const std::span<const rtm::vqvf> chain, const TwoBoneIKSettings& settings, const float upper, const float lower) {
   const rtm::vector4f a = chain[0].translation;
   const rtm::vector4f b = chain[1].translation;
   const rtm::vector4f c = chain[2].translation;
   const float threshold = s_StraightThreshold * upper * lower;

   // The plane of the limb as posed. Its normal, AB × BC, turns BC away from AB: it folds the limb.
   const rtm::vector4f posed = rtm::vector_cross3(rtm::vector_sub(b, a), rtm::vector_sub(c, b));
   if (rtm::vector_length3(posed) > threshold) {
      return rtm::vector_normalize3(posed);
   }
   // The bones lie along one line: the limb is straight, or folded shut. Straight, C − A gives the
   // line. Folded, C can be on A, or so near it that C − A points anywhere, so the longer bone
   // gives it instead: C − A points the same way as that bone, where it points any way at all.
   const rtm::vector4f ab = rtm::vector_sub(b, a);
   const rtm::vector4f bc = rtm::vector_sub(c, b);
   const bool isFolded = static_cast<float>(rtm::vector_dot3(ab, bc)) < 0.0f;
   const rtm::vector4f limb = !isFolded ? rtm::vector_sub(c, a) : (upper >= lower ? ab : bc);
   // For B to end on the pole's side of AC, the limb must fold about (P − A) × limb: folding about
   // that axis swings C away from the pole, and step 2's swing of the whole limb back onto the line
   // to the target then carries B towards it.
   if (settings.pole) {
      const rtm::vector4f fromPole = rtm::vector_cross3(rtm::vector_sub(*settings.pole, a), limb);
      if (rtm::vector_length3(fromPole) > threshold) {
         return rtm::vector_normalize3(fromPole);
      }
   }
   const rtm::vector4f along = rtm::vector_normalize3(limb);
   if (settings.restBendAxis) {
      const rtm::vector4f rest = rtm::quat_mul_vector3(*settings.restBendAxis, chain[1].rotation);
      // Only the part perpendicular to the limb bends it.
      const rtm::vector4f perpendicular = rtm::vector_sub(rest, rtm::vector_mul(along, static_cast<float>(rtm::vector_dot3(rest, along))));
      if (rtm::vector_length3(perpendicular) > s_StraightThreshold) {
         return rtm::vector_normalize3(perpendicular);
      }
   }
   // Nothing says which way: any axis perpendicular to the limb.
   const rtm::vector4f other = std::abs(rtm::vector_get_x(along)) < 0.9f ? rtm::vector_set(1.0f, 0.0f, 0.0f) : rtm::vector_set(0.0f, 1.0f, 0.0f);
   return rtm::vector_normalize3(rtm::vector_cross3(along, other));
}

}


IKResult
SolveTwoBoneIK(const std::span<rtm::vqvf> chain, const TwoBoneIKSettings& settings) {
   PKZL_CORE_ASSERT(chain.size() == 3, "Two-bone IK solves a chain of three joints");
   const rtm::vector4f a = chain[0].translation;
   const rtm::vector4f target = settings.target;
   const float upper = rtm::vector_distance3(a, chain[1].translation);
   const float lower = rtm::vector_distance3(chain[1].translation, chain[2].translation);
   const float reach = upper + lower;
   // Reached if the clamping below cost no more than its margin.
   const float tolerance = s_ReachMargin * reach;
   const float shorter = std::min(upper, lower);
   if (shorter < s_MinBoneLength) {
      const float error = rtm::vector_distance3(chain[2].translation, target);
      return {.isReached = error <= tolerance, .error = error};
   }

   // The limb spans distances from |upper − lower| to upper + lower, a range twice the shorter
   // bone wide. The margin taken off each end is at most a quarter of it, so that a tiny bone
   // still leaves nearest below farthest.
   const float margin = std::min(tolerance, 0.5f * shorter);
   const float nearest = std::abs(upper - lower) + margin;
   const float farthest = reach - margin;
   const float targetDistance = rtm::vector_distance3(a, target);
   // Not std::clamp, which needs nearest <= farthest: a bone lost in rounding against the other
   // can leave them the wrong way round by a hair.
   const float distance = std::max(std::min(targetDistance, farthest), nearest);

   // 1. Bend B. The interior angle at B now is that between BA and BC, and turning BC by the
   //    difference about the bend axis gives it the one the law of cosines asks for.
   const rtm::vector4f axis = FindBendAxis(chain, settings, upper, lower);
   const rtm::vector4f toA = rtm::vector_sub(a, chain[1].translation);
   const rtm::vector4f toC = rtm::vector_sub(chain[2].translation, chain[1].translation);
   const float currentAngle = Angle(rtm::vector_dot3(toA, toC) / (upper * lower));
   const float wantedAngle = Angle((upper * upper + lower * lower - distance * distance) / (2.0f * upper * lower));
   RotateChain(chain, 1, rtm::quat_from_axis_angle(axis, currentAngle - wantedAngle));

   // 2. Swing A so that C lies on the line to the target, which it is now the right distance along.
   RotateChain(chain, 0, ShortestArc(rtm::vector_sub(chain[2].translation, a), rtm::vector_sub(target, a)));

   // 3. Twist A about the line to the target, bringing B round towards the pole. C is on the line,
   //    so it does not move.
   if (settings.pole && targetDistance > tolerance) {
      const rtm::vector4f line = rtm::vector_normalize3(rtm::vector_sub(target, a));
      if (const std::optional<float> twist = AngleAbout(line, rtm::vector_sub(chain[1].translation, a), rtm::vector_sub(*settings.pole, a))) {
         RotateChain(chain, 0, rtm::quat_from_axis_angle(line, *twist));
      }
   }

   if (settings.targetRotation) {
      chain[2].rotation = rtm::quat_lerp(chain[2].rotation, *settings.targetRotation, std::clamp(settings.targetRotationWeight, 0.0f, 1.0f));
   }

   const float error = rtm::vector_distance3(chain[2].translation, target);
   return {.isReached = error <= tolerance, .error = error};
}

}
