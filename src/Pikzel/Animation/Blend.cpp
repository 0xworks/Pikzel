#include "Pikzel/Animation/Blend.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <format>
#include <stdexcept>

namespace Pikzel {

void BlendPoses(const std::span<const rtm::vqvf> a, const std::span<const rtm::vqvf> b, const float weight, const std::span<rtm::vqvf> result) {
   if (a.size() != b.size() || result.size() != a.size()) {
      throw std::invalid_argument(std::format("Blending poses of {} and {} joints into one of {}; they must all be the same", a.size(), b.size(), result.size()));
   }
   // Each joint is read in full before its result is written, so result may be a or b.
   for (std::size_t i = 0; i < result.size(); ++i) {
      // quat_lerp takes the shorter way round (negating one end if they are more than half a
      // turn apart) and normalizes the result.
      const rtm::quatf rotation = rtm::quat_lerp(a[i].rotation, b[i].rotation, weight);
      const rtm::vector4f translation = rtm::vector_lerp(a[i].translation, b[i].translation, weight);
      const rtm::vector4f scale = rtm::vector_lerp(a[i].scale, b[i].scale, weight);
      result[i] = rtm::vqv_set(rotation, translation, scale);
   }
}


rtm::vqvf BlendRootMotion(const rtm::vqvf& a, const rtm::vqvf& b, const float weight) {
   const rtm::quatf rotation = rtm::quat_lerp(a.rotation, b.rotation, weight);

   // The direction from the interpolated movement, the distance from the interpolated
   // distances. Below a micrometre there is no direction worth keeping: the movements have
   // (nearly) cancelled, and scaling up what is left would send the character off in a
   // direction made of rounding errors.
   const rtm::vector4f direction = rtm::vector_lerp(a.translation, b.translation, weight);
   const float directionLength = rtm::vector_length3(direction);
   const float distance = (1.0f - weight) * rtm::vector_length3(a.translation) + weight * rtm::vector_length3(b.translation);
   const rtm::vector4f translation = directionLength > 1e-6f ? rtm::vector_mul(direction, distance / directionLength) : rtm::vector_zero();

   return rtm::vqv_set(rotation, translation, rtm::vector_set(1.0f));
}

}
