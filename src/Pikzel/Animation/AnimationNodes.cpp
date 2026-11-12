#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/NodeRegistry.h"

namespace Pikzel {

void RegisterAnimationNodes(NodeRegistry& registry) {
   registry.RegisterPinType(PosePinType, "Pose");
   // The nodes take Float and Bool inputs, which the compiled graph holds as floats (see
   // AnimationValueType), so those are the graph input types an animation graph can use.
   registry.RegisterGraphKind(AnimationGraphKind, {.inputTypes = {GetFieldTypeName(FieldType::Float), GetFieldTypeName(FieldType::Bool)}});

   const NodeSettings clips = {.category = "Clips", .graphKinds = {AnimationGraphKind}};

   // A node's clip is a property rather than an input: which clips a graph uses is fixed when it
   // is compiled, so that an instance can have them all loaded before it first plays.
   registry.RegisterNode<PlayClipNode>(PlayClipNodeType, {.label = "Play Clip", .category = clips.category, .description = "Plays a clip, looping or once, at a speed. Moves the character by the clip's root motion, and fires its events.", .graphKinds = clips.graphKinds})
      .Field<&PlayClipNode::Clip>("clip", {.hint = FieldHint::Asset})
      .Input<&PlayClipNode::Speed>("speed", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&PlayClipNode::IsLooping>("isLooping", {.label = "Loop"})
      .Output("pose", PosePinType);

   registry.RegisterNode<SampleClipNode>(SampleClipNodeType, {.label = "Sample Clip", .category = clips.category, .description = "Shows a clip at a normalized time, from 0 (its start) to 1 (its end). Has no time of its own, so moves nothing and fires no events.", .graphKinds = clips.graphKinds})
      .Field<&SampleClipNode::Clip>("clip", {.hint = FieldHint::Asset})
      .Input<&SampleClipNode::Time>("time", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Output("pose", PosePinType);

   registry.RegisterNode<BlendNode>(BlendNodeType, {.label = "Blend", .category = "Blend", .description = "Mixes two poses by a weight: 0 gives A, 1 gives B. An input at no weight is not played, and keeps its time. Synchronised, every clip beneath plays at one shared normalized time, so a walk and a run keep their feet together.", .graphKinds = clips.graphKinds})
      .Input("a", PosePinType, {.label = "A", .isRequired = true})
      .Input("b", PosePinType, {.label = "B", .isRequired = true})
      .Input<&BlendNode::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Input<&BlendNode::IsSynchronised>("isSynchronised", {.label = "Synchronise"})
      .Output("pose", PosePinType);

   registry.RegisterNode<OutputPoseNode>(OutputPoseNodeType, {.label = "Output Pose", .category = "Output", .description = "The graph's result: the character's pose.", .graphKinds = clips.graphKinds})
      .Input("pose", PosePinType, {.isRequired = true});
}

}
