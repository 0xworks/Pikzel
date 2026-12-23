#include "Pikzel/AI/Steering.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

rtm::vector4f
LimitLength(const rtm::vector4f vector, const float maxLength) {
   const float length = rtm::vector_length3(vector);
   return length > maxLength ? rtm::vector_mul(vector, maxLength / length) : vector;
}

}


rtm::vector4f
ComputeArrivalVelocity(const rtm::vector4f toGoal, const rtm::vector4f goalVelocity, const float maxSpeed, const float maxAcceleration, const float arriveDistance, const float deltaTime) {
   const float distance = rtm::vector_length3(toGoal);
   if (distance < 1e-5f) {
      return LimitLength(goalVelocity, maxSpeed);
   }

   // Three limits on the closing speed, of which the lowest counts:
   //
   //  - Braking. Slowing steadily by a, something that stops in a distance d is going at
   //    sqrt(2 a d) when it starts. Planning on half of the acceleration there is, sqrt(a d),
   //    leaves the rest for a goal that turns.
   //  - The arrival. Within arriveDistance the speed falls in proportion to the distance left. A
   //    square root is infinitely steep where it reaches zero, and following it to the end would
   //    stop with a jerk.
   //  - The frame. No faster than gets there in this one, so as not to jump past.
   float closingSpeed = std::min({maxSpeed, std::sqrt(std::max(maxAcceleration, 0.0f) * distance), distance / deltaTime});
   if (arriveDistance > 0.0f) {
      closingSpeed = std::min(closingSpeed, maxSpeed * distance / arriveDistance);
   }
   return LimitLength(rtm::vector_add(goalVelocity, rtm::vector_mul(toGoal, closingSpeed / distance)), maxSpeed);
}


std::array<rtm::vector4f, AvoidDirectionCount>
ComputeAvoidDirections(const rtm::vector4f direction) {
   // Two axes across the direction: the most upwards, and to the side. Going straight up or down,
   // no way across is more upwards than another, and any will do.
   const rtm::vector4f worldUp = rtm::vector_set(0.0f, 1.0f, 0.0f);
   const bool isVertical = std::abs(rtm::vector_dot3(direction, worldUp)) > 0.999f;
   const rtm::vector4f reference = isVertical ? rtm::vector_set(0.0f, 0.0f, 1.0f) : worldUp;
   const rtm::vector4f side = rtm::vector_normalize3(rtm::vector_cross3(direction, reference), rtm::vector_set(1.0f, 0.0f, 0.0f));
   const rtm::vector4f up = rtm::vector_cross3(side, direction);

   constexpr float degree = std::numbers::pi_v<float> / 180.0f;
   constexpr std::array turns = {30.0f * degree, 60.0f * degree, 90.0f * degree};
   constexpr std::array anglesFromUp = {0.0f, 45.0f * degree, -45.0f * degree, 90.0f * degree, -90.0f * degree, 135.0f * degree, -135.0f * degree, 180.0f * degree};
   static_assert(turns.size() * anglesFromUp.size() == AvoidDirectionCount);

   std::array<rtm::vector4f, AvoidDirectionCount> directions;
   size_t count = 0;
   for (const float turn : turns) {
      for (const float angle : anglesFromUp) {
         const rtm::vector4f across = rtm::vector_add(rtm::vector_mul(up, std::cos(angle)), rtm::vector_mul(side, std::sin(angle)));
         directions[count++] = rtm::vector_add(rtm::vector_mul(direction, std::cos(turn)), rtm::vector_mul(across, std::sin(turn)));
      }
   }
   return directions;
}


rtm::vector4f
Accelerate(const rtm::vector4f velocity, const rtm::vector4f wanted, const float maxAcceleration, const float deltaTime) {
   return rtm::vector_add(velocity, LimitLength(rtm::vector_sub(wanted, velocity), std::max(maxAcceleration, 0.0f) * deltaTime));
}


rtm::vector4f
SlideAlong(const rtm::vector4f vector, const rtm::vector4f normal) {
   const float speed = rtm::vector_dot3(vector, normal);
   return speed < 0.0f ? rtm::vector_sub(vector, rtm::vector_mul(normal, speed)) : vector;
}

}
