#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <array>

namespace Pikzel {

namespace {

// The animation graph's colors, in linear RGB (see PinTypeSettings::color). A pose is yellow,
// the color everything in the graph flows towards. A clip is an asset that is loaded when it is
// needed, which in Unreal is a soft object reference, light cyan.
constexpr std::array s_PoseColor = {1.0f, 0.85f, 0.05f};
constexpr std::array s_ClipColor = {0.3f, 1.0f, 1.0f};
// Nodes that make poses from clips are the clip's color, and those that work on poses the pose's.
// A Blend is a darker, duller yellow than the Output Pose, so that the graph's one result stands
// out.
constexpr std::array s_BlendColor = {0.5f, 0.4f, 0.08f};

}


void RegisterAnimationNodes(NodeRegistry& registry) {
   registry.RegisterPinType(PosePinType, {.label = "Pose", .color = s_PoseColor});
   registry.RegisterPinType(ClipPinType, {.label = "Clip", .fieldType = FieldType::Guid, .hint = FieldHint::Asset, .color = s_ClipColor});
   // The nodes take Float and Bool inputs, which the compiled graph holds as floats (see
   // AnimationValueType), and clips, which it holds as AssetIds, so those are the graph input
   // types an animation graph can use.
   registry.RegisterGraphKind(AnimationGraphKind, {.inputTypes = {GetFieldTypeName(FieldType::Float), GetFieldTypeName(FieldType::Bool), ClipPinType}});

   const NodeSettings clips = {.category = "Clips", .graphKinds = {AnimationGraphKind}, .color = s_ClipColor};

   // A node's clip is an input, so that a clip graph input can choose it (see AnimationNodes.h).
   // It is saved as the same Guid it was when it was a property, so older graphs load as they were.
   registry.RegisterNode<PlayClipNode>(PlayClipNodeType, {.label = "Play Clip", .category = clips.category, .description = "Plays a clip, looping or once, at a speed. Moves the character by the clip's root motion, and fires its events.", .graphKinds = clips.graphKinds, .color = clips.color})
      .Input<&PlayClipNode::Clip>("clip", ClipPinType, {.hint = FieldHint::Asset})
      .Input<&PlayClipNode::Speed>("speed", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&PlayClipNode::IsLooping>("isLooping", {.label = "Loop"})
      .Output("pose", PosePinType);

   registry.RegisterNode<SampleClipNode>(SampleClipNodeType, {.label = "Sample Clip", .category = clips.category, .description = "Shows a clip at a normalized time, from 0 (its start) to 1 (its end). Has no time of its own, so moves nothing and fires no events.", .graphKinds = clips.graphKinds, .color = clips.color})
      .Input<&SampleClipNode::Clip>("clip", ClipPinType, {.hint = FieldHint::Asset})
      .Input<&SampleClipNode::Time>("time", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Output("pose", PosePinType);

   registry.RegisterNode<BlendNode>(BlendNodeType, {.label = "Blend", .category = "Blend", .description = "Mixes two poses by a weight: 0 gives A, 1 gives B. An input at no weight is not played, and keeps its time. Synchronised, every clip beneath plays at one shared normalized time, so a walk and a run keep their feet together.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .Input("a", PosePinType, {.label = "A", .isRequired = true})
      .Input("b", PosePinType, {.label = "B", .isRequired = true})
      .Input<&BlendNode::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Input<&BlendNode::IsSynchronised>("isSynchronised", {.label = "Synchronise"})
      .Output("pose", PosePinType);

   registry.RegisterNode<OutputPoseNode>(OutputPoseNodeType, {.label = "Output Pose", .category = "Output", .description = "The graph's result: the character's pose.", .graphKinds = clips.graphKinds, .color = s_PoseColor})
      .Input("pose", PosePinType, {.isRequired = true});
}

}
