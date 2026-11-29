#include "Pikzel/Audio/Spatialisation.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


// A listener at the origin facing down -Z (right is +X), as a camera is, turned about +Y by yaw.
pk::SpatialListener
MakeListener(const float yaw = 0.0f, const rtm::vector4f& velocity = rtm::vector_zero()) {
   const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw);
   return {.transform = rtm::matrix_from_vqs(rotation, rtm::vector_set(0.0f), 1.0f), .velocity = velocity};
}

}


TEST_CASE("Distance attenuation is full within the minimum distance and silent beyond the maximum", "[audio][spatial]") {
   CHECK(pk::ComputeDistanceAttenuation(0.0f, 1.0f, 50.0f) == 1.0f);
   CHECK(pk::ComputeDistanceAttenuation(1.0f, 1.0f, 50.0f) == 1.0f);
   CHECK(pk::ComputeDistanceAttenuation(50.0f, 1.0f, 50.0f) == 0.0f);
   CHECK(pk::ComputeDistanceAttenuation(500.0f, 1.0f, 50.0f) == 0.0f);

   // Between, it falls ever more slowly, as an inverse distance law shifted to reach zero.
   float previous = 1.0f;
   float previousDrop = 1.0f;
   for (float distance = 2.0f; distance < 50.0f; distance += 1.0f) {
      const float gain = pk::ComputeDistanceAttenuation(distance, 1.0f, 50.0f);
      CHECK(gain < previous);
      CHECK(previous - gain < previousDrop);
      previousDrop = previous - gain;
      previous = gain;
   }

   // With the maximum far away it is the inverse law itself: half the gain at twice the distance.
   CHECK_THAT(pk::ComputeDistanceAttenuation(2.0f, 1.0f, 1e6f), WithinAbs(0.5f, 1e-4f));
   CHECK_THAT(pk::ComputeDistanceAttenuation(2.0f, 1.0f, 100.0f), WithinAbs((0.5f - 0.01f) / 0.99f, s_Tolerance));

   // A maximum at or inside the minimum is a hard edge, and a minimum of zero is not silence.
   CHECK(pk::ComputeDistanceAttenuation(4.0f, 5.0f, 3.0f) == 1.0f);
   CHECK(pk::ComputeDistanceAttenuation(5.5f, 5.0f, 3.0f) == 0.0f);
   CHECK(pk::ComputeDistanceAttenuation(0.5f, 0.0f, 10.0f) > 0.0f);
}


