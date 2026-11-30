#pragma once

#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Pikzel {

class Clip;
class JobPool;
class Scene;
class Skeleton;
struct Animator;
struct SkeletonPose;

// One IK node's solved chain, for tools that draw it (see AnimationSystem::InspectIK), in world
// space.
struct IKDebugChain {
   // Each joint of the chain, as posed, root first.
   rtm::vector4f target;
   std::optional<rtm::vector4f> pole;
   std::vector<rtm::vector4f> joints;
   bool isReached = false;
};

// Poses every skeleton in a scene (each SkeletonPose), for the renderer and anything else that
// reads the pose: first in its rest pose, then with the graph or clip of the Animator that
// plays it, if it has one. Each Animator also gets how far root motion moved the character
// and which clip events it passed.
//
// The system finds skeletons, clips, graphs and bone masks through the AssetManager, loading
// them in the background the first time they are asked for. A skeleton that is not loaded yet
// has no pose (and its skinned meshes are not drawn) until it is; one whose Animator's clip or
// graph is not loaded yet stands in its rest pose. A graph's bone masks are resolved, from weights by joint name to a weight per joint,
// once for each skeleton they are used on; a layer whose mask has not loaded yet is left out. The
// Animation subsystem itself (Animation/) loads nothing and knows nothing of scenes; this is
// where the two meet.
//
// An Animator that plays a graph has an AnimationGraphInstance, which the system owns, keyed by
// the Animator's entity: the instance holds the graph's playback times, which are runtime state,
// not part of the scene, and its input values, which each update copies from the Animator's
// Inputs and ClipInputs (falling back to the graph's defaults), so that the Animator is where
// they are set. It is made the first time the Animator plays
// its graph, made again when the graph changes (another graph chosen, or the graph recompiled),
// and dropped when the Animator, or its entity, is gone.
//
// Retargeting
// -----------
// A clip made for another skeleton than the one it plays on is retargeted to it (see
// Animation/Retarget.h) the first time it is asked for there, and the retargeted clip kept for as
// long as the clip and both skeletons last, so that every character with that skeleton plays the
// one copy, and playing it costs no more than playing the skeleton's own clips. Retargeting is done
// on the frame a clip is first played, and is quick: about a millisecond, in a release build, for
// ten seconds of a Mixamo character's animation. The
// Retarget between the two skeletons, which the clips share, is kept likewise. Everything that
// works with clips once they are sampled (blending, state machines, IK, root motion, events) never
// knows a clip was retargeted.
//
// The joints a graph's IK nodes and bone masks name are written against the skeleton each was
// authored on, and on a character of another rig are found through the same Retarget from that
// skeleton to the character's (see ReferenceSkeleton). Sockets are not: a Socket names a joint of
// its parent's own skeleton, chosen from that skeleton's joints, so there is nothing to map from.
// The editor maps one once, when it moves it to a character of another rig (RetargetAttachment).
//
// IK
// --
// A graph's IK nodes name their joints, which are resolved against each skeleton the graph plays
// on once, as bone masks are, reporting any that cannot be. Their targets are graph inputs the
// Animator gives entities (Targets) or fixed transforms (TargetTransforms), and the system turns
// each into the skeleton's model space (the space of the entity holding its SkeletonPose) between
// the graph's two passes: after Update, once this update's root motion is known, and before
// EvaluatePose, where IK solves. The order matters. Root motion moves the character after the
// pose is made, so a target converted through where the character was would be off by one
// update's motion, and a hand held on a handle as the character walks past would slide along it.
// So the conversion uses the character as root motion will leave it, when root motion is going to
// be applied (see Update).
//
// World transforms are worked out from the Transforms afresh for each target (and skeleton),
// rather than read from WorldTransform, so that a target moved by gameplay earlier in the frame,
// before Scene::UpdateWorldTransforms, is followed without a frame's lag. Each is a short walk up
// the hierarchy. A target that is itself attached to a joint (one hand reaching for a weapon held
// in the other) still lags a frame, as sockets follow joints only after posing; ordering
// characters and their IK by such dependencies is left until a game needs it.
//
// Motion warping
// --------------
// Once a character's root motion for the update is known, it is warped if it is in a clip's warp
// window whose name has a target in the Animator's WarpTargets (see Animation/MotionWarping.h).
// The target is where gameplay wants the Animator's entity; root motion moves the skeleton's
// entity, so the target is taken to where the skeleton's entity would then be, and into the
// skeleton's model space as it is now, which is the space root motion is in. With a graph, the
// first window played that has a target is the one warped; two warped moves at once would ask
// for the character to be in two places. Warping comes before IK targets are taken into the
// skeleton's space, which needs the update's final root motion.
//
// Sockets
// -------
// Once every skeleton is posed, each entity attached to a joint (see Socket) is given the joint's
// transform from its parent's pose, which Scene then places it through. That is the last step of
// Update, so attached entities follow this update's pose, root motion included, once world
// transforms are updated.
//
// Threading
// ---------
// Characters are independent of each other, so Update poses them in parallel, on the job pool the
// system is given (see Core/JobPool.h), in three steps:
//
//  1. Gather (serial). One pass over the Animators, in scene order, does everything that touches
//     the system's shared state: requesting skeletons, clips, graphs and masks, retargeting clips,
//     resolving masks and IK chains, making graph instances, and reporting problems. Each
//     Animator with something to play becomes a Character holding all that evaluating it needs.
//  2. Evaluate (ParallelFor over the characters). Each advances its clip or graph, takes its IK
//     targets into its skeleton's space and poses its skeleton, writing only its own Animator,
//     SkeletonPose and graph instance. It reads other entities' Transforms and Sockets, for IK
//     targets, which nothing writes during this step, and changes nothing about the scene's
//     structure. No two characters share a SkeletonPose, as an Animator never plays a skeleton
//     another Animator plays (see FindAnimatedSkeleton).
//  3. Finish (serial). Graph instances no Animator played are dropped, and sockets updated.
//
// The caches are filled lazily, the first time something is asked for, which is why the gather
// step exists: a cache filled from several threads at once would need locks, and whatever it
// reported would come out in a different order every run. The rest pose pass before the gather,
// and ApplyRootMotion, which walks hierarchies whose Transforms it writes, stay serial; both are
// cheap next to evaluating.
//
// Each character is posed from its own state alone, and nothing is combined across characters,
// so the poses are the same, bit for bit, whatever the number of threads and whichever thread
// posed which character. With a pool of no workers, Update runs entirely on the calling thread.
class AnimationSystem {
public:
   // Skeletons are loaded through assets, and characters are posed on jobs (see "Threading"
   // above), both of which must outlive the system.
   AnimationSystem(AssetManager& assets, JobPool& jobs);

