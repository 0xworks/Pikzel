#pragma once

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <span>
#include <vector>

// Jiggle chains: secondary motion for the parts of a character that its animation carries but
// does not move itself, such as a tail, floppy ears, a ponytail or an antenna. The animation
// poses the chain as it would a rigid limb; the chain then lags behind when the body moves,
// overshoots when it stops, sags under gravity and settles back.
//
// The solver here knows nothing of skeletons, components or scenes: it simulates points in
// world space, from points and vectors it is given (see Scene/JiggleSystem.h for where those come
// from). Like the IK solvers it depends on Core and RTM only, so it can be studied and tested on
// its own.
//
// The model
// ---------
// A chain of n bones is n + 1 points: its root, which is the chain's first joint and is pinned
// to wherever the animation puts it, and one particle at the end of each bone. Each bone is
// given as the vector from its start to its end in the animated pose, in world space.
//
// Each particle is pulled by a damped spring towards its target: where the animation puts it in
// the world. The spring is a damped harmonic oscillator, set by its natural frequency f (in Hz:
// how many times a second it would swing if nothing damped it) and its damping ratio ζ (0 swings
// forever, 1 is critically damped, settling as fast as possible without overshooting):
//
//    a = ω² (target − p) − 2ζω (v − v_target) + g,     ω = 2πf
//
// The damping acts on the particle's velocity relative to its target's, so that a chain whose
// target moves steadily (a character walking) is not dragged backwards by it, as damping the
// world velocity would do: that would be air resistance, which hangs a tail out behind a running
// character as if in a gale.
//
// The springs are stiffer towards the root. The settings give the tip's; particle k, at distance
// d_k along a chain of length L, has ω_k² = ω² · L / d_k. A steady acceleration a then displaces
// each particle by a / ω_k², in proportion to its distance from the root: the chain turns about
// its root as a rod would, rather than every particle lagging equally and the chain kinking at
// its first joint. The particles nearer the root, quicker to follow, are carried round first, and
// the tip lags behind them, so a chain still curves as it swings. It is also how a real tail is
// built, thick and stiff at its base.
//
// Why not pull each particle towards where the animation would put it seen from its simulated
// parent, turned as the bones above have turned? That makes each bone a spring driven by the one
// above it: a cascade of identical springs, each ringing in step with the next, with each
// passing more on to the next than it is given near their shared frequency. A five bone tail
// set to settle in under a second as a single spring would take nearly three; and as no bone
// pulls back on the one above it, the forces are not conservative, so no damping fully calms it.
// Pulled to fixed targets in the world, the particles are independent springs coupled only by
// the constraints, which can only take energy out, and a chain settles as its settings say
// whatever its number of bones.
//
// Integration and constraints
// ---------------------------
// Each step is semi-implicit Euler (v += a·h, then p += v·h) followed by constraints that move
// the particle to where it may be, and then the velocity is set to how far the particle really
// moved over the step: Müller's Position Based Dynamics. Projecting positions is stable however
// stiff the constraint, which forces never are, and the velocity update means a particle stopped
// by a collider does not keep its velocity into it.
//
// The constraints, for each particle in turn from the root out (so each sees its parent's final
// position this step):
//
//  1. Angle: the bone may swing no more than maxAngle from its target direction R_(k−1) · b_k.
//  2. Colliders: a particle inside a sphere or capsule is pushed out to its surface.
//  3. Length: the particle is moved along the bone to the bone's length. Bones do not stretch.
//
// Colliders and length are applied a few times over, as restoring the length can take a particle back
// into a collider. They come in order of how much breaking them would show: the angle is the
// softest, and a collider may push a bone a little past it; length is last, so it always holds,
// and a collider the bone cannot reach out of is left penetrated, keeping the chain in one
// piece rather than letting a collider tear it apart.
//
// Time steps
// ----------
// A spring integrated explicitly is stable only while ω·h stays well under 2, and behaves
// differently with different step lengths. So a frame's time is split into equal substeps of at
// most MaxJiggleStepTime, and the animated pose is interpolated across them, from the pose of
// the last step to this one: a frame in which the body moved 10 cm moves the root 10 cm over its
// substeps, rather than all at once in the first. With substeps this short, a chain behaves
// near enough the same at 30 frames a second as at 144 (the tests check it).
//
// From particles to joints
// ------------------------
// The particles say where each bone points, not how each joint turns. Each joint is given its
// animated rotation turned by the swing that brings its animated bone onto its simulated
// direction (the shortest arc, see IK/IKMath.h), composed down the chain as R is. Shortest arcs
// add no twist about the bone, so a joint keeps the twist the animation gave it. Joint positions
// are found from the root down along these directions, at the animated bones' lengths, so the
// chain hangs from where its root is now even in a frame with no time to step in (paused).
namespace Pikzel {

// The longest substep the solver takes, in seconds (see "Time steps" above).
inline constexpr float MaxJiggleStepTime = 1.0f / 120.0f;

// How a chain moves. One set for the whole chain, describing its tip: the springs nearer the root
// are stiffer (see "The model" above).
struct JiggleSettings {
   // The acceleration of gravity, in world space, in metres per second squared. First: after the
   // floats, its 16-byte alignment would leave a gap.
   rtm::vector4f gravity = rtm::vector_set(0.0f, -9.81f, 0.0f);
   // The tip's spring's natural frequency, in Hz. Higher is stiffer. Above about 15 Hz a spring
   // is stiffer than its substeps can follow, and is held at that.
   float frequency = 3.0f;
   // 0 swings forever, 1 settles without overshooting.
   float dampingRatio = 0.3f;
   // How far each bone may swing from its target direction, in radians.
   float maxAngle = 1.0f;
   // Each particle's radius, in metres, for colliders.
   float radius = 0.02f;
};

// A capsule that particles cannot enter, in world space: every point within radius of the
// segment from start to end. A sphere has start equal to end.
struct JiggleCollider {
   rtm::vector4f start;
   rtm::vector4f end;
   float radius = 0.0f;
};

// A chain's state, kept from one frame to the next. One entry per bone in each vector.
struct JiggleChainState {
   // Each bone's end, as simulated, in world space.
   std::vector<rtm::vector4f> positions;
   std::vector<rtm::vector4f> velocities;
   // Each particle's target in the last substep, for its velocity (see "The model" above).
   std::vector<rtm::vector4f> targets;
   // The animated root and bones as of the last step, which the next interpolates from.
   rtm::vector4f root = {};
   std::vector<rtm::vector4f> bones;

