#pragma once

#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/Playback.h"

#include <rtm/types.h>

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

// Playing a compiled animation graph (AnimationGraph.h) for one character.
//
// An instance holds everything about the graph that changes as it plays: its graph input values
// (clip inputs among them), the playback time of each Play Clip node, and the poses it blends in.
// The compiled graph holds everything else, and is shared by every instance of it.
//
// An update runs in two passes, each following the tree of poses down from the graph's root:
//
//  1. Update moves time on. Play Clips advance their playback, and collect the root motion and
//     events of the stretch they passed over.
//  2. EvaluatePose makes the pose, sampling each clip at its node's time.
//
// Keeping them apart keeps the decisions (cheap and branchy) apart from the pose work (heavy,
// and the same for every joint). It is also what synchronised blending will need: a blend of
// synchronised clips must work out their shared time before any of them is sampled. And a
// character that cannot be seen can skip the second pass while its time goes on, so that it is
// in the right place when it is seen again.
//
// Both passes make the same choice at a node that takes poses: an input at a negligible weight
// (see NegligibleBlendWeight) is skipped, neither moving its time on nor being sampled. A Blend
// Space can skip any sample; a Layered Blend or Additive only its second, since its base shows
// at every weight. This relies on the weights not changing between
// the passes, which holds as long as graph inputs are set before Update rather than between it
// and EvaluatePose.
//
// A Blend Space works out which samples it mixes, and by how much (GetMixedInputs), once for each
// pass, so the passes need know nothing of where the weights came from.
//
// A synchronised Blend Space is where the first pass earns its keep. Before any clip beneath it moves,
// it works out how fast their shared time goes (GetRate), moves that time on, and then has every
// Play Clip beneath it play exactly that stretch of normalized time, rather than its own. Beneath a
// sample left out of synchronisation (see AnimationNodes.h) is outside the group, as if no
// synchronised Blend Space were above it.
// Whether a Blend Space is synchronised is a value like its point, so it too must not change between
// the passes.
//
// The instance never loads anything. It says which clip each clip slot plays (GetClips), and the
// clips are handed to each pass by whoever owns them (the AnimationSystem), one for each slot,
// so that the instance holds no pointer that could be left dangling when a clip is reloaded.
// Bone masks are handed to EvaluatePose the same way, already resolved to a weight per joint of
// the skeleton being posed.
//
// A clip node given a clip of the wrong kind, an additive clip where a full pose is wanted or
// the other way round (see AnimationNodes.h), treats it as no clip at all: adding a full pose
// as a difference, or showing a difference as a pose, would fling the joints about. A clip
// node with no clip gives the rest pose, or, where an additive pose is wanted, identity, which
// adds nothing.
//
// A clip input given another clip as the graph plays changes what its nodes play, not where
// they are: a Play Clip keeps its normalized time, so a walk swapped for another walk carries on
// from the same point in its cycle.
namespace Pikzel {

class Clip;
class Skeleton;

// A clip event a Play Clip passed in an update: the clip, as a clip slot (whose clip is the
// instance's GetClips()[clip]), and the event, as an index into that clip's events.
struct AnimationGraphEvent {
   uint32_t clip = 0;
   uint32_t event = 0;

   bool operator==(const AnimationGraphEvent&) const = default;
};

// What one node of a playing graph is doing, for tools that show it (see InspectNodes).
struct AnimationNodeState {
   // How much the node's pose shows in the graph's pose, from 0 to 1: the product of the
   // weights on the way down to it from the root. A Blend Space's samples get their weights'
   // shares of the Blend Space's share; a Layered Blend's or Additive's base gets all of the node's
   // share, as it shows at every weight, and its layer weight of it. 0 means the node is not in
   // use: neither played nor sampled, because an input above it is at a negligible weight.
   //
   // A bone mask is not counted, as it weighs each joint differently, and nor is a mask that
   // cannot be used, which leaves a layer out of the pose though its time still moves.
   float weight = 0.0f;
   // A Play Clip's normalized time, a Sample Clip's (clamped to [0, 1]), or, while it is
   // synchronised, a Blend Space's shared time. Nothing for other nodes.
   std::optional<float> time;
   // The weight of a Layered Blend or Additive, clamped to [0, 1] as it is used.
   std::optional<float> blendWeight;
   // A Blend Space's point (Y is 0 for one of one dimension).
   std::optional<std::array<float, 2>> point;
   // Whether a Blend Space is synchronised.
   bool isSynchronised = false;

   bool operator==(const AnimationNodeState&) const = default;
};

class AnimationGraphInstance {
public:
   // An instance of graph, with its graph inputs at their defaults and every clip at its start.
   // graph must outlive it.
   explicit AnimationGraphInstance(const CompiledAnimationGraph& graph);

   const CompiledAnimationGraph& GetGraph() const;

   // Returns false if the graph has no graph input of that name. A Bool input is stored as 1 or
   // 0 (see AnimationValueType), and the float overload sets any input, a Bool to the value as given.
   bool SetInput(std::string_view name, float value);
   bool SetInput(std::string_view name, bool value);
   // One per graph input (CompiledAnimationGraph::GetInputs), in the same order.
   std::span<float> GetInputValues();
   std::span<const float> GetInputValues() const;

   // Returns false if the graph has no clip input of that name. A null clip leaves the nodes
   // playing the input in the rest pose.
   bool SetClipInput(std::string_view name, AssetId clip);
   // One per clip input (CompiledAnimationGraph::GetClipInputs), in the same order.
   std::span<AssetId> GetClipInputValues();
   std::span<const AssetId> GetClipInputValues() const;
   // The clip of every clip slot: the clip inputs' current clips, then the clips chosen on
   // nodes. What Update and EvaluatePose must be given clips for.
   std::span<const AssetId> GetClips() const;

