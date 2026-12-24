#include "Pikzel/Animation/JiggleChain.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/IK/IKMath.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace Pikzel {

namespace {

// The stiffest spring followed, in Hz (see JiggleSettings::frequency): ω·h ≈ 0.8 at the longest
// substep, comfortably inside explicit integration's limit of 2.
constexpr float s_MaxFrequency = 15.0f;

// How many times a particle is pushed out of the colliders and put back at its bone's length.
// Putting it back moves it along the bone, which can take it back into a collider it was pushed
// out of sideways. Each pass starts nearer the answer, and a few leave it out of the collider to
// within a fraction of a millimetre wherever the bone can reach out at all.
constexpr int s_ColliderPassCount = 4;

// Shorter than this, a vector is taken to have no direction.
constexpr float s_MinLength = 1e-6f;


// Interpolates a bone between its animated vectors at two steps: its direction nlerped and its
// length lerped, as lerping the vector alone would shorten a bone turning between them.
rtm::vector4f
LerpBone(const rtm::vector4f& from, const rtm::vector4f& to, const float t) {
   const float length = rtm::scalar_lerp(rtm::vector_length3(from), rtm::vector_length3(to), t);
   const rtm::vector4f direction = rtm::vector_lerp(from, to, t);
   if (rtm::vector_length3(direction) < s_MinLength) {
      return to;
   }
   return rtm::vector_mul(rtm::vector_normalize3(direction), length);
}


// Pushes point out of the capsule, to radius beyond its surface.
rtm::vector4f
PushOut(const rtm::vector4f& point, const JiggleCollider& collider, const float radius) {
   const rtm::vector4f segment = rtm::vector_sub(collider.end, collider.start);
   const float lengthSquared = rtm::vector_length_squared3(segment);
   const float t = lengthSquared > 0.0f ? std::clamp(rtm::vector_dot3(rtm::vector_sub(point, collider.start), segment) / lengthSquared, 0.0f, 1.0f) : 0.0f;
   const rtm::vector4f closest = rtm::vector_add(collider.start, rtm::vector_mul(segment, t));
   const rtm::vector4f away = rtm::vector_sub(point, closest);
   const float distance = rtm::vector_length3(away);
   const float minDistance = collider.radius + radius;
   // A point exactly on the segment has no way out to prefer: it is left where it is, and the
   // length constraint keeps it from going anywhere worse.
   if (distance >= minDistance || distance < s_MinLength) {
      return point;
   }
   return rtm::vector_add(closest, rtm::vector_mul(away, minDistance / distance));
}

}


bool
JiggleChainState::IsStarted(const std::size_t boneCount) const {
   return positions.size() == boneCount && boneCount > 0;
}


void
ResetJiggleChain(JiggleChainState& state, const rtm::vector4f& root, const std::span<const rtm::vector4f> bones) {
   state.positions.resize(bones.size());
   state.velocities.assign(bones.size(), rtm::vector_zero());
   state.targets.resize(bones.size());
   state.bones.assign(bones.begin(), bones.end());
   state.root = root;
   rtm::vector4f point = root;
   for (std::size_t bone = 0; bone < bones.size(); ++bone) {
      point = rtm::vector_add(point, bones[bone]);
      state.positions[bone] = point;
      state.targets[bone] = point;
   }
}