   // Whether the state has been started for a chain of boneCount bones.
   bool IsStarted(std::size_t boneCount) const;
};

// Puts the chain at rest in the animated pose: each particle at the end of its animated bone,
// not moving. For a chain's first frame, and whenever it should not swing from where it was
// (the character teleported).
void ResetJiggleChain(JiggleChainState& state, const rtm::vector4f& root, std::span<const rtm::vector4f> bones);

// Advances the chain by deltaTime seconds towards the animated root and bones, in substeps (see
// "Time steps" above). The state must have been started for as many bones (see ResetJiggleChain).
// Nothing happens for a deltaTime of zero or less.
void StepJiggleChain(JiggleChainState& state, const rtm::vector4f& root, std::span<const rtm::vector4f> bones, std::span<const JiggleCollider> colliders, const JiggleSettings& settings, float deltaTime);

// Poses the chain from its simulated state (see "From particles to joints" above), hanging from
// root, with the bones' lengths and twists as animated. Writes, per bone, the world space
// rotation to apply after its joint's animated rotation (in RTM's order, as
// rtm::quat_mul(animated, swing)) and where the joint at its end is. weight blends each swing
// from none (0, the animated pose) to all of it (1).
void PoseJiggleChain(const JiggleChainState& state, const rtm::vector4f& root, std::span<const rtm::vector4f> bones, float weight, std::span<rtm::quatf> swings, std::span<rtm::vector4f> ends);

}
