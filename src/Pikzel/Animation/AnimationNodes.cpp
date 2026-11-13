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
// Blending nodes are a darker, duller yellow than the Output Pose, so that the graph's one result stands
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

   // The mask is a property rather than an input: which joints a layer covers is part of the
   // graph's design, not something gameplay changes as it plays.
   registry.RegisterNode<LayeredBlendNode>(LayeredBlendNodeType, {.label = "Layered Blend", .category = "Blend", .description = "Lays the Layer pose over the Base pose through a bone mask: each joint is blended towards the layer by the weight times its weight in the mask. With no mask, every joint is. The root motion is the base's.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .Input("base", PosePinType, {.isRequired = true})
      .Input("layer", PosePinType, {.isRequired = true})
      .Input<&LayeredBlendNode::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Field<&LayeredBlendNode::Mask>("mask", {.hint = FieldHint::Asset})
      .Output("pose", PosePinType);

   registry.RegisterNode<AdditiveNode>(AdditiveNodeType, {.label = "Additive", .category = "Blend", .description = "Adds the Additive pose, which must come from additive clips, to the Base pose at the weight, through an optional bone mask. The root motion is the base's.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .Input("base", PosePinType, {.isRequired = true})
      .Input("additive", PosePinType, {.isRequired = true})
      .Input<&AdditiveNode::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Field<&AdditiveNode::Mask>("mask", {.hint = FieldHint::Asset})
      .Output("pose", PosePinType);

   registry.RegisterNode<BlendSpace1DNode>(BlendSpace1DNodeType, {.label = "Blend Space 1D", .category = "Blend", .description = "Mixes any number of poses, each placed at a position along one parameter, by where X falls among them: the two either side of X are blended, or the end one beyond either end. Samples at 0 and 1 blend two poses by a weight. A sample at no weight is not played, and keeps its time. Synchronised, every clip beneath plays at one shared normalized time, except beneath samples whose own Synchronise is unticked, such as an idle among walks.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .InputList<&BlendSpace1DNode::Samples>("samples", PosePinType, {MakeField<&BlendSpace1DSample::X>("x", {.speed = 0.01f}), MakeField<&BlendSpace1DSample::IsSynchronised>("isSynchronised", {.label = "Synchronise"})}, {.label = "Sample", .isRequired = true})
      .Input<&BlendSpace1DNode::X>("x", {.label = "X", .speed = 0.01f})
      .Input<&BlendSpace1DNode::IsSynchronised>("isSynchronised", {.label = "Synchronise"})
      .Output("pose", PosePinType);

   registry.RegisterNode<BlendSpace2DNode>(BlendSpace2DNodeType, {.label = "Blend Space 2D", .category = "Blend", .description = "Mixes any number of poses, each placed at a point in a space of two parameters, by where (X, Y) falls among them: the three at the corners of the triangle around it are blended. A sample at no weight is not played, and keeps its time. Synchronised, every clip beneath plays at one shared normalized time, except beneath samples whose own Synchronise is unticked, such as an idle among walks.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .InputList<&BlendSpace2DNode::Samples>("samples", PosePinType, {MakeField<&BlendSpace2DSample::X>("x", {.speed = 0.01f}), MakeField<&BlendSpace2DSample::Y>("y", {.speed = 0.01f}), MakeField<&BlendSpace2DSample::IsSynchronised>("isSynchronised", {.label = "Synchronise"})}, {.label = "Sample", .isRequired = true})
      .Input<&BlendSpace2DNode::X>("x", {.label = "X", .speed = 0.01f})
      .Input<&BlendSpace2DNode::Y>("y", {.label = "Y", .speed = 0.01f})
      .Input<&BlendSpace2DNode::IsSynchronised>("isSynchronised", {.label = "Synchronise"})
      .Output("pose", PosePinType);

   registry.RegisterNode<OutputPoseNode>(OutputPoseNodeType, {.label = "Output Pose", .category = "Output", .description = "The graph's result: the character's pose.", .graphKinds = clips.graphKinds, .color = s_PoseColor})
      .Input("pose", PosePinType, {.isRequired = true});
}

}
