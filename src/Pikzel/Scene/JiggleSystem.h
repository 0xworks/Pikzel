#pragma once

#include "Pikzel/Animation/JiggleChain.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"
#include "Pikzel/Scene/Components/Transform.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Pikzel {

class AnimationSystem;
class JobPool;
class Scene;
struct JiggleBones;
struct SkeletonAsset;
struct SkeletonPose;

// What a character's jiggle chains and colliders were in the last update, in world space, for
// tools that draw them.
struct JiggleDebug {
   // Each chain's joints as posed, from its start to its tip.
   std::vector<std::vector<rtm::vector4f>> chains;
   std::vector<JiggleCollider> colliders;
   // The joint each collider is on, in world space, without scale: a collider's Start and End
   // are offsets along these axes, in metres. For editor tools that move colliders.
   std::vector<Transform> colliderJoints;
};

// Simulates characters' jiggle chains (see JiggleBones): a post-process on the pose, like foot
// placement, that runs as a step of World::Update (see World.h) once every other step has posed
// the skeleton, so that the chains follow the body where it really ended up.
//
// Each update, for each character, for each chain, in world space:
//
//  1. The chain's joints are read from the pose as it stands: the start joint, which pins the
//     chain, and each bone from one joint to the next, with a last bone to a tip that continues
//     the bone above the end joint (see JiggleBonesChain).
//  2. If the start moved further than ResetDistance since the last update, the character is taken
//     to have teleported, and the chain is put at rest in the animated pose.
//  3. The chain is simulated over the frame's time (see Animation/JiggleChain.h), kept out of the
//     component's colliders, which are placed on their joints first.
//  4. Each chain joint is turned by its swing, and moved to where its bone now ends; joints below
//     the chain that are not in it (fingers on a hair braid's end, say) are carried with the
//     nearest chain joint above them (see ApplyChainToModelPose).
//
// Chains are simulated in the order the component lists them, each on the pose as the ones
// before it left it, so a chain hanging from another (a pair of ears on a floppy hood) follows
// it.
//
// Simulating in world space is what lets the character's movement swing the chains: a turn or a
// stop moves the start, and the rest of the chain lags behind it. In the skeleton's own space,
// the chains would see only the animation's own movement, and a character walking in a circle
// would trail its tail no differently from one walking straight.
//
// It runs while the scene is previewed as well as simulated: it changes nothing but the pose,
// which animation writes afresh each frame anyway, so the chains can be tuned as clips play in
// the editor.
//
// Threading
// ---------
// The gather is serial, resolving each character's chains and finding its skeleton. Then each
// character is simulated on a job (ParallelFor), writing only its own pose and state, so the
// result is the same whatever the number of threads.
class JiggleSystem {
public:
   // Characters are simulated on jobs, which must outlive the system.
   explicit JiggleSystem(JobPool& jobs);

   // Simulates every JiggleBones character's chains over deltaTime seconds. Skeletons are found
   // through animation, which must have posed them this frame. Returns whether any pose changed,
   // so that sockets can follow (see AnimationSystem::UpdateSockets).
   bool Update(Scene& scene, AnimationSystem& animation, float deltaTime);

   // Forgets every character's chains, for when the scene is replaced or the simulation stops:
   // the next update starts them at rest.
   void Clear();

   // Forgets the chains resolved on the given skeletons, for after they have been recompiled: a
   // joint may have another index in the new one, or be gone.
   void InvalidateAssets(std::span<const AssetId> ids);

   // The character on entity's chains and colliders as of the last update, for tools that draw
   // them. Empty for an entity with no chains simulated.
   JiggleDebug Inspect(const Scene& scene, Entity entity) const;

private:
   // One chain resolved on a skeleton, and its simulation.
   struct ResolvedChain {
      // From the start joint down to the end, each the parent of the next.
      std::vector<uint16_t> joints;
      JiggleChainState state;
   };

   // A character's chains and colliders resolved on its skeleton, kept while its skeleton and
   // their joints stay the same.
   struct Body {
      AssetId skeleton;
      // The joint names as resolved, to notice when they change: each chain's start and end, then
      // each collider's joint.
      std::vector<std::string> names;
      // Empty if any chain could not be resolved.
      std::vector<ResolvedChain> chains;
      std::vector<uint16_t> colliderJoints;
      JiggleDebug debug;
      // Working space, kept so that a character allocates only when its chains change. Only the
      // job simulating this character touches it.
      std::vector<JiggleCollider> colliders;
      std::vector<rtm::vector4f> bones;
      std::vector<rtm::quatf> swings;
      std::vector<rtm::vector4f> ends;
      std::vector<rtm::vqvf> before;
      std::vector<rtm::vqvf> solved;
      uint64_t lastUpdate = 0;
   };

   // One character to simulate in the parallel step, gathered in the serial one.
   struct Character {
      const JiggleBones* jiggle = nullptr;
      SkeletonPose* pose = nullptr;
      Body* body = nullptr;
      std::span<const uint16_t> parents;
      Transform skeletonWorld;
   };

   void Resolve(Body& body, const JiggleBones& jiggle, const SkeletonAsset& skeletonAsset, Id id);
   static void Simulate(const Character& character, float deltaTime);

   JobPool& m_Jobs;
   std::unordered_map<Id, Body> m_Bodies;
   // Characters whose joints cannot be found, each reported once.
   std::unordered_set<Id> m_Reported;
   std::vector<Character> m_Characters;
   uint64_t m_UpdateCount = 0;
};

}