TEST_CASE("Pan is the side a sound arrives from, relative to the listener", "[audio][spatial]") {
   const auto panAt = [](const pk::SpatialListener& listener, const float x, const float y, const float z) {
      return pk::Spatialise(listener, {.position = rtm::vector_set(x, y, z), .maxDistance = 1000.0f}).pan;
   };
   const pk::SpatialListener listener = MakeListener();
   CHECK_THAT(panAt(listener, 5.0f, 0.0f, 0.0f), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(panAt(listener, -5.0f, 0.0f, 0.0f), WithinAbs(-1.0f, s_Tolerance));
   CHECK_THAT(panAt(listener, 0.0f, 0.0f, -5.0f), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(panAt(listener, 0.0f, 0.0f, 5.0f), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(panAt(listener, 0.0f, 5.0f, 0.0f), WithinAbs(0.0f, s_Tolerance));
   // 45 degrees to the right: the sine of the angle.
   CHECK_THAT(panAt(listener, 3.0f, 0.0f, -3.0f), WithinAbs(std::numbers::sqrt2_v<float> / 2.0f, s_Tolerance));
   // On the listener, from straight ahead.
   CHECK(panAt(listener, 0.0f, 0.0f, 0.0f) == 0.0f);

   // Turned a quarter turn to the left, a sound ahead of the origin is on the right.
   const pk::SpatialListener turned = MakeListener(std::numbers::pi_v<float> / 2.0f);
   CHECK_THAT(panAt(turned, 0.0f, 0.0f, -5.0f), WithinAbs(1.0f, s_Tolerance));
}


TEST_CASE("Pan gains follow an equal-power law with unity at the centre", "[audio][spatial]") {
   const std::array<float, 2> centre = pk::ComputePanGains(0.0f);
   CHECK_THAT(centre[0], WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(centre[1], WithinAbs(1.0f, s_Tolerance));
   const std::array<float, 2> right = pk::ComputePanGains(1.0f);
   CHECK_THAT(right[0], WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(right[1], WithinAbs(std::numbers::sqrt2_v<float>, s_Tolerance));
   for (float pan = -1.0f; pan <= 1.0f; pan += 0.125f) {
      const std::array<float, 2> gains = pk::ComputePanGains(pan);
      CHECK_THAT(gains[0] * gains[0] + gains[1] * gains[1], WithinAbs(2.0f, 1e-4f));
   }
   // Beyond the range is the edge of it.
   CHECK(pk::ComputePanGains(3.0f) == right);
}


TEST_CASE("Doppler raises the pitch of an approaching sound and lowers a receding one", "[audio][spatial]") {
   const float speed = pk::SpeedOfSound * 0.1f;
   // The source is at +Z, so towards the listener is -Z.
   const rtm::vector4f toListener = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f approaching = rtm::vector_set(0.0f, 0.0f, -speed);
   const rtm::vector4f receding = rtm::vector_set(0.0f, 0.0f, speed);
   const rtm::vector4f still = rtm::vector_zero();

   CHECK_THAT(pk::ComputeDopplerPitch(toListener, approaching, still, 1.0f), WithinAbs(1.0f / 0.9f, s_Tolerance));
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, receding, still, 1.0f), WithinAbs(1.0f / 1.1f, s_Tolerance));
   // A listener moving towards the source hears it higher, by (c + v) / c.
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, still, receding, 1.0f), WithinAbs(1.1f, s_Tolerance));
   // Both moving together: no change.
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, approaching, approaching, 1.0f), WithinAbs(1.0f, s_Tolerance));
   // Moving across the line between them: no change.
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, rtm::vector_set(speed, 0.0f, 0.0f), still, 1.0f), WithinAbs(1.0f, s_Tolerance));
   // The factor scales the effect, and 0 turns it off.
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, approaching, still, 0.5f), WithinAbs(1.0f / 0.95f, s_Tolerance));
   CHECK(pk::ComputeDopplerPitch(toListener, approaching, still, 0.0f) == 1.0f);
   // However fast, never more than an octave.
   CHECK(pk::ComputeDopplerPitch(toListener, rtm::vector_set(0.0f, 0.0f, -1e5f), still, 1.0f) == pk::MaxDopplerShift);
   // A receding source alone can lower it only to c / (c + c/2): its speed is clamped to half the
   // speed of sound. With the listener receding too, the octave is the limit.
   CHECK_THAT(pk::ComputeDopplerPitch(toListener, rtm::vector_set(0.0f, 0.0f, 1e5f), still, 1.0f), WithinAbs(2.0f / 3.0f, s_Tolerance));
   CHECK(pk::ComputeDopplerPitch(toListener, rtm::vector_set(0.0f, 0.0f, 1e5f), rtm::vector_set(0.0f, 0.0f, -1e5f), 1.0f) == 1.0f / pk::MaxDopplerShift);

   // Spatialise works out the direction itself.
   const pk::Spatialisation spatial = pk::Spatialise(MakeListener(), {.position = rtm::vector_set(0.0f, 0.0f, 10.0f), .velocity = approaching, .maxDistance = 100.0f});
   CHECK_THAT(spatial.pitch, WithinAbs(1.0f / 0.9f, s_Tolerance));
}


TEST_CASE("Velocity is estimated from positions, smoothed, and reset by a teleport", "[audio][spatial]") {
   const float deltaTime = 1.0f / 60.0f;
   const rtm::vector4f step = rtm::vector_set(0.1f, 0.0f, 0.0f); // 6 m/s
   rtm::vector4f position = rtm::vector_zero();
   rtm::vector4f velocity = rtm::vector_zero();

   // It follows a steady movement, gradually.
   velocity = pk::EstimateVelocity(velocity, position, rtm::vector_add(position, step), deltaTime);
   position = rtm::vector_add(position, step);
   CHECK(rtm::vector_get_x(velocity) > 0.0f);
   CHECK(rtm::vector_get_x(velocity) < 6.0f);
   for (int frame = 0; frame < 120; ++frame) {
      velocity = pk::EstimateVelocity(velocity, position, rtm::vector_add(position, step), deltaTime);
      position = rtm::vector_add(position, step);
   }
   CHECK_THAT(rtm::vector_get_x(velocity), WithinAbs(6.0f, 1e-3f));

   // No time passing changes nothing.
   CHECK(rtm::vector_get_x(pk::EstimateVelocity(velocity, position, rtm::vector_zero(), 0.0f)) == rtm::vector_get_x(velocity));

   // A jump faster than sound is a teleport, not a movement.
   const rtm::vector4f teleported = pk::EstimateVelocity(velocity, position, rtm::vector_set(1000.0f, 0.0f, 0.0f), deltaTime);
   CHECK(rtm::vector_length3(teleported) == 0.0f);
}
