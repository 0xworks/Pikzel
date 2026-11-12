#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <string_view>

// The animation graph's node types, as authored: what each node's properties are, and how they
// are registered with the node graph framework (see docs/NodeGraph.md).
//
// An animation graph ("anim") is a tree of poses flowing into one output node. Poses come from
// two sources, and are combined by blending:
//
//  - Play Clip plays a clip as the Animator does: its time moves on by itself, at a speed, and
//    loops or stops at the end. It gives the graph root motion and clip events.
//  - Sample Clip shows a clip at a time given to it, from a graph input or a value on the node. It
//    has no time of its own, so, like scrubbing a clip in the clip viewer, it moves nothing and fires nothing.
//  - Blend mixes two poses by a weight, and their root motion with them (see Blend.h). An input
//    at no weight is not used at all: a Play Clip there is neither sampled nor played, and keeps
//    its time until the weight brings it back. A synchronised Blend plays every clip beneath it
//    at one shared normalized time, so that a walk and a run keep their feet together.
//
// It is a tree, not merely a graph with no cycles: each pose is used once. A Play Clip whose pose
// fed two blends would be asked to move its time on twice in one update.
//
// Which clip a Play Clip or Sample Clip plays is an input too, of the pin type "anim.Clip". Left
// unlinked, it is a clip chosen on the node, fixed when the graph is compiled. Linked to a clip
// graph input, it is whichever clip gameplay (or the Animator) gives that input, so that one
// graph can serve characters that move alike but have clips of their own: a locomotion graph
// whose walk is a "Walk" input, given a soldier's walk on one character and a zombie's on
// another.
//
// These are the authored properties only. How the nodes run is the animation graph compiler's
// business (AnimationGraph.h).
namespace Pikzel {

class NodeRegistry;

inline constexpr std::string_view AnimationGraphKind = "anim";

// The pin type of a pose: one transform per joint of the character's skeleton. It has no
// FieldType, so a pose input cannot hold a value written on the node, only be linked.
inline constexpr std::string_view PosePinType = "anim.Pose";

// The pin type of a clip: a Guid naming a clip asset. A pin type of its own, rather than "Guid",
// so that a clip input can be linked only to a clip, not to a Guid naming some other asset.
inline constexpr std::string_view ClipPinType = "anim.Clip";

inline constexpr std::string_view PlayClipNodeType = "anim.playClip";
inline constexpr std::string_view SampleClipNodeType = "anim.sampleClip";
inline constexpr std::string_view BlendNodeType = "anim.blend";
inline constexpr std::string_view OutputPoseNodeType = "anim.output";

struct PlayClipNode {
   AssetId Clip;
   // 1 plays the clip as authored, 2 twice as fast, and a negative speed backwards. An input,
   // so that gameplay can drive it through a graph input.
   float Speed = 1.0f;
   bool IsLooping = true;
};

struct SampleClipNode {
   AssetId Clip;
   // How far through the clip to show it, from 0 (its start) to 1 (its end): normalized time, as
   // everywhere in the animation system (see Playback.h). An input, normally linked to a
   // graph input.
   float Time = 0.0f;
};

// Blends its "a" and "b" poses: 0 gives a, 1 gives b. The weight is clamped to [0, 1] when the
// graph plays, so a graph input that overshoots does not extrapolate the pose.
//
// Unsynchronised, each Play Clip beneath keeps its own time, which suits poses that have nothing
// to do with each other (an idle and a wave). Blending a walk with a run of another length that
// way lets their feet drift apart, the walk's left foot landing while the run's right one does.
//
// Synchronised, the Blend keeps one normalized time for everything beneath it, and every Play
// Clip there plays at that time, so a contact at the same fraction of each cycle happens at the
// same moment. The shared time moves at a blend of the clips' rates (see AnimationGraphInstance),
// so the result slides from the walk's pace to the run's as the weight moves. This relies on the
// clips being authored with their contacts at the same fractions of their cycles, as locomotion
// cycles normally are; matching named sync markers, which lifts that, is a later step.
//
// Synchronise is an input, so a Bool graph input can turn it on and off as the graph plays.
struct BlendNode {
   float Weight = 0.5f;
   bool IsSynchronised = false;
};

// The graph's result: the pose linked into it is the character's.
struct OutputPoseNode {};

// Registers the "anim" graph kind, the "anim.Pose" pin type, and the nodes above.
void RegisterAnimationNodes(NodeRegistry& registry);

}
