#include "Pikzel/Audio/Spatialisation.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

// Closer than this, the direction to a source is not meaningful (it is on the listener), and the
// sound is heard from straight ahead.
constexpr float s_MinDirectionDistance = 1e-4f;
// The shortest minimum distance: an inverse law with a minimum distance of 0 would be silent
// everywhere.
constexpr float s_MinMinDistance = 1e-3f;
// How quickly a velocity estimate follows the latest frame's, in seconds: the time to cover about
// two thirds of a change.
constexpr float s_VelocitySmoothingTime = 0.1f;

}


// Real sound from a point source falls with the inverse of distance (6 dB each time the distance
// doubles). Taken as is, minDistance / distance, it never reaches zero, so a sound is never
// inaudible and could never stop being mixed. So the curve is shifted down by its value at
// maxDistance, and scaled back up to 1 at minDistance:
//
//    gain = (minDistance / distance - minDistance / maxDistance) / (1 - minDistance / maxDistance)
//
// which is 1 at minDistance and 0 at maxDistance, and for a maximum distance well beyond the
// minimum keeps the inverse law's shape over most of the range: steep close to the source, and a
// long, quiet tail. Other engines also offer linear and logarithmic curves, and curves drawn by
// hand; one curve that behaves as sound does is enough until a game needs another.
float
ComputeDistanceAttenuation(const float distance, const float minDistance, const float maxDistance) {
   const float nearest = std::max(minDistance, s_MinMinDistance);
   if (distance <= nearest) {
      return 1.0f;
   }
   if (distance >= maxDistance) {
      return 0.0f;
   }
   const float atMax = nearest / maxDistance;
   return std::clamp((nearest / distance - atMax) / (1.0f - atMax), 0.0f, 1.0f);
}


float
ComputePan(const rtm::vector4f& direction, const rtm::vector4f& right) {
   return std::clamp(static_cast<float>(rtm::vector_dot3(direction, right)), -1.0f, 1.0f);
}


// The classic doppler equation: with the source moving towards the listener at speed s and the
// listener moving towards the source at speed l,
//
//    pitch = (c + l) / (c - s)
//
// where c is the speed of sound. Towards the listener, s is the source velocity's component along
// toListener; towards the source, l is the listener velocity's component against it.
//
// The speeds are clamped to half the speed of sound, which keeps the denominator away from zero (a
// source at the speed of sound would be infinitely high-pitched), and the result to an octave
// either way.
float
ComputeDopplerPitch(const rtm::vector4f& toListener, const rtm::vector4f& sourceVelocity, const rtm::vector4f& listenerVelocity, const float dopplerFactor) {
   if (dopplerFactor <= 0.0f) {
      return 1.0f;
   }
   const float maxSpeed = SpeedOfSound * 0.5f;
   const float sourceSpeed = std::clamp(static_cast<float>(rtm::vector_dot3(sourceVelocity, toListener)) * dopplerFactor, -maxSpeed, maxSpeed);
   const float listenerSpeed = std::clamp(-static_cast<float>(rtm::vector_dot3(listenerVelocity, toListener)) * dopplerFactor, -maxSpeed, maxSpeed);
   const float pitch = (SpeedOfSound + listenerSpeed) / (SpeedOfSound - sourceSpeed);
   return std::clamp(pitch, 1.0f / MaxDopplerShift, MaxDopplerShift);
}


Spatialisation
Spatialise(const SpatialListener& listener, const SpatialSource& source) {
   const rtm::vector4f toSource = rtm::vector_sub(source.position, listener.transform.w_axis);
   const float distance = rtm::vector_length3(toSource);

   Spatialisation result;
   result.attenuation = ComputeDistanceAttenuation(distance, source.minDistance, source.maxDistance);
   if (distance > s_MinDirectionDistance) {
      const rtm::vector4f direction = rtm::vector_div(toSource, rtm::vector_set(distance));
      const float rightLength = rtm::vector_length3(listener.transform.x_axis);
      if (rightLength > 0.0f) {
         result.pan = ComputePan(direction, rtm::vector_div(listener.transform.x_axis, rtm::vector_set(rightLength)));
      }
      result.pitch = ComputeDopplerPitch(rtm::vector_neg(direction), source.velocity, listener.velocity, source.dopplerFactor);
   }
   return result;
}


// An equal-power pan turns an angle from 0 (hard left) to pi/2 (hard right) and takes its cosine
// and sine as the left and right gains. The sum of their squares, the power, is the same wherever
// the sound is, so it is equally loud as it moves across. A linear pan (left = 1 - x, right = x)
// keeps the sum of the gains constant instead, and dips by 3 dB in the middle.
//
// Taken as is, the law gives cos(pi/4), about 0.707, to each channel at the centre. That would
// make every unpanned sound 3 dB quieter than its clip, so the gains are scaled by sqrt(2): the
// centre is unity, as an unspatialised voice has always played, and a sound panned fully to one
// side is 3 dB louder in that channel, with the same total power.
std::array<float, 2>
ComputePanGains(const float pan) {
   const float angle = (std::clamp(pan, -1.0f, 1.0f) + 1.0f) * (std::numbers::pi_v<float> / 4.0f);
   return {std::numbers::sqrt2_v<float> * std::cos(angle), std::numbers::sqrt2_v<float> * std::sin(angle)};
}


// Velocity is the change of position over a frame. Frame times vary, and positions are often
// quantised (a fixed physics step, an animation sampled at its keys), so frame to frame the raw
// velocity jitters, and doppler would turn the jitter into a warble. An exponential moving average
// smooths it, with a weight that depends on the frame's length, so that the smoothing takes the
// same time at any frame rate.
rtm::vector4f
EstimateVelocity(const rtm::vector4f& velocity, const rtm::vector4f& previousPosition, const rtm::vector4f& position, const float deltaTime) {
   if (deltaTime <= 0.0f) {
      return velocity;
   }
   const rtm::vector4f latest = rtm::vector_div(rtm::vector_sub(position, previousPosition), rtm::vector_set(deltaTime));
   if (rtm::vector_length3(latest) > SpeedOfSound) {
      return rtm::vector_zero();
   }
   const float weight = 1.0f - std::exp(-deltaTime / s_VelocitySmoothingTime);
   return rtm::vector_lerp(velocity, latest, weight);
}

}
