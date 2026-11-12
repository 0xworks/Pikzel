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
//  - Layered Blend lays one pose over another through a bone mask: the upper body waving over
//    legs that walk.
//  - Additive adds an additive pose (a difference, such as a lean or a breath) to another pose,
//    optionally through a bone mask.
//
// A pose flowing through the graph is one of two kinds: a full pose, or an additive one (see
// "Additive poses" in Blend.h). An Additive node's additive input takes an additive pose;
// everything else, the graph's output included, a full one. A clip node gives whichever its
// clip is, and the compiler works out which each clip node must give from where it is in the
// tree, so that a clip of the wrong kind can be refused when the graph plays (see
// AnimationGraphInstance).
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
inline constexpr std::string_view LayeredBlendNodeType = "anim.layeredBlend";
inline constexpr std::string_view AdditiveNodeType = "anim.additive";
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

// Lays its "layer" pose over its "base" pose through a bone mask (see BoneMask.h): each joint
// is blended from the base towards the layer by the weight times the joint's weight in the
// mask, so a mask of the arms and shoulders, with the weight at 1, gives the layer's arms on
// the base's body. With no mask, every joint is blended by the weight.
//
// The base is what the character is doing; the layer is laid over part of it. So the root
// motion is the base's alone (an upper-body wave should not move the character), and a
// synchronised Blend above shares its time with the base only: a layer keeps its own time. A
// layer at a negligible weight is not played, and keeps its time, as a Blend's input is not.
//
// Blending is joint-local, as everywhere (see Blend.h): a layered arm keeps its angle to the
// shoulder, not to the world, so a layered aim turns with a spine that leans. Blending the
// layer's joints in model space, which Unreal offers as an option, is a later refinement.
struct LayeredBlendNode {
   float Weight = 1.0f;
   // A bone mask asset; none for every joint.
   AssetId Mask;
};

// Adds its "additive" pose, which must be additive (made from an additive clip), to its "base"
// pose, at the weight, through an optional bone mask. 0 gives the base; 1 the base with the
// whole difference added.
//
// As with Layered Blend, the root motion is the base's, a synchronised Blend above shares its
// time with the base only, and the additive pose at a negligible weight is not played.
struct AdditiveNode {
   float Weight = 1.0f;
   // A bone mask asset; none for every joint.
   AssetId Mask;
};

// The graph's result: the pose linked into it is the character's.
struct OutputPoseNode {};

// Registers the "anim" graph kind, the "anim.Pose" pin type, and the nodes above.
void RegisterAnimationNodes(NodeRegistry& registry);

}