   // The first pass: moves the graph's time on by deltaTime seconds. clips holds one clip per
   // clip slot (GetClips), in the same order, or null for one that cannot be played (none, not
   // loaded, or made for another skeleton): nodes playing it keep their time where it is and
   // move nothing.
   //
   // GetRootMotion and GetEvents then say what happened in this update.
   void Update(std::span<const Clip* const> clips, float deltaTime);

   // The second pass: writes the graph's pose, one joint-local transform per joint of skeleton,
   // into pose. clips is as for Update, and every clip in it must have been made for skeleton. A
   // node whose clip is null gives the rest pose (identity, if it gives an additive pose), as
   // does a graph with no nodes.
   //
   // masks holds a bone mask for each mask slot (CompiledAnimationGraph::GetMasks), in the same
   // order: a weight per joint of skeleton (see ResolveBoneMask), or empty for a mask that cannot
   // be used (not loaded, or not a bone mask), which leaves the layer of the nodes using it out
   // altogether, as a missing clip leaves out its pose. It may be left empty for a graph with no
   // masks.
   //
   // Not const: blending needs poses to hold its inputs in, which the instance keeps so that it
   // allocates them only once (or again, for a skeleton with more joints).
   //
   // Throws std::invalid_argument if clips or masks is not one per slot, a mask is neither empty
   // nor one weight per joint, or pose is not one transform per joint.
   void EvaluatePose(std::span<const Clip* const> clips, const Skeleton& skeleton, std::span<rtm::vqvf> pose, std::span<const std::span<const float>> masks = {});

   // How far the graph's root motion moved the character in the last update, in the skeleton's
   // model space (see RootMotion.h).
   const rtm::vqvf& GetRootMotion() const;

   // The clip events passed in the last update, in the order they were passed.
   std::span<const AnimationGraphEvent> GetEvents() const;

   // The state of every node of the compiled graph, in the graph's order, as the instance stands
   // now: what the last update left, under the graph input values set since. For tools, such as
   // the graph editor showing a character's graph as it plays; it allocates, and is not needed
   // to play the graph. Its weights make the same choices of inputs as the passes do.
   std::vector<AnimationNodeState> InspectNodes() const;

private:
   // A sample a Blend Space mixes, its weight, and whether it shares a sync group's time.
   struct MixedInput {
      uint32_t node = 0;
      float weight = 0.0f;
      bool isSynchronised = true;
   };

   // The samples a Blend Space mixes, in the order they are mixed, with weights that add up to 1.
   // Samples at a negligible weight are left out, and the others' weights scaled up to make up
   // for them. At most three are mixed (a triangle's corners), so they fit in a small array
   // rather than a vector, which would allocate.
   struct MixedInputs {
      std::array<MixedInput, MaxBlendSpaceWeights> inputs;
      uint32_t count = 0;

      std::span<const MixedInput> Get() const;
   };

   MixedInputs GetMixedInputs(const AnimationGraphNode& node) const;
   // A Blend Space's point, from its X and Y value slots.
   std::array<float, 2> GetBlendSpacePoint(const AnimationGraphNode& node) const;
   void InspectNode(uint32_t index, float weight, std::span<AnimationNodeState> states) const;
   // sync is the stretch of shared time a synchronised Blend Space above the node played in this
   // update, or null when the node is in no synchronised Blend Space.
   rtm::vqvf UpdateNode(uint32_t index, std::span<const Clip* const> clips, float deltaTime, const PlaybackSpan* sync);
   std::optional<float> GetRate(uint32_t index, std::span<const Clip* const> clips) const;
   // Reports the clip events a Play Clip passed over span, and returns its root motion over it.
   rtm::vqvf PlaySpan(const AnimationGraphNode& node, const Clip& clip, const PlaybackSpan& span);
   void EvaluateNode(uint32_t index, std::span<const Clip* const> clips, std::span<const std::span<const float>> masks, const Skeleton& skeleton, std::span<rtm::vqvf> pose, uint32_t poseBuffer);
   // A node's weight, clamped to [0, 1].
   float GetBlendWeight(const AnimationGraphNode& node) const;
   // A clip node's clip, or null if it has none, or one of the wrong kind (additive or not).
   static const Clip* FindClip(const AnimationGraphNode& node, std::span<const Clip* const> clips);
   bool IsSynchronised(const AnimationGraphNode& node) const;
   // The normalized time of the Play Clip that leads the node's pose: the clip itself, for a
   // Blend Space the leader of its heaviest sample, and for a Layered Blend or Additive
   // that of its base. Nothing if no Play Clip is beneath it.
   std::optional<float> GetLeaderTime(uint32_t index) const;

   const CompiledAnimationGraph* m_Graph;
   // [graph inputs | constants], as the compiled graph lays them out.
   std::vector<float> m_Values;
   // [clip inputs | clips chosen on nodes], likewise.
   std::vector<AssetId> m_Clips;
   // Each Play Clip's normalized time, and each Blend Space's shared time, at its node's state index.
   std::vector<float> m_Times;
   // The poses nodes hold their inputs other than their first in: GetPoseBufferCount() of them,
   // one after another, each of the skeleton's joint count.
   std::vector<rtm::vqvf> m_PoseBuffers;

   rtm::vqvf m_RootMotion;
   std::vector<AnimationGraphEvent> m_Events;
   // The events one node passed. Kept between updates so that it allocates only once.
   std::vector<uint32_t> m_CrossedEvents;
};

}
