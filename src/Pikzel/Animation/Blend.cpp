#include "Pikzel/Animation/Blend.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <format>
#include <stdexcept>
#include <string_view>

namespace Pikzel {

namespace {

void CheckPoses(const std::size_t a, const std::size_t b, const std::size_t mask, const std::size_t result, const std::string_view what) {
   if (a != b || result != a) {
      throw std::invalid_argument(std::format("{} poses of {} and {} joints into one of {}; they must all be the same", what, a, b, result));
   }
   if (mask != 0 && mask != a) {
      throw std::invalid_argument(std::format("{} poses of {} joints through a bone mask of {}", what, a, mask));
   }
}

}


void BlendPoses(const std::span<const rtm::vqvf> a, const std::span<const rtm::vqvf> b, const float weight, const std::span<rtm::vqvf> result) {
   BlendPoses(a, b, weight, {}, result);
}


void BlendPoses(const std::span<const rtm::vqvf> a, const std::span<const rtm::vqvf> b, const float weight, const std::span<const float> mask, const std::span<rtm::vqvf> result) {
   CheckPoses(a.size(), b.size(), mask.size(), result.size(), "Blending");
   // Each joint is read in full before its result is written, so result may be a or b.
   for (std::size_t i = 0; i < result.size(); ++i) {
      const float jointWeight = mask.empty() ? weight : weight * mask[i];
      // A joint the mask leaves out is copied exactly, rather than blended by 0, which would
      // still normalize its rotation.
      if (jointWeight == 0.0f) {
         result[i] = a[i];
         continue;
      }
      // quat_lerp takes the shorter way round (negating one end if they are more than half a
      // turn apart) and normalizes the result.
      const rtm::quatf rotation = rtm::quat_lerp(a[i].rotation, b[i].rotation, jointWeight);
      const rtm::vector4f translation = rtm::vector_lerp(a[i].translation, b[i].translation, jointWeight);
      const rtm::vector4f scale = rtm::vector_lerp(a[i].scale, b[i].scale, jointWeight);
      result[i] = rtm::vqv_set(rotation, translation, scale);
   }
}


void ApplyAdditive(const std::span<const rtm::vqvf> base, const std::span<const rtm::vqvf> additive, const float weight, const std::span<const float> mask, const std::span<rtm::vqvf> result) {
   CheckPoses(base.size(), additive.size(), mask.size(), result.size(), "Adding");
   const rtm::vector4f one = rtm::vector_set(1.0f);
   for (std::size_t i = 0; i < result.size(); ++i) {
      const float jointWeight = mask.empty() ? weight : weight * mask[i];
      if (jointWeight == 0.0f) {
         result[i] = base[i];
         continue;
      }
      // The difference scaled by the weight, from nothing (identity) towards all of it.
      // quat_lerp takes the shorter way round, so part of a turn is part of the short way.
      const rtm::quatf rotation = rtm::quat_lerp(rtm::quat_identity(), additive[i].rotation, jointWeight);
      const rtm::vector4f translation = rtm::vector_mul(additive[i].translation, jointWeight);
      const rtm::vector4f scale = rtm::vector_lerp(one, additive[i].scale, jointWeight);
      // rtm::quat_mul(x, y) applies x, then y: y * x in the usual order. So this is
      // rotation * base, the difference applied after the base, in the parent's space.
      result[i] = rtm::vqv_set(rtm::quat_normalize(rtm::quat_mul(base[i].rotation, rotation)), rtm::vector_add(base[i].translation, translation), rtm::vector_mul(base[i].scale, scale));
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
