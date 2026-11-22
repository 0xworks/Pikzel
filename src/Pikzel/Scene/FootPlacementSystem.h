#pragma once

#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class AnimationSystem;
class JobPool;
class PhysicsWorld;
class Scene;
struct FootPlacement;
struct SkeletonPose;

// What one foot's ray found in the last update, in world space, for tools that draw it.
struct FootPlacementRay {
   rtm::vector4f origin;
   rtm::vector4f end;
   // Where the ray hit the ground, and the ground's normal there, if it did.
   std::optional<rtm::vector4f> hit;
   rtm::vector4f normal;
};

// Plants characters' feet on the ground (see FootPlacement): a post-process applied to the pose
// once animation, physics and ragdolls have had their say, so that it sees where the character
// really is, after its CharacterController has walked it up a step, and so that its rays see the
// world as simulated this frame. It runs as a step of World::Update (see World.h).
//
// The algorithm, for each character, in world space:
//
//  1. Under each ankle, as the animation posed it, cast a ray down. The ground's height above the
//     character's feet (its origin) is how far that ankle should move up or down: the animation
//     was authored on flat ground through the origin, so an ankle 8 cm above the origin in the
//     clip belongs 8 cm above the ground under it. On a slope the sole tilts with the ground, and
//     an ankle h above the sole is h / cos(slope) above the ground straight below it.
//  2. Lower the pelvis by the lower foot's offset (clamped), so that the leg reaching down can
//     reach: legs cannot stretch, so without this a foot over lower ground hangs in the air.
//     Raising the pelvis for higher ground is limited to a little, as a leg already straight
//     cannot push the body further up; the higher foot's knee bends instead.
//  3. Solve each leg by two-bone IK (see IK/TwoBoneIK.h) to put its ankle where step 1 says,
//     keeping the knee bending the way the animation bent it, and turn the ankle by the ground's
//     tilt, so that the foot lies flat on it (up to MaxFootAngle).
//
// The offsets and normals are smoothed over time (exponentially, at PelvisSpeed and FootSpeed),
// so a foot passing over the edge of a step eases up rather than snapping, and blended by the
// component's Weight and, for a character with a ragdoll, by how much of the pose is not the
// ragdoll's. Two-bone IK suits legs: they are two bones, and its answer is exact and costs no
// iterations. CCD or damped least squares would do the same job more slowly; they earn their
// keep on longer chains and with joint limits.
//
// Threading
// ---------
// Physics queries are not safe from several threads at once (see PhysicsWorld.h), and each
// character needs only two rays, so Update runs in two steps: a serial gather, which resolves the
// joints, casts every character's rays and records what they hit, then a ParallelFor that smooths
// and solves each character, writing only its own FootPlacement and SkeletonPose. As in the
// animation system, each character depends on its own state alone, so the result is the same
// whatever the number of threads.
class FootPlacementSystem {
public:
   // Characters are solved on jobs, which must outlive the system.
   explicit FootPlacementSystem(JobPool& jobs);

   // Places every FootPlacement character's feet on the ground physics finds, smoothing over
   // deltaTime seconds. Skeletons are found through animation, which must have posed them this
   // frame. Returns whether any pose changed, so that sockets can follow (see
   // AnimationSystem::UpdateSockets).
   bool Update(Scene& scene, AnimationSystem& animation, const PhysicsWorld& physics, float deltaTime);

   // Forgets every character's resolved joints and rays, for when the scene is replaced or the
   // simulation stops.
   void Clear();

   // The rays the character on entity cast in the last update, left foot first, for tools that
   // draw them. Empty for an entity that placed no feet.
   std::vector<FootPlacementRay> Inspect(const Scene& scene, Entity entity) const;

private:
   // A character's legs resolved on its skeleton, kept while its skeleton and joint names stay the
   // same, and what its rays found in the last update.
   struct Legs {
      AssetId skeleton;
      std::string leftFoot;
      std::string rightFoot;
      std::string pelvis;
      std::array<ResolvedIKChain, 2> chains;
      std::optional<uint16_t> pelvisJoint;
      std::array<FootPlacementRay, 2> rays;
      uint64_t lastUpdate = 0;
   };

   // One character to solve in the parallel step, gathered in the serial one.
   struct Character {
      FootPlacement* placement = nullptr;
      SkeletonPose* pose = nullptr;
      const Legs* legs = nullptr;
      std::span<const uint16_t> parents;
      Transform skeletonWorld;
      rtm::vector4f origin;
      float weight = 0.0f;
      // What each foot's ray found: the height the ankle should move by and the ground's normal,
      // or nothing where there was no ground.
      std::array<std::optional<float>, 2> offsets;
      std::array<rtm::vector4f, 2> normals;
   };

   static void Solve(const Character& character, float deltaTime);

   JobPool& m_Jobs;
   std::unordered_map<Id, Legs> m_Legs;
   // Characters whose joints cannot be found, each reported once.
   std::unordered_set<Id> m_Reported;
   std::vector<Character> m_Characters;
   uint64_t m_UpdateCount = 0;
};

}