   // Loads every skeleton, clip, graph and bone mask the scene uses, waiting until they have loaded
   // (or failed), so that the next Update poses every character. For when a scene is opened.
   void LoadAssets(const Scene& scene);

   // Forgets the given skeletons, clips, graphs and bone masks, so that they are loaded again
   // when next needed: for after they have been recompiled. Instances of a graph that changed are
   // made again, carrying over what they can (see AnimationGraphInstance::CarryOver): the state
   // each state machine is in, and the times of clips still in the graph. Call
   // AssetManager::Invalidate as well.
   void InvalidateAssets(std::span<const AssetId> ids);

   // Forgets every skeleton, clip, graph and bone mask, and every graph instance, for when the
   // scene is replaced.
   void ReleaseAssets();

   // Poses every skeleton that has loaded in its rest pose, then advances every Animator's
   // clip by deltaTime seconds (times its speed) and poses its skeleton with it. A deltaTime
   // of 0 poses them where they are. Each Animator's RootMotion and Events are set to what
   // happened in this update.
   //
   // willApplyRootMotion says whether ApplyRootMotion will move the characters by this update's
   // root motion, so that IK targets can be converted through where the characters will be (see
   // "IK" above): true for a game, false for an editor that plays animation without moving
   // anything. An Animator whose IsRootMotionApplied is off is never moved, either way.
   void Update(Scene& scene, float deltaTime, bool willApplyRootMotion = true);

   // Moves each Animator's entity by the RootMotion from the last Update, unless the Animator's
   // IsRootMotionApplied is off. The motion is taken
   // from the skeleton's model space (its SkeletonPose entity's) to the Animator entity's,
   // and applied before its Transform, so that the character moves the way it faces, and scaled
   // with it. Call it after Update and before Scene::UpdateWorldTransforms.
   //
   // It is separate from Update because not everything that plays animation wants the scene
   // changed by it. The editor plays clips while a scene is being edited, and moving
   // characters there would change the scene being saved; a character controller will want to
   // take the movement and decide itself where the character can go.
   void ApplyRootMotion(Scene& scene) const;

   // Gives each Socket its joint's transform from its parent's pose (see "Sockets" above). Update
   // does this last; call it again after changing a pose afterwards, as the RagdollSystem does
   // once physics has moved the limbs (see World.h).
   void UpdateSockets(Scene& scene);

   // Sets each skeleton's JointOverrides over its pose (see Scene/Components/SkeletonPose.h).
   // Update does this once every Animator has posed its skeleton, before the sockets follow.
   void ApplyJointOverrides(Scene& scene);

