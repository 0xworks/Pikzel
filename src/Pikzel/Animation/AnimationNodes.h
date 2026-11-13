#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <string_view>
#include <vector>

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
//  - Blend Space 1D and Blend Space 2D mix any number of poses, each placed at a point along one
//    parameter or in a space of two, by where a point given to them falls among theirs: a walk,
//    jog and run by speed, or those and their strafes by speed and direction (see BlendSpace.h).
//    Their root motion is mixed with them (see Blend.h). A Blend Space 1D of two samples, at 0
//    and 1, is a plain blend of two poses by a weight.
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
inline constexpr std::string_view LayeredBlendNodeType = "anim.layeredBlend";
inline constexpr std::string_view AdditiveNodeType = "anim.additive";
inline constexpr std::string_view BlendSpace1DNodeType = "anim.blendSpace1D";
inline constexpr std::string_view BlendSpace2DNodeType = "anim.blendSpace2D";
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

// Lays its "layer" pose over its "base" pose through a bone mask (see BoneMask.h): each joint
// is blended from the base towards the layer by the weight times the joint's weight in the
// mask, so a mask of the arms and shoulders, with the weight at 1, gives the layer's arms on
// the base's body. With no mask, every joint is blended by the weight.
//
// The base is what the character is doing; the layer is laid over part of it. So the root
// motion is the base's alone (an upper-body wave should not move the character), and a
// synchronised blend space above shares its time with the base only: a layer keeps its own time.
// A layer at a negligible weight is not played, and keeps its time, as a blend space's sample is
// not.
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
// As with Layered Blend, the root motion is the base's, a synchronised blend space above shares
// its time with the base only, and the additive pose at a negligible weight is not played.
struct AdditiveNode {
   float Weight = 1.0f;
   // A bone mask asset; none for every joint.
   AssetId Mask;
};

// Blend spaces
// ------------
// A blend space's samples are a pin list (see NodeRegistry.h): a pose input for each, linked to
// whatever makes the sample's pose, which is normally a Play Clip, but may be anything, such as a
// Play Clip whose clip is a clip graph input, so that characters sharing a graph blend walks and
// runs of their own. Each sample's place is written beside its pin, and the point to blend at is
// an input, normally linked to a graph input set by gameplay. Unreal keeps its blend spaces as
// assets of their own, holding clips; holding poses in the graph instead lets a blend space hold
// anything a graph can make, at the cost of not being shared between graphs.
//
// A sample at a negligible weight is not used at all: a Play Clip there is neither sampled nor
// played, and keeps its time until the point brings it back.
//
// Unsynchronised, each Play Clip beneath keeps its own time, which suits poses that have nothing
// to do with each other (an idle and a wave). Blending a walk with a run of another length that
// way lets their feet drift apart, the walk's left foot landing while the run's right one does.
//
// Synchronised, the blend space keeps one normalized time for everything beneath it, and every
// Play Clip there plays at that time, so a contact at the same fraction of each cycle happens at
// the same moment. The shared time moves at a blend of the clips' rates (see
// AnimationGraphInstance), so the result slides from the walk's pace to the run's as the point
// moves. This relies on the clips being authored with their contacts at the same fractions of
// their cycles, as locomotion cycles normally are; matching named sync markers, which lifts that,
// is a later step. Synchronisation is on by default, as the samples of a blend space are nearly
// always cycles of one movement at different speeds or in different directions, whose feet must
// land together. It is an input, so a Bool graph input can turn it on and off as the graph plays.
//
// Each sample can also be left out of the synchronisation by its own Synchronise tick. An idle
// at the origin of a space of walks and jogs is the reason: it is no cycle of the same movement,
// so playing it at the walks' shared time stretches and squeezes it with their steps, and
// letting its long cycle into their rate would slow their feet near the origin. An
// unsynchronised sample keeps its own time, as a Layered Blend's layer does, is left out of the
// shared rate and never leads (see AnimationGraphInstance); its pose and root motion are still
// mixed as any sample's. The tick is a property of the sample, not an input: it says what the
// sample is, which does not change as the graph plays.
//
// There is no separate node to blend two poses by a weight: a Blend Space 1D with samples at 0
// and 1, and the weight linked to X, is exactly that, as X is clamped to the samples' range.
//
// The point is not smoothed: it jumps as its inputs do. Moving it towards its inputs at a
// limited rate, which Hazel did, is a later step; until then, smooth the value in gameplay.

struct BlendSpace1DSample {
   float X = 0.0f;
   bool IsSynchronised = true;
};

// Blends the two samples either side of x, linearly between their positions, or the end sample
// alone beyond the ends. No two samples may be at the same position.
struct BlendSpace1DNode {
   std::vector<BlendSpace1DSample> Samples = {{0.0f}, {1.0f}};
   float X = 0.0f;
   bool IsSynchronised = true;
};

struct BlendSpace2DSample {
   float X = 0.0f;
   float Y = 0.0f;
   bool IsSynchronised = true;
};

// Blends the three samples at the corners of the triangle the point is in, by its barycentric
// coordinates, or, outside every triangle, the two at the ends of the nearest outer edge. No two
// samples may be at the same point.
struct BlendSpace2DNode {
   std::vector<BlendSpace2DSample> Samples = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}};
   float X = 0.0f;
   float Y = 0.0f;
   bool IsSynchronised = true;
};

// The graph's result: the pose linked into it is the character's.
struct OutputPoseNode {};

// Registers the "anim" graph kind, the "anim.Pose" pin type, and the nodes above.
void RegisterAnimationNodes(NodeRegistry& registry);

}
