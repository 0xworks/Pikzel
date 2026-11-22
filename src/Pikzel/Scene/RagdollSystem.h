#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Pikzel {

class Scene;
class Skeleton;
struct Ragdoll;
struct RagdollDefinition;
struct SkeletonPose;

// A ragdoll definition's bones found in a skeleton (see BindRagdoll).
struct RagdollBinding {
   // Marks a skeleton joint without a body in jointBones.
   static constexpr uint32_t NoBone = std::numeric_limits<uint32_t>::max();

   // Each bone's joint in the skeleton, by bone.
   std::vector<uint16_t> joints;
   // Each bone's rotation relative to its parent bone in the skeleton's rest pose, by bone, which
   // the physics world measures the joint's angles from (RagdollBonePlacement::bindRotation).
   // Identity for the root bone.
   std::vector<rtm::quatf> bindRotations;
   // Each skeleton joint's bone, by joint, or NoBone for a joint without a body.
   std::vector<uint32_t> jointBones;
};

// Finds each of the definition's bones in the skeleton by its joint's name, and works out its
// rotation relative to its parent bone in the rest pose (taken as the bind pose). Throws
// std::invalid_argument, naming the bone, if the skeleton has no joint of a bone's name, or a
// bone's parent's joint is not one of the bone's joint's ancestors: the check a definition cannot
// make alone, as it knows no skeleton (see Physics/RagdollDefinition.h).
RagdollBinding BindRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton);

// Which way a ragdoll's pelvis faces, for gameplay to choose a get-up clip by.
enum class RagdollFacing : uint8_t {
   // Lying on its back.
   Up,
   // Lying on its front.
   Down,
};

// A blast from a point (see RagdollSystem::ApplyBlast): what it reaches, and how hard it throws
// what it reaches. Its strength is a change of speed, not an impulse, so a blast throws a light
// box and a heavy one, a hand and a torso, alike, as a shock wave roughly does; it falls linearly
// from the centre to nothing at radius.
struct RagdollBlast {
   rtm::vector4f center = rtm::vector_zero();
   // Metres.
   float radius = 5.0f;
   // The speed given at the centre, in metres per second, outwards.
   float speed = 10.0f;
   // The turn given to each ragdoll bone at the centre, in radians per second, about the
   // horizontal axis that tips it away from the blast, varied a little from bone to bone.
   float spin = 4.0f;
   // How much straight up is added to the outward direction before it is made unit length: 0 for
   // none, 1 for as much up as out. A blast at ground level throws things up, not only along
   // the ground.
   float lift = 0.5f;
   // The layers it reaches: bodies' and ragdolls' (Ragdoll::Layer).
   uint32_t layerMask = AllCollisionLayers;
   // Whether it switches on the ragdolls it reaches (Ragdoll::IsSimulated). Without it, it pushes
   // only ragdolls already simulating.
   bool isSwitchingOn = true;
};