   // The clip, if it has loaded; null while it loads, or if it failed to. Starts loading it
   // the first time it is asked for. For tools that show a clip's length and frames, such as
   // the editor's clip viewer.
   const ClipAsset* FindClip(AssetId id);

   // The skeleton, if it has loaded; null while it loads, or if it failed to. Starts loading it
   // the first time it is asked for. For tools that list a skeleton's joints, such as the
   // editor's properties panel choosing the joint a Socket attaches to.
   const SkeletonAsset* FindSkeleton(AssetId id);

   // The graph instance the Animator on entity plays, if it plays a graph that has loaded; null
   // otherwise. For tools that show its state, such as the editor's properties panel, which
   // lists its graph's inputs. Set inputs on the Animator, not here: each update overwrites the
   // instance's from it. Valid until the next Update.
   AnimationGraphInstance* FindGraphInstance(const Scene& scene, Entity entity);

   // What each IK node of the graph the Animator on entity plays solved in the last update, in
   // world space, for tools that draw it: one per node that solved, leaving out those skipped or
   // without a chain or target. Call it after Scene::UpdateWorldTransforms, as the pose is placed
   // through the skeleton entity's WorldTransform. Empty for an entity with no graph playing.
   std::vector<IKDebugChain> InspectIK(const Scene& scene, Entity entity) const;

private:
   // An Animator's graph instance, and the graph asset it is an instance of, which the handle
   // keeps loaded for as long as the instance refers to it.
   struct GraphPlayer {
      AssetHandle<AnimationGraphAsset> graph;
      std::unique_ptr<AnimationGraphInstance> instance;
      // The clip each of the instance's clip slots last played. A clip input given a clip that
      // is still loading keeps playing this one until it has loaded, rather than dropping to the
      // rest pose for the frames in between.
      std::vector<AssetId> shownClips;
      // The clip each slot plays and the weights of each mask in this update, resolved in the
      // gather step for the evaluate step to read. Kept between updates, so that they allocate
      // only when the graph changes.
      std::vector<const Clip*> clips;
      std::vector<std::span<const float>> masks;
      // The Update that last played it, to drop those no Animator plays any more.
      uint64_t lastUpdate = 0;
      // While its graph is being loaded again after being recompiled: the instance of the old
      // graph, and the old graph, kept alive for the new instance to carry over from.
      AssetHandle<AnimationGraphAsset> previousGraph;
      std::unique_ptr<AnimationGraphInstance> previous;
   };

   AssetHandle<SkeletonAsset>& RequestSkeleton(AssetId id);
   AssetHandle<ClipAsset>& RequestClip(AssetId id);
   AssetHandle<AnimationGraphAsset>& RequestGraph(AssetId id);
   AssetHandle<BoneMaskAsset>& RequestMask(AssetId id);
   AssetHandle<RagdollAsset>& RequestJointLimits(AssetId id);

