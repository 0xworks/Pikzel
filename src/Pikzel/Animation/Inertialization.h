#pragma once

#include <rtm/types.h>

#include <span>

// Inertialization: switching from one pose to another at once, without a pop, by carrying the
// difference between them, and how fast it was changing, on into the new pose and letting it die
// away.
//
// A cross-fade plays the pose being left and the pose being entered side by side and blends
// between them. It is smooth, but the blend is of two poses that know nothing of each other: a
// body falling from a vault is not falling in the blend, its hips are dragged down at the rate the
// weight rises, and whatever the pose being left was doing, its speed is lost in the first frames
// of the fade. Inertialization (David Bollo, "Inertialization: High-Performance Animation
// Transitions in Gears of War", GDC 2018) switches to the new pose at once and adds the offset from
// it to the pose last shown:
//
//    pose(t) = target(t) + offset(t)
//
// with offset(0) the difference between the last pose shown and the target, and offset'(0) the
// velocity the last pose was moving at, so that the first frames carry on exactly as the old pose
// was going, and offset(duration) = 0, so that the target is all that is left by the end. Only the
// target is evaluated, so it costs one pose instead of two, and the offset is per joint, measured
// joint-local, so a hip moving down keeps moving down whatever the target's hip does.
//
// The decay
// ---------
// Each component of each joint's offset (translation x, y and z, the rotation as a rotation vector,
// and scale) follows
//
//    offset(t) = (x0 + v0 t) w(t / duration),   w(u) = 1 - (6u^5 - 15u^4 + 10u^3)
//
// the offset carried on at its velocity, faded out by a smooth curve. w has no slope at either end
// and none of its curvature at either end, so offset(0) = x0, offset'(0) = v0, and the offset
// arrives at 0 at the duration with no velocity or acceleration left.
//
// The velocity limit
// ------------------
// Left alone, the extrapolation carries a joint on by up to about 0.27 v0 duration (the largest
// u w(u)) whatever its offset. For a body's momentum that is the point, but a limb swinging fast
// as a move ends is flung: a shin turning at 30 rad/s, carried over a quarter of a second, swings
// two radians further before it comes back. So v0 is limited by the size of the offset it is
// carried with, |x0| / duration, split by direction:
//
//  - Towards the target (closing the offset), up to 2 |x0| / duration. The line x0 + v0 t may cross
//    zero before the fade ends, so the joint passes the target by at most about 7% of |x0|.
//  - Away from the target, and across the offset, up to |x0| / duration. The offset grows to at
//    most about 1.13 |x0| before the fade takes it back.
//
// A joint already at the target is carried at no velocity: there is nothing to keep it from, and
// the kink in its motion is far less visible than a fling. A joint far from the target keeps its
// velocity up to its limit, and the body's large offsets (a hip a few tenths of a metre above the
// landing pose) leave room for its momentum.
//
// Bollo fits a quintic to x0, v0 and an initial acceleration along the direction of each joint's
// offset, shortening the duration when the velocity would overshoot and dropping velocity that
// points away from the target or across the offset. Daniel Holden's spring-based variant decays the
// offset with a critically damped spring, which needs no special cases but never quite reaches
// zero, so the target is never wholly shown. The form here keeps the velocity in every direction up
// to a limit, needs no per-joint durations, and is exactly the target by the duration, at the cost
// of a small, bounded overshoot.
//
// Velocities come from the last two poses shown, a step apart. The target's own velocity is taken
// as zero, as Bollo takes it: measuring it would need the target evaluated a step in the past. So
// at the switch the pose moves at the old pose's velocity plus the target's, rather than exactly
// the old pose's; for the poses a move starts and ends in, the target's joints move slowly next to
// the body's momentum being carried.
namespace Pikzel {

// One joint's offset from the target pose, and how fast it was changing, at the switch. The
// rotation is a rotation vector (axis times angle) on the parent's side of the joint's rotation,
// as an additive pose's is (see ApplyAdditive), and its velocity an angular velocity in the same
// space.
struct InertializationOffset {
   rtm::vector4f translation;
   rtm::vector4f translationVelocity;
   rtm::vector4f rotation;
   rtm::vector4f angularVelocity;
   rtm::vector4f scale;
   rtm::vector4f scaleVelocity;
};

// Measures each joint's offset of source, the last pose shown, from target, the pose being switched
// to, and the velocity of source from previous, the pose shown deltaTime seconds before it. A
// deltaTime of 0 or less gives no velocity, as when there is no earlier pose to measure it from.
// Throws std::invalid_argument unless the poses and offsets are all the same size.
void MeasureInertialization(std::span<const rtm::vqvf> source, std::span<const rtm::vqvf> previous, float deltaTime, std::span<const rtm::vqvf> target, std::span<InertializationOffset> offsets);

// How much of the extrapolated offset is left at time of duration: 1 at the start, 0 from the
// duration on (see "The decay" above).
float GetInertializationFade(float time, float duration);

// Adds the offsets, decayed to time seconds of duration, to pose, which holds the target pose. At
// time 0 that gives back the source pose, and from the duration on it leaves pose unchanged. The
// offsets' velocities are limited as "The velocity limit" above describes.
// Throws std::invalid_argument unless pose and offsets are the same size.
void ApplyInertialization(std::span<const InertializationOffset> offsets, float time, float duration, std::span<rtm::vqvf> pose);

}
