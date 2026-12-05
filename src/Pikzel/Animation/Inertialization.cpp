#include "Pikzel/Animation/Inertialization.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

namespace Pikzel {

namespace {

// The rotation vector (axis times angle) of a rotation, the shorter way round: a quaternion and its
// negation are the same rotation, and the one with w >= 0 turns by no more than half a turn.
rtm::vector4f
ToRotationVector(const rtm::quatf& rotation) {
   const rtm::vector4f value = rtm::quat_to_vector(rotation);
   const float w = rtm::quat_get_w(rotation);
   const rtm::vector4f axis = w < 0.0f ? rtm::vector_neg(value) : value;
   const float sinHalfAngle = rtm::vector_length3(axis);
   // Near no rotation, sin(angle / 2) is angle / 2, and dividing by it would only add rounding.
   if (sinHalfAngle < 1e-7f) {
      return rtm::vector_mul(rtm::vector_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), 0.0f), 2.0f);
   }
   const float angle = 2.0f * std::atan2(sinHalfAngle, std::abs(w));
   return rtm::vector_mul(rtm::vector_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), 0.0f), angle / sinHalfAngle);
}


rtm::quatf
FromRotationVector(const rtm::vector4f& vector) {
   const float angle = rtm::vector_length3(vector);
   if (angle < 1e-7f) {
      return rtm::quat_normalize(rtm::quat_set(0.5f * rtm::vector_get_x(vector), 0.5f * rtm::vector_get_y(vector), 0.5f * rtm::vector_get_z(vector), 1.0f));
   }
   return rtm::quat_from_axis_angle(rtm::vector_mul(vector, 1.0f / angle), angle);
}


// The velocity of an offset, limited to what the offset can carry over the duration without
// flinging the joint (see "The velocity limit" in Inertialization.h): towards the target, at most
// twice the offset per duration; away from it and across it, at most the offset per duration.
rtm::vector4f
LimitVelocity(const rtm::vector4f& offset, const rtm::vector4f& velocity, const float duration) {
   const float distance = rtm::vector_length3(offset);
   if (distance < 1e-7f) {
      return rtm::vector_zero();
   }
   const float awayLimit = distance / duration;
   const rtm::vector4f direction = rtm::vector_mul(offset, 1.0f / distance);
   // The offset is source - target, so velocity along it moves away from the target.
   const float speedAlong = rtm::vector_dot3(velocity, direction);
   const float along = std::clamp(speedAlong, -2.0f * awayLimit, awayLimit);
   rtm::vector4f across = rtm::vector_sub(velocity, rtm::vector_mul(direction, speedAlong));
   const float acrossSpeed = rtm::vector_length3(across);
   if (acrossSpeed > awayLimit) {
      across = rtm::vector_mul(across, awayLimit / acrossSpeed);
   }
   return rtm::vector_add(rtm::vector_mul(direction, along), across);
}

}


void
MeasureInertialization(const std::span<const rtm::vqvf> source, const std::span<const rtm::vqvf> previous, const float deltaTime, const std::span<const rtm::vqvf> target, const std::span<InertializationOffset> offsets) {
   if (previous.size() != source.size() || target.size() != source.size() || offsets.size() != source.size()) {
      throw std::invalid_argument(std::format("Inertializing from poses of {} and {} joints to one of {} into {} offsets; they must all be the same", source.size(), previous.size(), target.size(), offsets.size()));
   }
   const bool hasVelocity = deltaTime > 0.0f;
   const float rate = hasVelocity ? 1.0f / deltaTime : 0.0f;
   for (std::size_t i = 0; i < source.size(); ++i) {
      InertializationOffset& offset = offsets[i];
      // rtm::quat_mul(x, y) applies x, then y: these are source * inverse(target) and
      // source * inverse(previous) in the usual order, differences on the parent's side.
      offset.translation = rtm::vector_sub(source[i].translation, target[i].translation);
      offset.rotation = ToRotationVector(rtm::quat_mul(rtm::quat_conjugate(target[i].rotation), source[i].rotation));
      offset.scale = rtm::vector_sub(source[i].scale, target[i].scale);
      if (hasVelocity) {
         offset.translationVelocity = rtm::vector_mul(rtm::vector_sub(source[i].translation, previous[i].translation), rate);
         offset.angularVelocity = rtm::vector_mul(ToRotationVector(rtm::quat_mul(rtm::quat_conjugate(previous[i].rotation), source[i].rotation)), rate);
         offset.scaleVelocity = rtm::vector_mul(rtm::vector_sub(source[i].scale, previous[i].scale), rate);
      } else {
         offset.translationVelocity = rtm::vector_zero();
         offset.angularVelocity = rtm::vector_zero();
         offset.scaleVelocity = rtm::vector_zero();
      }
   }
}


float
GetInertializationFade(const float time, const float duration) {
   if (!(duration > 0.0f) || time >= duration) {
      return 0.0f;
   }
   const float u = std::max(time, 0.0f) / duration;
   // 1 - smootherstep(u): flat, and without curvature, at both ends.
   return 1.0f - (u * u * u * (u * (u * 6.0f - 15.0f) + 10.0f));
}


void
ApplyInertialization(const std::span<const InertializationOffset> offsets, const float time, const float duration, const std::span<rtm::vqvf> pose) {
   if (offsets.size() != pose.size()) {
      throw std::invalid_argument(std::format("Inertializing a pose of {} joints with {} offsets", pose.size(), offsets.size()));
   }
   const float fade = GetInertializationFade(time, duration);
   if (fade == 0.0f) {
      return;
   }
   // (x0 + v0 t) w(t / duration), for every component at once, with v0 limited. The limit is
   // worked out again each frame rather than stored, keeping the offsets the plain measurement.
   const auto decay = [&](const rtm::vector4f& value, const rtm::vector4f& velocity) {
      return rtm::vector_mul(rtm::vector_add(value, rtm::vector_mul(LimitVelocity(value, velocity, duration), time)), fade);
   };
   for (std::size_t i = 0; i < pose.size(); ++i) {
      const InertializationOffset& offset = offsets[i];
      const rtm::quatf rotation = FromRotationVector(decay(offset.rotation, offset.angularVelocity));
      pose[i] = rtm::vqv_set(rtm::quat_normalize(rtm::quat_mul(pose[i].rotation, rotation)), rtm::vector_add(pose[i].translation, decay(offset.translation, offset.translationVelocity)), rtm::vector_add(pose[i].scale, decay(offset.scale, offset.scaleVelocity)));
   }
}

}
