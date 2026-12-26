#include "Pikzel/Core/EulerAngles.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cmath>
#include <cstddef>
#include <numbers>

namespace Pikzel {

namespace {

constexpr float s_DegreesPerRadian = 180.0f / std::numbers::pi_v<float>;


// Adds whole turns to each of degrees, which leave the rotation as it is, to bring it nearest to
// reference.
std::array<float, 3>
AddTurnsTowards(std::array<float, 3> degrees, const std::array<float, 3>& reference) {
   for (std::size_t i = 0; i < degrees.size(); ++i) {
      degrees[i] += 360.0f * std::round((reference[i] - degrees[i]) / 360.0f);
   }
   return degrees;
}


float
GetSquaredDistance(const std::array<float, 3>& a, const std::array<float, 3>& b) {
   float distance = 0.0f;
   for (std::size_t i = 0; i < a.size(); ++i) {
      distance += (a[i] - b[i]) * (a[i] - b[i]);
   }
   return distance;
}

}


// As quaternions, X then Y then Z is q = qz * qy * qx (the rightmost applies first). RTM's
// quat_mul(a, b) means "a, then b", so it is written quat_mul(quat_mul(qx, qy), qz).
rtm::quatf
FromEulerDegrees(const std::array<float, 3>& degrees) {
   const rtm::quatf x = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), degrees[0] / s_DegreesPerRadian);
   const rtm::quatf y = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), degrees[1] / s_DegreesPerRadian);
   const rtm::quatf z = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), degrees[2] / s_DegreesPerRadian);
   return rtm::quat_normalize(rtm::quat_mul(rtm::quat_mul(x, y), z));
}


// The standard roll-pitch-yaw extraction for that order gives one set of angles, and turning X and Z
// by half a turn and taking Y from 180 gives the other. Whole turns can be added to any of them.
std::array<float, 3>
ToEulerDegrees(const rtm::quatf& rotation, const std::array<float, 3>& reference) {
   const float x = rtm::quat_get_x(rotation);
   const float y = rtm::quat_get_y(rotation);
   const float z = rtm::quat_get_z(rotation);
   const float w = rtm::quat_get_w(rotation);
   const float sinXCosY = 2.0f * (w * x + y * z);
   const float cosXCosY = 1.0f - 2.0f * (x * x + y * y);
   const float sinY = 2.0f * (w * y - z * x);
   const float cosY = std::hypot(sinXCosY, cosXCosY);

   // With Y as good as at a pole, cosY is little but rounding error, and so would X and Z be if worked
   // out from it. Only X - Z (Y = 90) or X + Z (Y = -90) is determined, so X is kept and Z follows.
   constexpr float poleCosY = 3e-4f;
   std::array<float, 3> degrees = {};
   degrees[1] = std::atan2(sinY, cosY) * s_DegreesPerRadian;
   if (cosY < poleCosY) {
      const float combined = 2.0f * std::atan2(x, w) * s_DegreesPerRadian;
      degrees[0] = reference[0];
      degrees[2] = sinY > 0.0f ? degrees[0] - combined : combined - degrees[0];
   } else {
      degrees[0] = std::atan2(sinXCosY, cosXCosY) * s_DegreesPerRadian;
      degrees[2] = std::atan2(2.0f * (w * z + x * y), 1.0f - 2.0f * (y * y + z * z)) * s_DegreesPerRadian;
   }

   const std::array<float, 3> first = AddTurnsTowards(degrees, reference);
   const std::array<float, 3> second = AddTurnsTowards({degrees[0] + 180.0f, 180.0f - degrees[1], degrees[2] + 180.0f}, reference);
   return GetSquaredDistance(second, reference) < GetSquaredDistance(first, reference) ? second : first;
}

}