void
StepJiggleChain(JiggleChainState& state, const rtm::vector4f& root, const std::span<const rtm::vector4f> bones, const std::span<const JiggleCollider> colliders, const JiggleSettings& settings, const float deltaTime) {
   PKZL_CORE_ASSERT(state.IsStarted(bones.size()), "StepJiggleChain needs a state started for the chain (see ResetJiggleChain)");
   if (!(deltaTime > 0.0f)) {
      return;
   }
   const int stepCount = static_cast<int>(std::ceil(deltaTime / MaxJiggleStepTime));
   const float h = deltaTime / static_cast<float>(stepCount);
   const float maxOmega = 2.0f * std::numbers::pi_v<float> * s_MaxFrequency;
   const float tipOmega = 2.0f * std::numbers::pi_v<float> * std::clamp(settings.frequency, 0.0f, s_MaxFrequency);
   const float dampingRatio = std::max(settings.dampingRatio, 0.0f);
   const float maxAngle = std::max(settings.maxAngle, 0.0f);
   const float radius = std::max(settings.radius, 0.0f);

   float chainLength = 0.0f;
   for (const rtm::vector4f& bone : bones) {
      chainLength += rtm::vector_length3(bone);
   }

   for (int step = 1; step <= stepCount; ++step) {
      // The animated pose at the end of this substep, interpolated from the last step's.
      const float t = static_cast<float>(step) / static_cast<float>(stepCount);
      const rtm::vector4f stepRoot = rtm::vector_lerp(state.root, root, t);

      rtm::vector4f parent = stepRoot;
      rtm::vector4f animated = stepRoot;
      rtm::quatf swing = rtm::quat_identity();
      float distance = 0.0f;
      for (std::size_t bone = 0; bone < bones.size(); ++bone) {
         // The particle's spring is stiffer the nearer it is to the root (see "The model" in
         // JiggleChain.h): its ω² is scaled by the chain's length over the particle's distance
         // along it, so that a steady acceleration displaces each particle in proportion to that
         // distance, as it would a rod turning about the root, rather than kinking the chain at
         // its first joint. The tip's spring is the one the settings give.
         distance += rtm::vector_length3(bones[bone]);
         const float omega = distance > s_MinLength ? std::min(tipOmega * std::sqrt(chainLength / distance), maxOmega) : maxOmega;
         const float stiffness = omega * omega;
         const float damping = 2.0f * dampingRatio * omega;

         // The particle's target is where the animation puts it in the world. Its bone as the
         // animation would point it from the simulated parent, turned with the bones above, is
         // what the angle limit and the length are measured against.
         const rtm::vector4f animatedBone = LerpBone(state.bones[bone], bones[bone], t);
         const rtm::vector4f targetBone = rtm::quat_mul_vector3(animatedBone, swing);
         animated = rtm::vector_add(animated, animatedBone);
         const rtm::vector4f target = animated;
         const rtm::vector4f previousTarget = state.targets[bone];
         const rtm::vector4f targetVelocity = rtm::vector_div(rtm::vector_sub(target, previousTarget), rtm::vector_set(h));
         state.targets[bone] = target;

         // The spring, its damping and gravity, integrated by semi-implicit Euler. The spring
         // pulls towards the target as it was at the start of the step, when the particle was
         // where it is: measured against the target at the end of the step, it would see the
         // target's movement over the step as stretch, and a chain moving steadily would settle
         // that far ahead of its animated pose.
         rtm::vector4f& position = state.positions[bone];
         rtm::vector4f& velocity = state.velocities[bone];
         const rtm::vector4f spring = rtm::vector_mul(rtm::vector_sub(previousTarget, position), stiffness);
         const rtm::vector4f drag = rtm::vector_mul(rtm::vector_sub(velocity, targetVelocity), damping);
         const rtm::vector4f acceleration = rtm::vector_add(rtm::vector_sub(spring, drag), settings.gravity);
         const rtm::vector4f start = position;
         velocity = rtm::vector_add(velocity, rtm::vector_mul(acceleration, h));
         rtm::vector4f moved = rtm::vector_add(position, rtm::vector_mul(velocity, h));

         // The constraints, in order (see "Integration and constraints" in JiggleChain.h). Each
         // keeps the bone's length, so that the next starts from a bone of the right length.
         const float length = rtm::vector_length3(animatedBone);
         const auto keepLength = [&](const rtm::vector4f& point) {
            const rtm::vector4f direction = rtm::vector_sub(point, parent);
            return rtm::vector_add(parent, rtm::vector_mul(rtm::vector_normalize3(rtm::vector_length3(direction) < s_MinLength ? targetBone : direction, rtm::vector_zero()), length));
         };
         rtm::quatf turn = ShortestArc(targetBone, rtm::vector_sub(moved, parent));
         if (rtm::quat_get_angle(turn) > maxAngle) {
            turn = rtm::quat_from_axis_angle(rtm::quat_get_axis(turn), maxAngle);
         }
         moved = keepLength(rtm::vector_add(parent, rtm::quat_mul_vector3(targetBone, turn)));
         for (int pass = 0; pass < s_ColliderPassCount; ++pass) {
            for (const JiggleCollider& collider : colliders) {
               moved = PushOut(moved, collider, radius);
            }
            moved = keepLength(moved);
         }
         position = moved;

         // The velocity is how far the particle really moved.
         velocity = rtm::vector_div(rtm::vector_sub(position, start), rtm::vector_set(h));
         swing = rtm::quat_normalize(rtm::quat_mul(swing, ShortestArc(targetBone, rtm::vector_sub(position, parent))));
         parent = position;
      }
   }
   state.root = root;
   state.bones.assign(bones.begin(), bones.end());
}


void
PoseJiggleChain(const JiggleChainState& state, const rtm::vector4f& root, const std::span<const rtm::vector4f> bones, const float weight, const std::span<rtm::quatf> swings, const std::span<rtm::vector4f> ends) {
   PKZL_CORE_ASSERT(state.IsStarted(bones.size()) && swings.size() == bones.size() && ends.size() == bones.size(), "PoseJiggleChain needs a started state, and a swing and an end per bone");
   const float clampedWeight = std::clamp(weight, 0.0f, 1.0f);
   rtm::vector4f parent = root;
   rtm::quatf swing = rtm::quat_identity();
   for (std::size_t bone = 0; bone < bones.size(); ++bone) {
      const rtm::vector4f targetBone = rtm::quat_mul_vector3(bones[bone], swing);
      const rtm::quatf turn = ShortestArc(targetBone, rtm::vector_sub(state.positions[bone], parent));
      swing = rtm::quat_normalize(rtm::quat_mul(swing, rtm::quat_normalize(rtm::quat_lerp(rtm::quat_identity(), turn, clampedWeight))));
      swings[bone] = swing;
      parent = rtm::vector_add(parent, rtm::quat_mul_vector3(bones[bone], swing));
      ends[bone] = parent;
   }
}

}
