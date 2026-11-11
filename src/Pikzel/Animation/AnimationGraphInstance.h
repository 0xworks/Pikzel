#pragma once

#include "Pikzel/Animation/AnimationGraph.h"

#include <rtm/types.h>

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

// Playing a compiled animation graph (AnimationGraph.h) for one character.
//
// An instance holds everything about the graph that changes as it plays: its graph input values,
// and the playback time of each Play Clip node. The compiled graph holds everything else, and
// is shared by every instance of it.
//
// An update runs in two passes, each following the tree of poses down from the graph's root:
//
//  1. Update moves time on. Play Clips advance their playback, and collect the root motion and
//     events of the stretch they passed over.
//  2. EvaluatePose makes the pose, sampling each clip at its node's time.
//
// Keeping them apart keeps the decisions (cheap and branchy) apart from the pose work (heavy,
// and the same for every joint). It is also what blending will need: a blend of synchronised
// clips must work out their shared time before any of them is sampled. And a character that
// cannot be seen can skip the second pass while its time goes on, so that it is in the right
// place when it is seen again.
//
// The instance never loads anything. The clips are handed to each pass by whoever owns them (the
// AnimationSystem), one for each of the graph's clips, so that the instance holds no pointer
// that could be left dangling when a clip is reloaded.
namespace Pikzel {

class Clip;
class Skeleton;

// A clip event a Play Clip passed in an update: the clip, as an index into the graph's clips,
// and the event, as an index into that clip's events.
struct AnimationGraphEvent {
   uint32_t clip = 0;
   uint32_t event = 0;

   bool operator==(const AnimationGraphEvent&) const = default;
};

class AnimationGraphInstance {
public:
   // An instance of graph, with its graph inputs at their defaults and every clip at its start.
   // graph must outlive it.
   explicit AnimationGraphInstance(const CompiledAnimationGraph& graph);

   const CompiledAnimationGraph& GetGraph() const;

   // Returns false if the graph has no graph input of that name.
   bool SetInput(std::string_view name, float value);
   // One per graph input (CompiledAnimationGraph::GetInputs), in the same order.
   std::span<float> GetInputValues();
   std::span<const float> GetInputValues() const;

   // The first pass: moves the graph's time on by deltaTime seconds. clips holds one clip per
   // graph clip (CompiledAnimationGraph::GetClips), in the same order, or null for one that
   // cannot be played (not loaded, or made for another skeleton): nodes playing it keep their
   // time where it is and move nothing.
   //
   // GetRootMotion and GetEvents then say what happened in this update.
   void Update(std::span<const Clip* const> clips, float deltaTime);

   // The second pass: writes the graph's pose, one joint-local transform per joint of skeleton,
   // into pose. clips is as for Update, and every clip in it must have been made for skeleton. A
   // node whose clip is null gives the rest pose, as does a graph with no nodes.
   void EvaluatePose(std::span<const Clip* const> clips, const Skeleton& skeleton, std::span<rtm::vqvf> pose) const;

   // How far the graph's root motion moved the character in the last update, in the skeleton's
   // model space (see RootMotion.h).
   const rtm::vqvf& GetRootMotion() const;

   // The clip events passed in the last update, in the order they were passed.
   std::span<const AnimationGraphEvent> GetEvents() const;

private:
   rtm::vqvf UpdateNode(uint32_t index, std::span<const Clip* const> clips, float deltaTime);
   void EvaluateNode(uint32_t index, std::span<const Clip* const> clips, const Skeleton& skeleton, std::span<rtm::vqvf> pose) const;

   const CompiledAnimationGraph* m_Graph;
   // [graph inputs | constants], as the compiled graph lays them out.
   std::vector<float> m_Values;
   // Each Play Clip's normalized time, at its node's state index.
   std::vector<float> m_Times;

   rtm::vqvf m_RootMotion;
   std::vector<AnimationGraphEvent> m_Events;
   // The events one node passed. Kept between updates so that it allocates only once.
   std::vector<uint32_t> m_CrossedEvents;
};

}
