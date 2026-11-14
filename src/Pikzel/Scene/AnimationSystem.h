#pragma once

#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Scene/Entity.h"

#include <rtm/types.h>

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace Pikzel {

class Clip;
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
// graph is not loaded yet stands in its rest pose, and a clip made for another skeleton is not
// played. A graph's bone masks are resolved, from weights by joint name to a weight per joint,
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
// Sockets
// -------
// Once every skeleton is posed, each entity attached to a joint (see Socket) is given the joint's
// transform from its parent's pose, which Scene then places it through. That is the last step of
// Update, so attached entities follow this update's pose, root motion included, once world
// transforms are updated.
//
// Characters are independent of each other, so this loop is the natural first job for a job
// system once there is one.
class AnimationSystem {
public:
   // Skeletons are loaded through assets, which must outlive the system.
   explicit AnimationSystem(AssetManager& assets);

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
   // anything.
   void Update(Scene& scene, float deltaTime, bool willApplyRootMotion = true);

   // Moves each Animator's entity by the RootMotion from the last Update. The motion is taken
   // from the skeleton's model space (its SkeletonPose entity's) to the Animator entity's,
   // and applied before its Transform, so that the character moves the way it faces, and scaled
   // with it. Call it after Update and before Scene::UpdateWorldTransforms.
   //
   // It is separate from Update because not everything that plays animation wants the scene
   // changed by it. The editor plays clips while a scene is being edited, and moving
   // characters there would change the scene being saved; a character controller will want to
   // take the movement and decide itself where the character can go.
   void ApplyRootMotion(Scene& scene) const;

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

   // The clip, if it has loaded and was made for the skeleton; null otherwise, reporting once
   // a clip made for another skeleton.
   const Clip* FindPlayableClip(AssetId clipId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The mask's weight for each joint of the skeleton, resolved the first time it is asked for
   // (reporting joints it names that the skeleton does not have); empty if the mask has not
   // loaded, or failed to.
   std::span<const float> FindMaskWeights(AssetId maskId, AssetId skeletonId, const SkeletonAsset& skeleton);

   // The graph's IK chains resolved against the skeleton (see ResolveIKChains), the first time
   // they are asked for, reporting any that cannot be.
   std::span<const ResolvedIKChain> FindIKChains(AssetId graphId, const AnimationGraphAsset& graph, AssetId skeletonId, const SkeletonAsset& skeleton);

   // Plays the Animator's clip, or its graph, for deltaTime seconds, into the joint-local pose.
   // Returns false, leaving the pose as it is, if there is nothing to play yet.
   bool PlayClip(Animator& animator, AssetId skeletonId, const SkeletonAsset& skeleton, float deltaTime, std::span<rtm::vqvf> localPose);
   // entity is the Animator's, and skeletonEntity that of the SkeletonPose it plays, whose space
   // targets are taken into.
   bool PlayGraph(const Scene& scene, Entity entity, Entity skeletonEntity, Animator& animator, AssetId skeletonId, const SkeletonAsset& skeleton, float deltaTime, bool willApplyRootMotion, std::span<rtm::vqvf> localPose);

   // Gives each Socket its joint's transform from its parent's pose (see "Sockets" above).
   void UpdateSockets(Scene& scene);

   AssetManager& m_Assets;
   std::unordered_map<AssetId, AssetHandle<SkeletonAsset>> m_Skeletons;
   std::unordered_map<AssetId, AssetHandle<ClipAsset>> m_Clips;
   std::unordered_map<AssetId, AssetHandle<AnimationGraphAsset>> m_Graphs;
   std::unordered_map<AssetId, AssetHandle<BoneMaskAsset>> m_Masks;
   // Each mask's weights for each skeleton it is used on, by (mask, skeleton).
   std::map<std::pair<AssetId, AssetId>, std::vector<float>> m_MaskWeights;
   // Each graph's IK chains for each skeleton it plays on, by (graph, skeleton).
   std::map<std::pair<AssetId, AssetId>, std::vector<ResolvedIKChain>> m_IKChains;
   // Each Animator's graph instance, by its entity's Id.
   std::unordered_map<Id, GraphPlayer> m_GraphPlayers;
   uint64_t m_UpdateCount = 0;
   // Clips an Animator has asked to play on a skeleton they were not made for, each reported
   // once.
   std::unordered_set<AssetId> m_MismatchedClips;
   // The entities of Animators with no skeleton to play, each reported once.
   std::unordered_set<Id> m_AnimatorsWithoutSkeleton;
   // The entities of Sockets whose joint cannot be found, each reported once.
   std::unordered_set<Id> m_UnresolvedSockets;
   // A clip's joint-local pose, before it is taken to model space. Kept between updates so
   // that it allocates only when a bigger skeleton comes along.
   std::vector<rtm::vqvf> m_LocalPose;
   // The events an Animator's clip passed, as indices into the clip's events. Kept between
   // updates for the same reason.
   std::vector<uint32_t> m_CrossedEvents;
   // The clips of the graph being played, one per clip slot, and its masks, one per mask slot,
   // for the instance. Kept for the same reason.
   std::vector<const Clip*> m_GraphClips;
   std::vector<std::span<const float>> m_GraphMasks;
   // The values of the graph's target inputs, in the skeleton's model space. Kept for the same
   // reason.
   std::vector<std::optional<rtm::vqvf>> m_GraphTargets;
};

}