// Brings characters' Ragdoll components to life: it builds each one's ragdoll in the physics
// world, keeps the bodies following the animated pose, hands the pose over to physics when the
// ragdoll is switched on and back to animation when it is switched off, and writes the simulated
// bodies into the skeleton's pose. Physics knows nothing of skeletons or assets, and animation
// nothing of physics; this is where the three meet, as the animation system is where assets and
// animation meet.
//
// World runs it twice a frame, around the physics step (see World.h):
//
//  6a. UpdateBeforePhysics, after animation and root motion: switches ragdolls on and off, builds
//      ragdolls at the animated pose, gives kinematic bodies the animated pose as their targets,
//      and sets each simulated joint's relaxed spring and friction for the steps to come.
//  6b. UpdateAfterPhysics: writes the simulated bodies into the pose, moves the character after
//      its pelvis, and blends between the ragdoll's pose and animation's.
//
// Ragdolls are runtime state, like the bodies they are made of: Clear forgets them (World clears
// the physics world, and the bodies with it, at the same time). Previewing builds none, as World
// runs neither step unless it simulates.
//
// Building a ragdoll
// ------------------
// A Ragdoll's ragdoll asset and its character's skeleton (the SkeletonPose FindAnimatedSkeleton
// finds) are loaded through the asset manager, and the definition's bones bound to the skeleton's
// joints (BindRagdoll), once per pair of ragdoll and skeleton. A pair that cannot be bound is
// reported, once, and no character with it gets a ragdoll. Each bone is placed in the world where
// its joint is in the current pose: the joint's model space transform through the skeleton
// entity's world transform, without its scale. The skeleton entity's scale (its largest axis)
// sizes the definition's shapes, which are in the skeleton's units.
//
// Animated and simulated
// ----------------------
// While animated, with IsKinematicWhenAnimated on, the ragdoll is kinematic, and each frame its
// bodies are given the animated pose to follow over the frame's steps. With it off, there is no
// ragdoll, but the bones' places in the last two poses are kept, for velocities.
//
// Switching on, the kinematic bodies are made dynamic, keeping the velocities following gave them;
// or, with none, the ragdoll is built dynamic at the current pose, each body given the velocity
// its bone had between the last two poses (linear at its center of mass, and angular). The
// character's CharacterController is suspended (PhysicsWorld::SetCharacterSuspended), so its
// capsule does not hold the body up. The skeleton's joints without bodies (fingers, toes, a spine
// joint between two bones) keep the transform relative to their parent that they had then.
//
// While simulated, the character entity's Transform follows the pelvis (the root bone) across the
// ground: under it, on whatever a ray straight down from it finds, but no further below it than
// it was when the ragdoll took over, so a body falling from a height takes the character with it
// rather than leaving it on the ground far below. Its rotation is kept. The camera follows the
// character, and when animation takes over again it plays where the body lies. The pose is written
// relative to the moved character.
//
// Switching off, the pose the ragdoll was last written in is kept, and animation's pose is blended
// over it, joint by joint in joint-local space, by a weight falling from 1 to 0 over
// BlendOutTime; at 0, the pose is animation's, exactly. The bodies go back to kinematic following,
// or are destroyed, and the controller is put back where the character now is. Which clip plays
// (a get-up from the back or the front, say) is gameplay's choice; GetFacing tells it which way
// the pelvis faces. Switching on blends the same way, from animation's pose to the ragdoll's,
// over BlendInTime, though physics has the body from the first step.
//
// Weight and tension
// ------------------
// Before each physics step, each simulated joint is given the definition's relaxed spring, pulling
// towards the bone's relaxedRotation (passed to physics as it is), and a friction from its angles:
// jointFriction, rising to limitFriction as the joint comes within softLimitAngle of any of its
// limits, so a limb slows as it nears a limit, as ligaments stretch, rather than hitting it at
// full speed (see "Weight and tension" in docs/Physics.md). The angles are those of the last step, a frame behind the
// steps they are used in, which at 60 steps a second is too little to see.
//
// Collision with the character's own capsule
// ------------------------------------------
// A ragdoll's bodies never collide with each other (each ragdoll has a Box3D group of its own),
// but they would with the character's CharacterController while it follows the animated pose:
// the capsule wraps the limbs, and a kinematic mover's sweeps or a dynamic character's body would
// be pushed by them. That is left to collision layers: a Ragdoll's Layer must not collide with its
// controller's, and the default, Debris, collides with neither Player nor Character. Box3D's group
// index cannot be shared with the kinematic mover, which is queries, not a shape, and a custom
// filter per pair of shapes would cost a callback for every pair Box3D considers, for a problem a
// layer already solves. The price is that limp bodies do not collide with other characters'
// capsules either, which is how many games want them anyway: a character walks over a body
// rather than being tripped by it. A Ragdoll whose layer does collide with its controller's is
// reported, once.
class RagdollSystem {
public:
   // Ragdoll and skeleton assets are loaded through assets, which must outlive the system.
   explicit RagdollSystem(AssetManager& assets);

   // Loads every ragdoll asset the scene's Ragdolls use, and their skeletons, waiting until they
   // have loaded (or failed), for when a scene is opened.
   void LoadAssets(const Scene& scene);

   // Forgets the given assets, so that they are loaded again when next needed: for after they have
   // been recompiled. Ragdolls built from them are rebuilt. Call AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every asset and ragdoll, for when the scene is replaced.
   void ReleaseAssets();

   // Forgets every character's ragdoll state, for when the runtime state is cleared. The physics
   // world's ragdolls and suspended characters are its own runtime state, cleared with it.
   void Clear();

   // Step 6a (see above). deltaTime is the frame's, in seconds: zero while paused.
   void UpdateBeforePhysics(Scene& scene, PhysicsWorld& physics, float deltaTime);

