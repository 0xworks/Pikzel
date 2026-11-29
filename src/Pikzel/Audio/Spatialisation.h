#pragma once

#include <rtm/matrix3x4f.h>
#include <rtm/types.h>

#include <array>

// The arithmetic of spatial audio: how loud a sound is at a distance, which side it is heard from,
// and how its pitch shifts as it moves (see "Spatial audio" in docs/Audio.md).
//
// These are plain functions of positions and velocities, knowing nothing of scenes or voices, so
// that they can be tested on their own. AudioSystem calls them once a frame for each emitter, on
// the game thread, and sends the results to the mixer as a voice's gain, pan and pitch; the mixer
// ramps them across each block (see Mixer.h), so a frame's resolution is enough.
namespace Pikzel {

// In metres per second, in air at about 20 degrees.
inline constexpr float SpeedOfSound = 343.0f;
// The largest factor doppler may change a pitch by, up or down: an octave. Real shifts can be
// larger, but in a game they are almost always the result of a teleport or a physics glitch.
inline constexpr float MaxDopplerShift = 2.0f;

// The listener, in world space.
struct SpatialListener {
   // Its world transform: position in the last row, its right (+X) axis in the first. Any scale
   // is ignored.
   rtm::matrix3x4f transform = rtm::matrix_identity();
   rtm::vector4f velocity = rtm::vector_zero();
};

// A sound source, in world space.
struct SpatialSource {
   rtm::vector4f position = rtm::vector_zero();
   rtm::vector4f velocity = rtm::vector_zero();
   float minDistance = 1.0f;
   float maxDistance = 50.0f;
   // Scales the velocities doppler sees: 0 for no shift, 1 for a physically correct one.
   float dopplerFactor = 1.0f;
};

// What spatialisation does to a voice.
struct Spatialisation {
   // A linear gain factor, from 1 within the source's minimum distance to 0 beyond its maximum.
   float attenuation = 1.0f;
   // -1 for hard left, 0 for centre, 1 for hard right (see PanGains).
   float pan = 0.0f;
   // A rate multiplier for doppler, within [1 / MaxDopplerShift, MaxDopplerShift].
   float pitch = 1.0f;
};

// The gain at distance: 1 within minDistance, falling as an inverse distance law, and reaching 0
// at maxDistance.
float ComputeDistanceAttenuation(float distance, float minDistance, float maxDistance);

// The pan of a sound arriving from direction (a unit vector, in world space) at a listener whose
// right axis is right (a unit vector): the sine of the angle between the direction and straight
// ahead, which is the direction's component along the right axis.
float ComputePan(const rtm::vector4f& direction, const rtm::vector4f& right);

// The doppler pitch factor of a source moving at sourceVelocity, heard by a listener moving at
// listenerVelocity, where toListener is the unit vector from the source to the listener.
float ComputeDopplerPitch(const rtm::vector4f& toListener, const rtm::vector4f& sourceVelocity, const rtm::vector4f& listenerVelocity, float dopplerFactor);

// All three, for a source heard by a listener.
Spatialisation Spatialise(const SpatialListener& listener, const SpatialSource& source);

// The left and right channel gains of a pan, by an equal-power law, scaled so that the centre is
// unity in both channels (see the definition).
std::array<float, 2> ComputePanGains(float pan);

// The velocity of something that has moved from previousPosition to position in deltaTime, folded
// into the estimate so far, velocity, to smooth out the unevenness of frame times. A jump faster
// than sound is taken to be a teleport, not movement, and resets the velocity to zero. With no
// time passing (deltaTime of 0, as when paused), velocity is returned unchanged.
rtm::vector4f EstimateVelocity(const rtm::vector4f& velocity, const rtm::vector4f& previousPosition, const rtm::vector4f& position, float deltaTime);

}
