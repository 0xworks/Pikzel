#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

// Directions shorter than this are taken to have none. IK works in model space, where a
// millimetre is 1e-3, so this is far below anything that matters.
constexpr float s_MinLength = 1e-7f;

}


rtm::quatf ShortestArc(const rtm::vector4f& from, const rtm::vector4f& to) {
   const float fromLength = rtm::vector_length3(from);
   const float toLength = rtm::vector_length3(to);
   if (fromLength < s_MinLength || toLength < s_MinLength) {
      return rtm::quat_identity();
   }
   const rtm::vector4f u = rtm::vector_div(from, rtm::vector_set(fromLength));
   const rtm::vector4f v = rtm::vector_div(to, rtm::vector_set(toLength));
   const float cosine = rtm::vector_dot3(u, v);
   if (cosine < -1.0f + 1e-6f) {
      // Opposite: half a turn about any axis perpendicular to u. Crossing u with whichever
      // coordinate axis it is least aligned with always gives a well defined one.
      const rtm::vector4f other = std::abs(rtm::vector_get_x(u)) < 0.9f ? rtm::vector_set(1.0f, 0.0f, 0.0f) : rtm::vector_set(0.0f, 1.0f, 0.0f);
      return rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_cross3(u, other)), std::numbers::pi_v<float>);
   }
   const rtm::vector4f axis = rtm::vector_cross3(u, v);
   return rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), 1.0f + cosine));
}


std::optional<float> AngleAbout(const rtm::vector4f& axis, const rtm::vector4f& from, const rtm::vector4f& to) {
   const rtm::vector4f fromFlat = rtm::vector_sub(from, rtm::vector_mul(axis, static_cast<float>(rtm::vector_dot3(from, axis))));
   const rtm::vector4f toFlat = rtm::vector_sub(to, rtm::vector_mul(axis, static_cast<float>(rtm::vector_dot3(to, axis))));
   if (rtm::vector_length3(fromFlat) < s_MinLength || rtm::vector_length3(toFlat) < s_MinLength) {
      return std::nullopt;
   }
   // atan2 of the sine (along the axis, signed) and the cosine, both scaled by the same lengths.
   const float sine = rtm::vector_dot3(axis, rtm::vector_cross3(fromFlat, toFlat));
   const float cosine = rtm::vector_dot3(fromFlat, toFlat);
   return std::atan2(sine, cosine);
}

}