   // Step 6b (see above). Returns whether it changed any skeleton's pose, after which sockets need
   // updating (AnimationSystem::UpdateSockets).
   bool UpdateAfterPhysics(Scene& scene, const PhysicsWorld& physics, float deltaTime);

   // Which way the pelvis of the character's ragdoll faces: the way the character faced when its
   // ragdoll was built (its local +Z), carried by the pelvis's body. Up if that points above the
   // horizon. None for an entity with no ragdoll.
   std::optional<RagdollFacing> GetFacing(const PhysicsWorld& physics, Entity entity) const;

   // A ragdoll or skeleton asset, loaded on first request, for tools (the editor's physics view
   // draws ragdolls with them). Null while it loads, if it failed to, or for a null id.
   const RagdollAsset* FindRagdoll(AssetId id);
   const SkeletonAsset* FindSkeleton(AssetId id);

   // The bones of the character's ragdoll, from its Ragdoll's asset: their number, a bone's index
   // by its joint's name, and a bone's joint's name (valid until the asset is reloaded). A bone
   // index is what a query hit names (PhysicsHit::bone). None, zero or null while the asset
   // loads, or for an entity with no Ragdoll.
   uint32_t GetBoneCount(const Scene& scene, Entity entity);
   std::optional<uint32_t> FindBone(const Scene& scene, Entity entity, std::string_view joint);
   const std::string* GetBoneName(const Scene& scene, Entity entity, uint32_t bone);

   // Pushes or spins one bone of the character's ragdoll: an impulse in newton seconds, through
   // point (in world space) or the bone's centre of mass, or an angular impulse. They are kept
   // until the next UpdateBeforePhysics, which gives them to physics once the ragdoll is
   // simulating, so that gameplay can switch a ragdoll on (Ragdoll::IsSimulated) and push it in
   // the same frame, before its bodies are dynamic, or even built. An impulse to a ragdoll that is
   // not simulating by then, or to a bone it does not have, is dropped.
   void ApplyImpulse(const Scene& scene, Entity entity, uint32_t bone, rtm::vector4f impulse, std::optional<rtm::vector4f> point = std::nullopt);
   void ApplyAngularImpulse(const Scene& scene, Entity entity, uint32_t bone, rtm::vector4f impulse);

   // A blast (see RagdollBlast): throws the dynamic bodies around it outwards at once, and
   // switches on and throws the ragdolls it reaches, bone by bone, as their bodies become dynamic
   // (see ApplyImpulse). Each bone is pushed outwards from the centre, by its distance from it,
   // and spun so that it tips away from the blast, with a little difference from bone to bone (the
   // same every time, for determinism) so that the limbs do not move as one. Ragdolls are
   // reached if any bone, or before the ragdoll has bones, the character's origin, is within the
   // radius. Bodies are found with PhysicsWorld::OverlapSphere, and pushed at their entity's
   // origin, with an impulse of their mass times the speed there; a character's own body is
   // left to its ragdoll if it has one.
   void ApplyBlast(Scene& scene, PhysicsWorld& physics, const RagdollBlast& blast);

private:
   // A ragdoll asset bound to a skeleton, or why it could not be.
   struct BoundRagdoll {
      std::optional<RagdollBinding> binding;
   };

   // What the system keeps for each character with a Ragdoll.
   struct PendingImpulse {
      rtm::vector4f impulse;
      std::optional<rtm::vector4f> point;
      uint32_t bone = 0;
      bool isAngular = false;
   };