   // The clip, if it has loaded, for the skeleton: the clip itself if it was made for the
   // skeleton, or else retargeted to it (see "Retargeting" above). Null while the clip, or the
   // skeleton it was made for, is loading, or if it cannot be played on the skeleton, which is
   // reported once.
   const Clip* FindPlayableClip(AssetId clipId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The Retarget from one skeleton to another, made the first time it is asked for.
   const Retarget& FindRetarget(AssetId sourceId, const SkeletonAsset& source, AssetId targetId, const SkeletonAsset& target);

   // The reference skeleton (see Animation/Retarget.h) for joint names written against
   // referenceId, resolved on the skeleton: empty, so that names are found as they are, when there
   // is no reference, it is the skeleton itself, or it failed to load; nothing while it is loading.
   std::optional<ReferenceSkeleton> FindReferenceSkeleton(AssetId referenceId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The mask's weight for each joint of the skeleton, resolved the first time it is asked for,
   // through the skeleton the mask was authored against (reporting joints it names that cannot be
   // found); empty if the mask, or that skeleton, has not loaded.
   std::span<const float> FindMaskWeights(AssetId maskId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The graph's IK chains resolved against the skeleton (see ResolveIKChains), through the
   // skeleton the graph was authored against, the first time they are asked for, reporting any
   // that cannot be. Empty while the graph's skeleton is loading.
   std::span<const ResolvedIKChain> FindIKChains(AssetId graphId, const AnimationGraphAsset& graph, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The ragdoll's joint limits for each joint of the skeleton (see MakeIKJointLimits), made the
   // first time they are asked for; empty while the ragdoll loads, or if it failed to.
   std::span<const IKJointLimit> FindJointLimits(AssetId ragdollId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // One character to pose in an update's evaluate step (see "Threading" above): everything
   // that evaluating it needs, resolved in the gather step. The pointers are valid until the end
   // of the update.
   struct Character {
      Animator* animator = nullptr;
      // The Animator's entity, which root motion moves, and whose warp targets are its own.
      Entity entity;
      SkeletonPose* pose = nullptr;
      // The entity of the SkeletonPose, whose space IK targets are taken into.
      Entity skeletonEntity;
      const SkeletonAsset* skeleton = nullptr;
      // What it plays: a clip, or else a graph through its player.
      const Clip* clip = nullptr;
      GraphPlayer* player = nullptr;
      std::span<const ResolvedIKChain> chains;
      std::span<const IKJointLimit> jointLimits;
   };

   // Buffers that evaluating a character fills in (see Evaluate), made once for each range of
   // characters a job evaluates.
   struct EvaluationScratch;

   // The gather step for one Animator: resolves what its clip, or its graph, needs to play, into
   // character. Returns false if there is nothing to play yet. Serial: these look up and fill the
   // system's shared caches, and report problems.
   bool GatherClip(const Animator& animator, AssetId skeletonId, const SkeletonAsset& skeleton, Character& character);
   bool GatherGraph(const Scene& scene, Entity entity, const Animator& animator, AssetId skeletonId, const SkeletonAsset& skeleton, Character& character);

   // The evaluate step for one character: advances its clip or graph by deltaTime seconds and
   // poses its skeleton. Static, so that it cannot reach the system's caches, and it writes only
   // the character's own Animator, SkeletonPose and graph instance (and scratch), which is what
   // lets characters be evaluated on several threads at once. It reads other entities'
   // Transforms and Sockets, for IK targets, which nothing writes during the step.
   static void Evaluate(const Scene& scene, const Character& character, float deltaTime, bool willApplyRootMotion, EvaluationScratch& scratch);

   AssetManager& m_Assets;
   JobPool& m_Jobs;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
   std::unordered_map<AssetId, AssetHandle<ClipAsset>> m_Clips;
   std::unordered_map<AssetId, AssetHandle<AnimationGraphAsset>> m_Graphs;
   std::unordered_map<AssetId, AssetHandle<BoneMaskAsset>> m_Masks;
   // Ragdolls whose joint limits Animators' IK keeps within (Animator::JointLimits).
   std::unordered_map<AssetId, AssetHandle<RagdollAsset>> m_JointLimitRagdolls;
   // Each ragdoll's joint limits for each skeleton they are used on, by (ragdoll, skeleton).
   std::map<std::pair<AssetId, AssetId>, std::vector<IKJointLimit>> m_JointLimits;
   // Each mask's weights for each skeleton it is used on, by (mask, skeleton).
   std::map<std::pair<AssetId, AssetId>, std::vector<float>> m_MaskWeights;
   // Each Retarget, by (source skeleton, target skeleton).
   std::map<std::pair<AssetId, AssetId>, Retarget> m_Retargets;
   // A clip retargeted to a skeleton, and the skeleton the clip was made for.
   struct RetargetedClip {
      AssetId source;
      Clip clip;
   };
   // Each retargeted clip, by (clip, target skeleton). A map's elements stay where they are as
   // others are added, so the graph instances' clip pointers stay valid until it is invalidated.
   std::map<std::pair<AssetId, AssetId>, RetargetedClip> m_RetargetedClips;
   // Each graph's IK chains for each skeleton it plays on, by (graph, skeleton).
   std::map<std::pair<AssetId, AssetId>, std::vector<ResolvedIKChain>> m_IKChains;
   // Each Animator's graph instance, by its entity's Id.
   std::unordered_map<Id, GraphPlayer> m_GraphPlayers;
   uint64_t m_UpdateCount = 0;
   // Clips that cannot be played on a skeleton, by (clip, skeleton), each reported once.
   std::set<std::pair<AssetId, AssetId>> m_UnplayableClips;
   // The entities of Animators with no skeleton to play, each reported once.
   std::unordered_set<Id> m_AnimatorsWithoutSkeleton;
   // The entities of Sockets whose joint cannot be found, each reported once.
   std::unordered_set<Id> m_UnresolvedSockets;
   // The animated pose of the skeleton whose overrides are being applied, and which of its joints
   // have moved (see ApplyJointOverrides), kept so that they allocate only for a bigger skeleton.
   std::vector<rtm::vqvf> m_AnimatedPose;
   std::vector<uint8_t> m_IsJointMoved;
   // The characters gathered in this update. Kept between updates so that it allocates only when
   // there are more characters than before, and emptied at the end of each, as it points into the
   // scene.
   std::vector<Character> m_Characters;
};

}
