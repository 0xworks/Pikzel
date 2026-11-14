#pragma once

#include <rtm/types.h>

#include <optional>

// The few rotations every IK solver is built from.
//
// Quaternions follow RTM's order: rtm::quat_mul(a, b) applies a, then b. A rotation applied
// "after" a joint's model space rotation (rtm::quat_mul(joint, delta)) turns the joint about
// axes fixed in model space, which is how every solver here turns joints: it works out where a
// joint should point in model space, and turns it there.
namespace Pikzel {

// The smallest rotation that takes the direction of from onto the direction of to: about the
// axis perpendicular to both, by the angle between them. Neither need be of unit length.
//
// Built without trigonometry. For unit vectors u and v at an angle θ, the quaternion
// (u × v, 1 + u · v) is (sin θ n, 1 + cos θ) for the unit axis n, and normalizing it gives
// (sin(θ/2) n, cos(θ/2)), the rotation by θ about n, because sin θ = 2 sin(θ/2) cos(θ/2) and
// 1 + cos θ = 2 cos²(θ/2). It breaks down only when u and v point in opposite directions, where
// every axis perpendicular to them would do and the cross product gives none, so one is chosen.
//
// Identity if either direction has no length.
rtm::quatf ShortestArc(const rtm::vector4f& from, const rtm::vector4f& to);

// The signed angle by which to turn about axis (of unit length) to bring the direction of from
// onto the direction of to, both seen along the axis: each is projected onto the plane
// perpendicular to the axis first. This is how a solver twists a limb about the line to its
// target to bring a knee round towards a pole.
//
// Nothing if either projection is too short to have a direction (from or to on the axis).
std::optional<float> AngleAbout(const rtm::vector4f& axis, const rtm::vector4f& from, const rtm::vector4f& to);

}