   struct Character {
      Entity entity;
      Entity skeletonEntity;
      AssetId ragdollId;
      AssetId skeletonId;
      // Its ragdoll and skeleton, and how one is bound to the other, as of the last
      // UpdateBeforePhysics: null if it has no ragdoll. The handles in the system keep them.
      const RagdollDefinition* definition = nullptr;
      const Skeleton* skeleton = nullptr;
      const RagdollBinding* binding = nullptr;
      // Settings the ragdoll was built with, to rebuild it when they change while animated.
      uint32_t builtLayer = 0;
      float builtScale = 0.0f;
      // Whether physics has the pose (IsSimulated, as last acted on).
      bool isSimulated = false;
      // Ragdoll::Weight.
      float weight = 0.0f;
      // The bones' places in the world in the last two animated poses, and the time between
      // them, for velocities when the ragdoll is built dynamic.
      std::vector<RagdollBonePose> bones;
      std::vector<RagdollBonePose> previousBones;
      float bonesDeltaTime = 0.0f;
      // Joint-local, by joint: the animated pose when the ragdoll took over, which joints without
      // bodies keep; and the pose the ragdoll was last written in, which blending out starts from.
      std::vector<rtm::vqvf> takeoverPose;
      std::vector<rtm::vqvf> ragdollPose;
      // How far the pelvis was above the character's origin when the ragdoll took over: the
      // furthest below the pelvis the character follows it (see "Animated and simulated").
      float pelvisHeight = 0.0f;
      // The character's forward (+Z) in the pelvis bone's frame when the ragdoll was built. A
      // float3f rather than a vector4f, which would pad the struct to its 16-byte alignment.
      rtm::float3f pelvisForward = {0.0f, 0.0f, 1.0f};
      // The UpdateBeforePhysics that last saw it, to forget characters whose Ragdoll is gone.
      uint64_t lastUpdate = 0;
      // Impulses and blasts for the next UpdateBeforePhysics (see ApplyImpulse).
      std::vector<PendingImpulse> impulses;
      std::vector<RagdollBlast> blasts;
   };

   AssetHandle<RagdollAsset>& RequestRagdoll(AssetId id);
   AssetHandle<SkeletonAsset>& RequestSkeleton(AssetId id);

   // The ragdoll bound to the skeleton, bound the first time it is asked for, reporting why if it
   // cannot be. Null if it cannot.
   const RagdollBinding* FindBinding(AssetId ragdollId, const RagdollAsset& ragdoll, AssetId skeletonId, const SkeletonAsset& skeleton);

   // Destroys the character's ragdoll and puts its controller back, as when its Ragdoll is
   // removed or changed past what can be kept.
   static void Release(PhysicsWorld& physics, Character& character);

   // Switches the character's ragdoll on (see "Animated and simulated"), from the animated
   // pose, modelPose.
   void SwitchOn(Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, std::span<const rtm::vqvf> modelPose, float scale);

   // Builds the character's ragdoll with its bones where they are in the animated pose.
   static void Build(const Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, bool isKinematic, float scale);

   // Moves the character's Transform after its pelvis (see "Animated and simulated").
   static void FollowPelvis(Scene& scene, const PhysicsWorld& physics, const Character& character, const Ragdoll& ragdoll, rtm::vector4f pelvis);

   // Blends ragdollPose (joint-local) over the pose's animated pose by weight.
   // The definition of the entity's Ragdoll's asset, or null.
   const RagdollDefinition* FindDefinition(const Scene& scene, Entity entity);
   // The character for entity, made if it has none, for impulses kept until the next update.
   Character& GetCharacter(const Scene& scene, Entity entity);
   // Gives a simulating ragdoll the impulses and blasts kept for it.
   static void ApplyPending(PhysicsWorld& physics, const Character& character, const Id& id, std::span<const PendingImpulse> impulses, std::span<const RagdollBlast> blasts);

   void BlendIntoPose(const Skeleton& skeleton, SkeletonPose& pose, std::span<const rtm::vqvf> ragdollPose, float weight);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, AssetHandle<RagdollAsset>> m_Ragdolls;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
   // Each ragdoll bound to each skeleton it is used on, by (ragdoll, skeleton).
   std::map<std::pair<AssetId, AssetId>, BoundRagdoll> m_Bindings;
   // Each character's state, by its entity's Id.
   std::unordered_map<Id, Character> m_Characters;
   uint64_t m_UpdateCount = 0;
   // Room for UpdateAfterPhysics' work, kept from frame to frame so that it allocates only when a
   // skeleton is bigger than any before.
   std::vector<RagdollBonePose> m_Simulated;
   std::vector<rtm::vqvf> m_Model;
   std::vector<rtm::vqvf> m_AnimatedPose;
   std::vector<Entity> m_BlastEntities;
   // Ragdolls with no skeleton to bind to, and whose layer collides with their controller's, by
   // their entities' Ids, each reported once.
   std::unordered_set<Id> m_RagdollsWithoutSkeleton;
   std::unordered_set<Id> m_RagdollsCollidingWithController;
};

}
