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
   // Each bone's parent bone, by bone: its index in the definition. NoBone for the root bone.
   std::vector<uint32_t> parents;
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
// make alone, as it knows no skeleton (see Physics/RagdollDefinition.h). Throws it for a definition
// with no bones too: that is valid to save, as a ragdoll not yet fitted to its skeleton, but there
// is nothing to build from it.
RagdollBinding BindRagdoll(const RagdollDefinition& definition, const Skeleton& skeleton);

// The pose a limp ragdoll's springs pull it towards, in model space, one entry per joint of the
// skeleton that binding was made for: each bone turned from its parent bone by its relaxedRotation,
// a hinge by only the turn about its axle, and everything else (the root bone, joints without a
// body) as in the rest pose. It is the springs' target, not where a body comes to rest, and joint
// limits are not applied to it. For tools to show.
std::vector<rtm::vqvf> MakeRelaxedPose(const RagdollDefinition& definition, const RagdollBinding& binding, const Skeleton& skeleton);

// Gives each of definition's bones the relaxed rotation that the bone of the same joint has in
// previous, brought within the bone's own limits. Bones that previous lacks, or has as its root
// (whose relaxed rotation is unused), keep theirs. For fitting a ragdoll again (see
// Asset/RagdollFitting.h): the fit's relaxed rotations are rough defaults, while a designer's come
// from a clip or by hand, and do not depend on the meshes. The fit can narrow a limit the designer
// had widened, though, and a spring pulling past a limit would press the joint against it for ever.
void KeepRelaxedPose(const RagdollDefinition& previous, RagdollDefinition& definition);

// Which of a ragdoll's bones physics moves in the Powered mode (see "Powered" in RagdollSystem),
// by bone: those whose joint has a weight above 0 in jointWeights, a bone mask resolved to the
// skeleton's joints (see ResolveBoneMask), or every bone if jointWeights is empty; and every bone
// below a simulated one, since a bone following the animation would drag its simulated parent
// with it. Never the root bone, which always follows the animation.
std::vector<bool> FindPoweredBones(const RagdollBinding& binding, std::span<const float> jointWeights);

// The frequency of the spring that is a bone's muscles (see "Powered" and "Falling" in
// RagdollSystem): the definition's muscleHertz times the bone's muscleStrength times strength. A spring's stiffness goes with the
// square of its frequency, so half the strength is a quarter as stiff: a scale that spends most of
// its range where the body visibly gives, rather than crowding it near 0.
float GetMuscleHertz(const RagdollDefinition& definition, uint32_t bone, float strength);

// How much faster each bone's spring must run than GetMuscleHertz says, by bone, for the
// load it carries (see "Powered" in RagdollSystem): the square root of the moment of inertia of
// the bone and every bone below it, about its joint, over the bone's own about its centre of mass,
// with the bones placed as in bones (world space, one per bone) and their shapes at scale. 1 for
// the root. Box3D scales a spring's stiffness by the bone's own inertia alone, so without it a
// spine holding up the arms and head is as stiff as if it held nothing.
std::vector<float> FindMuscleLoadFactors(const RagdollDefinition& definition, const RagdollBinding& binding, std::span<const RagdollBonePose> bones, float scale);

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
   // Whether it makes the characters it reaches fall (RagdollMode::Falling), with their
   // Ragdoll's KnockdownStrength. Without it, it pushes only bones that physics already moves: those
   // of falling characters, and the powered ones of powered characters.
   bool isSwitchingOn = true;
};

