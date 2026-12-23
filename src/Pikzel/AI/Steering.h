#pragma once

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstddef>

// Steering: working out how something should move from one moment to the next, to end up where it
// wants to be. Each function is one step of it, on plain values, so that it can be understood,
// tested and used apart from the SteeringAgent component that puts them together (see
// SteeringAgent.h, and "Steering" in docs/AI.md).
namespace Pikzel {

// The velocity to want, to arrive at a goal and stay with it: the goal's own velocity, plus the way
// to it, at the fastest closing speed that can still be lost by the time it is reached. toGoal is
// from the agent to the goal. The result is no faster than maxSpeed. deltaTime, which must be
// greater than zero, is how long the velocity will be kept.
rtm::vector4f ComputeArrivalVelocity(rtm::vector4f toGoal, rtm::vector4f goalVelocity, float maxSpeed, float maxAcceleration, float arriveDistance, float deltaTime);

// The ways round something straight ahead in direction (unit length), in the order to try them:
// eight each at 30, 60 and 90 degrees from it, so the smallest turn comes first. Each eight starts
// with the most upwards and works down both sides, so that of two equal turns the higher comes
// first: there is more often a way over an obstacle than under it.
inline constexpr size_t AvoidDirectionCount = 24;
std::array<rtm::vector4f, AvoidDirectionCount> ComputeAvoidDirections(rtm::vector4f direction);

// velocity, changed towards wanted by at most maxAcceleration for deltaTime seconds.
rtm::vector4f Accelerate(rtm::vector4f velocity, rtm::vector4f wanted, float maxAcceleration, float deltaTime);

// vector without its part into a surface with the given normal (unit length): what is left of a
// movement that has run into it. A vector away from the surface is left alone.
rtm::vector4f SlideAlong(rtm::vector4f vector, rtm::vector4f normal);

}