// Brings characters' Ragdoll components to life: it builds each one's ragdoll in the physics
// world, keeps the bodies following the animated pose, hands the pose over to physics when the
// character falls and back to animation when it gets up, and writes the simulated
// bodies into the skeleton's pose. Physics knows nothing of skeletons or assets, and animation
// nothing of physics; this is where the three meet, as the animation system is where assets and
// animation meet.
//
// World runs it twice a frame, around the physics step (see World.h):
//
//  6a. UpdateBeforePhysics, after animation and root motion: acts on changes of mode, builds
//      ragdolls at the animated pose, gives kinematic bodies the animated pose as their targets,
//      and sets each simulated joint's friction and spring (its muscles, pulling towards the
//      animated pose, or the relaxed spring) for the steps to come.
//  6b. UpdateAfterPhysics: writes the simulated bodies into the pose, moves the character after
//      its pelvis, measures how far a powered character is from the animation, and blends between the
//      ragdoll's pose and animation's.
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
// Going between animation and a fall
// ----------------------------------
// Ragdoll::Mode says what is wanted, and this system acts on it here, once a frame. It sets the
// mode itself only to knock a character down: past KnockdownDistance (see "Powered"), or by a
// blast (ApplyBlast). It marks such a fall with IsKnockedDown until the mode changes again.
//
// While Animated, with IsKinematicWhenAnimated on, the ragdoll is kinematic, and each frame its
// bodies are given the animated pose to follow over the frame's steps. With it off, there is no
// ragdoll, but the bones' places in the last two poses are kept, for velocities.
//
// Starting to fall, the kinematic bodies are made dynamic, keeping the velocities following gave them;
// or, with none, the ragdoll is built dynamic at the current pose, each body given the velocity
// its bone had between the last two poses (linear at its center of mass, and angular). The
// character's CharacterController is suspended (PhysicsWorld::SetCharacterSuspended), so its
// capsule does not hold the body up. The skeleton's joints without bodies (fingers, toes, a spine
// joint between two bones) keep the transform relative to their parent that they had then.
//
// While Falling, the character entity's Transform follows the pelvis (the root bone) across the
// ground: under it, on whatever a ray straight down from it finds, but no further below it than
// it was when the ragdoll took over, so a body falling from a height takes the character with it
// rather than leaving it on the ground far below. Its rotation is kept. The camera follows the
// character, and when animation takes over again it plays where the body lies. The pose is written
// relative to the moved character.
//
// StartMoving is another way to start a fall, for gameplay that poses a fall itself and knows how fast
// the character is moving. It builds new bodies with the speed of that movement, and draws them
// exactly in the pose at the end of the frame (RagdollSettings::poseLeadTime).
// Setting the mode is less exact in two ways. The bodies have been following the pose
// in whole physics steps, so in one uneven frame their speed can be twice the pose's, or half of
// it: a frame of 30 ms may take a single step of 1/60 s. And bodies built in the pose are drawn up
// to a step away from it. Neither shows when a character is hit, but both show when it was already
// falling.
//
// Getting up, by a change of mode to Animated or Powered, the pose the ragdoll was last written in is kept, and animation's pose is blended
// over it, joint by joint in joint-local space, by a weight falling from 1 to 0 over
// BlendOutTime; at 0, the pose is animation's, exactly. The bodies go back to kinematic following,
// or are destroyed, and the controller is put back where the character now is. Which clip plays
// (a get-up from the back or the front, say) is gameplay's choice; GetFacing tells it which way
// the pelvis faces. Starting to fall blends the same way, from animation's pose to the ragdoll's,
// over BlendInTime, though physics has the body from the first step.
//
// Weight and tension
// ------------------
// Before each physics step, each joint of a limp character (Falling, with its muscles spent) is
// given the definition's relaxed spring, pulling
// towards the bone's relaxedRotation (passed to physics as it is), and a friction from its angles:
// jointFriction, rising to limitFriction as the joint comes within softLimitAngle of any of its
// limits, so a limb slows as it nears a limit, as ligaments stretch, rather than hitting it at
// full speed (see "Weight and tension" in docs/Physics.md). It rises only for a joint closing on
// its limit, so that a joint near one, such as a straight knee, is free to leave it. The spring is
// scaled for the load the joint carries, as a powered joint's is (see "Powered"), measured in the
// rest pose. The angles are those of the last step, a frame behind the
// steps they are used in, which at 60 steps a second is too little to see.
//
// Powered
// -------
// A powered character (RagdollMode::Powered) is still animated, but some of its bones are
// dynamic: those its PoweredMask chooses, and those below them (FindPoweredBones), never the
// root, which stays kinematic, following the animation. Before each physics step, each simulated
// joint's spring is given the animated pose as its target, the same change from the bind pose as
// a relaxedRotation, worked out from the animated rotations of the bone and its parent bone, and
// a frequency from the strength (GetMuscleHertz, with Strength times Recovery). These springs are
// the character's muscles: the bones follow the animation through their joints, a little behind
// it, and give under hits and pushes.
//
// Three things differ from a limp ragdoll's joints. The frequency and damping ratio are scaled
// up by the load each joint carries (FindMuscleLoadFactors): Box3D scales a spring's stiffness
// and damping by its own bone's inertia, so a lower spine holding up the chest, arms and head
// would be as stiff as if it held nothing, and the upper body, an inverted pendulum on the
// pelvis, would lag tens of centimetres behind every turn and step, topple under its own weight
// once a hit weakened it, and bob when the character stopped. Joints have no friction, so no
// soft limits: friction resists the animation's motion as much as a hit's, and all but locks a
// joint the animation holds near its limit; the springs' damping does friction's work. And the
// animation's own motion is fed forward (CarryWithAnimation): before each step, each simulated
// body's velocity changes by as much as its bone's animated velocity changed since the last
// frame, so that when the character starts, stops or turns, the bodies start, stop and turn with
// it, rather than the pelvis jerking them along by the joints and the springs pulling them back.
// A body made dynamic this frame is given its bone's animated velocity outright: from following
// the animation kinematically it has only the last frame's, and a character that changes course
// as it is powered (thrown back off a wall) would leave it carrying on into the wall, cancelling
// a blast given in the same frame. The springs then only take out what hits, gravity and the
// solver add.
//
// The animation's velocity is measured between frames that take a physics step, not between all
// frames. A step moves a body by its velocity for 1/60 s, but at 240 frames a second a frame lasts
// a quarter of that. Say a clip jumps 3 mm where it loops. Measured over one frame, the jump would
// look four times too fast, and a step taken in that frame would throw the hand four times too far.
//
// The pose is written from the simulated bodies' rotations, with each joint's position relative to its parent kept from the
// animation, so that bones stay joined to the animated pelvis exactly, without the lag of reading
// bodies back between steps; other joints are animation's.
//
// A character set from Falling to Powered is not powered at once: it gets up as an animated one
// does, over BlendOutTime, and its bones become dynamic only once Weight is 0. Until then the
// root, a kinematic body, would go from where the body lies to where the animation stands in one
// frame, and drag simulated bones with it. When the mode changes to Animated, the bones go back to
// kinematic following, and animation's pose is blended back over BlendInTime, a short blend, as
// the two are close.
//
// A hit reaction is a dip in strength: any impulse or blast given to a powered character sets
// Recovery to HitStrength, from which it climbs back to 1 over RecoveryTime. After physics, the
// system measures Deviation, how far the furthest simulated joint is from where the animation has
// it (at each body's centre of mass, so that a bone turning about a joint fixed to the animated
// pelvis counts), and if it is beyond KnockdownDistance, the next UpdateBeforePhysics knocks the
// character down (Falling): the dynamic bones keep their velocities, the kinematic ones the
// animation's, and the character falls the way it was hit.
//
// Falling
// -------
// A limp ragdoll goes slack in a single step, which reads as a mannequin dropped rather than a
// person falling: people brace, and their muscles give over a moment. So for FadeTime after
// the fall starts, every joint keeps its muscles, the same springs towards the animated pose that a
// powered joint has (the animation keeps playing beneath the ragdoll, so gameplay can play a fall
// or brace clip for them). Their strength is Strength times Tone, Tone falling from 1 to 0 over
// that time. A character that was knocked down has KnockdownStrength in place of Strength, as
// Strength is then what it stood up with, usually all of it.
// The frequency is scaled for the load the joint carries, as a powered joint's is, but measured
// on the bodies as they lie, since the animation and the body part as it falls. Once the fading
// spring is no stiffer than the relaxed one, the joint gets the relaxed spring and soft limits,
// so the hand-over comes where the two springs are alike. A joint with its muscles has no
// friction, for the same reason a powered one has none. Joints without a body, such as the
// fingers, follow the animation until the muscles are spent, so that a brace clip can open the
// hands.
//
// Collision with the character's own capsule
// ------------------------------------------
// A ragdoll's bodies do not collide with each other (each ragdoll has a Box3D group of its own),
// except for bones that ask to (RagdollBone::isSelfColliding),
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

   // Loads every ragdoll asset the scene's Ragdolls use, their skeletons and their powered masks,
   // waiting until they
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

   // How much of a joint's pose comes from the ragdoll, from 0 (all animation) to 1 (all ragdoll),
   // as last written by UpdateAfterPhysics. The joint is found by its name.
   // While the character is falling, or getting up, this is Ragdoll::Weight for every joint.
   // While it is powered, only joints on or below a simulated bone have that weight. The others
   // have 0, such as the legs when only the upper body is powered. Foot placement uses this to
   // leave alone the legs that physics has placed.
   float GetJointWeight(Id character, std::string_view joint) const;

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
   // until the next UpdateBeforePhysics, which gives them to physics once the character is
   // falling, so that gameplay can make it fall (Ragdoll::Mode) and push it in
   // the same frame, before its bodies are dynamic, or even built. An impulse to a powered
   // character is given to it if the bone is simulated, and starts a hit reaction either way (see
   // "Powered"). An impulse to a character that is Animated by then, or to a bone it does not
   // have, is dropped.
   void ApplyImpulse(const Scene& scene, Entity entity, uint32_t bone, rtm::vector4f impulse, std::optional<rtm::vector4f> point = std::nullopt);
   void ApplyAngularImpulse(const Scene& scene, Entity entity, uint32_t bone, rtm::vector4f impulse);

   // Makes the character fall (RagdollMode::Falling, with its Strength) from this frame's pose,
   // whether that comes from animation or joint overrides. The bodies start with the speed that would take the skeleton
   // from earlierPose to this frame's pose in elapsed seconds, whatever they were doing before and
   // however long the frame is (see "Going between animation and a fall").
   //
   // earlierPose has one transform per joint, in model space, relative to where the skeleton's
   // entity is this frame. If the entity itself is moving, that movement must be included in
   // earlierPose. A teleport in the same frame then adds no speed.
   //
   // The pose is kept until the next UpdateBeforePhysics. Impulses given in the same frame are
   // added. A character that is already falling is not changed. Returns false, and changes
   // nothing, if elapsed is not positive and finite, if the entity has no Ragdoll or skeleton, or
   // if earlierPose does not have one transform for each joint.
   bool StartMoving(Scene& scene, Entity entity, std::span<const rtm::vqvf> earlierPose, float elapsed);

   // A blast (see RagdollBlast): throws the dynamic bodies around it outwards at once, and
   // knocks down and throws the characters it reaches, bone by bone, as their bodies become dynamic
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

   // A bone mask resolved to a skeleton's joints, a weight per joint.
   struct ResolvedMask {
      std::vector<float> weights;
   };

   // What the system keeps for each character with a Ragdoll.
   struct PendingImpulse {
      rtm::vector4f impulse;
      std::optional<rtm::vector4f> point;
      uint32_t bone = 0;
      bool isAngular = false;
   };

   struct BoneVelocity {
      rtm::vector4f linear = rtm::vector_zero();
      rtm::vector4f angular = rtm::vector_zero();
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
      // Whether physics has the whole pose (RagdollMode::Falling, as last acted on).
      bool isFalling = false;
      // Whether some bones are simulated while animation drives the pose (see "Powered"), and
      // which, by bone, as last chosen.
      bool isPowered = false;
      std::vector<bool> poweredBones;
      // Whether weight applies to every joint, rather than only to the powered bones. True from
      // when the character starts to fall, through getting up, until it is next powered.
      bool isWholeBody = false;
      // Ragdoll::Weight, and how long it takes to go back to 0 once neither falling nor
      // powered: BlendOutTime after a fall, BlendInTime after being powered.
      float weight = 0.0f;
      float blendOutTime = 0.0f;
      // Ragdoll::Recovery and Ragdoll::Deviation (see "Powered").
      float recovery = 1.0f;
      float deviation = 0.0f;
      // Ragdoll::Tone, for the next steps (see "Falling").
      float tone = 0.0f;
      // While falling, by bone: how far each joint is from its nearest limit, in radians, and how
      // fast it is closing on it, in radians per second, as of the last frame that took a physics
      // step; and the time since then, in seconds (see "Weight and tension").
      std::vector<float> limitMargins;
      std::vector<float> closingSpeeds;
      float marginsDeltaTime = 0.0f;
      // While falling, by bone: the load factors of the relaxed springs. Found once, as the fall
      // starts, rather than followed as the body moves as the muscles' are: a pull this weak is not
      // worth working them out each frame for.
      std::vector<float> relaxedLoadFactors;
      // While powered: the animated velocity of each bone, at its centre of mass, that was last
      // passed on to its body. The next physics step adds only the change since then (see
      // "Powered").
      // Empty until there is one.
      std::vector<BoneVelocity> animatedVelocities;
      // Where the animated pose has the bones in the world: in this frame (bones), and in the last
      // frame that took a physics step (previousBones). bonesDeltaTime is the time between the two,
      // in seconds. The animation's velocities are found from these (see "Powered").
      std::vector<RagdollBonePose> bones;
      std::vector<RagdollBonePose> previousBones;
      float bonesDeltaTime = 0.0f;
      // Whether the last frame took a physics step.
      bool hasStepped = false;
      // Joint-local, by joint: the animated pose when the ragdoll took over, which joints without
      // bodies keep; and the pose the ragdoll was last written in, which blending out starts from.
      std::vector<rtm::vqvf> takeoverPose;
      std::vector<rtm::vqvf> ragdollPose;
      // How far the pelvis was above the character's origin when the ragdoll took over: the
      // furthest below the pelvis the character follows it (see "Going between animation and a
      // fall").
      float pelvisHeight = 0.0f;
      // The character's forward (+Z) in the pelvis bone's frame when the ragdoll was built. A
      // float3f rather than a vector4f, which would pad the struct to its 16-byte alignment.
      rtm::float3f pelvisForward = {0.0f, 0.0f, 1.0f};
      // The UpdateBeforePhysics that last saw it, to forget characters whose Ragdoll is gone.
      uint64_t lastUpdate = 0;
      // Impulses and blasts for the next UpdateBeforePhysics (see ApplyImpulse).
      std::vector<PendingImpulse> impulses;
      std::vector<RagdollBlast> blasts;
      // What StartMoving was given, for the next UpdateBeforePhysics: the earlier pose, and how
      // many seconds before this frame's it was. The pose is empty if StartMoving was not called.
      std::vector<rtm::vqvf> earlierPose;
      float earlierTime = 0.0f;
   };

   AssetHandle<RagdollAsset>& RequestRagdoll(AssetId id);
   AssetHandle<SkeletonAsset>& RequestSkeleton(AssetId id);

   // The ragdoll bound to the skeleton, bound the first time it is asked for, reporting why if it
   // cannot be. Null if it cannot.
   const RagdollBinding* FindBinding(AssetId ragdollId, const RagdollAsset& ragdoll, AssetId skeletonId, const SkeletonAsset& skeleton);

   // Destroys the character's ragdoll and puts its controller back, as when its Ragdoll is
   // removed or changed past what can be kept.
   static void Release(PhysicsWorld& physics, Character& character);

   // Starts the character's fall (see "Going between animation and a fall"), from the animated
   // pose, modelPose. If it has no bodies, they are built with poseLeadTime (see Build).
   void StartFalling(Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, std::span<const rtm::vqvf> modelPose, float scale, float poseLeadTime);

   // Powers the character's ragdoll for the coming steps (see "Powered"): chooses its simulated
   // bones, starts a hit reaction if it is hit, and sets their springs towards the animated pose.
   // Returns false, leaving the bones as they were, while its mask is still loading.
   bool UpdatePowered(PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, bool isHit, float deltaTime);

   // Changes each of a powered ragdoll's simulated bodies' velocities by as much as its bone's
   // animated velocity changed since the last call, so that the character's own starts, stops and
   // turns carry the bodies with them (see "Powered"). Bodies made dynamic this frame
   // (isNewlyDynamic, by bone) are given their bone's animated velocity outright.
   static void CarryWithAnimation(PhysicsWorld& physics, Character& character, const std::vector<bool>& isNewlyDynamic, float deltaTime);


   // Writes a powered ragdoll's pose into the skeleton's (see "Powered"), and measures its
   // deviation from the animation.
   void WritePoweredPose(const Scene& scene, const PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, SkeletonPose& pose, float deltaTime);

   // The weights of the mask for the skeleton, resolved the first time they are asked for. Empty
   // (every bone) for a null id; null while the mask loads, or if it failed to.
   const std::vector<float>* FindMaskWeights(AssetId maskId, AssetId skeletonId, const Skeleton& skeleton);

   // Builds the character's ragdoll in its animated pose. With a poseLeadTime, the bodies start
   // slightly before that pose, so that they are drawn in it at the end of the frame (see
   // RagdollSettings).
   static void Build(const Scene& scene, PhysicsWorld& physics, Character& character, const Ragdoll& ragdoll, bool isKinematic, float scale, float poseLeadTime = 0.0f);

   // Moves the character's Transform after its pelvis (see "Going between animation and a
   // fall").
   static void FollowPelvis(Scene& scene, const PhysicsWorld& physics, const Character& character, const Ragdoll& ragdoll, rtm::vector4f pelvis);

   // Blends ragdollPose (joint-local) over the pose's animated pose by weight.
   // The definition of the entity's Ragdoll's asset, or null.
   const RagdollDefinition* FindDefinition(const Scene& scene, Entity entity);
   // The character for entity, made if it has none, for impulses kept until the next update.
   Character& GetCharacter(const Scene& scene, Entity entity);
   // Gives a falling or powered character the impulses and blasts kept for it.
   static void ApplyPending(PhysicsWorld& physics, const Character& character, const Id& id, std::span<const PendingImpulse> impulses, std::span<const RagdollBlast> blasts);

   void BlendIntoPose(const Skeleton& skeleton, SkeletonPose& pose, std::span<const rtm::vqvf> ragdollPose, float weight);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, AssetHandle<RagdollAsset>> m_Ragdolls;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
   std::unordered_map<AssetId, AssetHandle<BoneMaskAsset>> m_Masks;
   // Each powered mask resolved for each skeleton it is used on, by (mask, skeleton).
   std::map<std::pair<AssetId, AssetId>, ResolvedMask> m_ResolvedMasks;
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
