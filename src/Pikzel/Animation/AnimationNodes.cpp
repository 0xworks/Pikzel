#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <array>
#include <numbers>

namespace Pikzel {

namespace {

// The animation graph's colors, in linear RGB (see PinTypeSettings::color). A pose is yellow,
// the color everything in the graph flows towards. A clip is an asset that is loaded when it is
// needed, which in Unreal is a soft object reference, light cyan.
constexpr std::array s_PoseColor = {1.0f, 0.85f, 0.05f};
constexpr std::array s_ClipColor = {0.3f, 1.0f, 1.0f};
// A node's clip, chosen from the project's clips.
const FieldSettings s_ClipField = {.hint = FieldHint::Asset, .assetType = "clip"};
// Nodes that make poses from clips are the clip's color, and those that work on poses the pose's.
// Blending nodes are a darker, duller yellow than the Output Pose, so that the graph's one result stands
// out.
constexpr std::array s_BlendColor = {0.5f, 0.4f, 0.08f};
// Transitions carry no value, so they are a neutral light grey, and triggers, which fire once, an
// orange that stands apart from a Bool's pink.
constexpr std::array s_TransitionColor = {0.75f, 0.75f, 0.75f};
constexpr std::array s_TriggerColor = {1.0f, 0.35f, 0.05f};
// States are a dull green, apart from the pose and clip nodes, the Entry node a brighter one, and
// the Exit node a red, the way out, and Any State an amber, as it can cut in anywhere.
constexpr std::array s_StateColor = {0.1f, 0.4f, 0.15f};
constexpr std::array s_EntryColor = {0.2f, 0.75f, 0.25f};
constexpr std::array s_ExitColor = {0.75f, 0.15f, 0.1f};
constexpr std::array s_AnyStateColor = {0.8f, 0.55f, 0.1f};
// A target is a place in the world, a cool violet apart from every value type, and the nodes that
// read one, or reach for a place, a dull shade of it.
constexpr std::array s_TargetColor = {0.6f, 0.4f, 1.0f};
constexpr std::array s_IKColor = {0.3f, 0.2f, 0.55f};

constexpr std::array s_TransitionTestValues = {
   EnumValue{"isTrue", static_cast<int64_t>(TransitionTest::IsTrue)},
   EnumValue{"isFalse", static_cast<int64_t>(TransitionTest::IsFalse)},
   EnumValue{"greater", static_cast<int64_t>(TransitionTest::Greater)},
   EnumValue{"less", static_cast<int64_t>(TransitionTest::Less)},
};

constexpr std::array s_TransitionBlendValues = {
   EnumValue{"crossFade", static_cast<int64_t>(TransitionBlend::CrossFade)},
   EnumValue{"inertialize", static_cast<int64_t>(TransitionBlend::Inertialize)},
};


// The pin types and graph kind, which must be registered before the nodes that use them.
void
RegisterStateMachineTypes(NodeRegistry& registry) {
   registry.RegisterPinType(TransitionPinType, {.label = "Transition", .color = s_TransitionColor, .isDrawnBetweenNodes = true});
   registry.RegisterPinType(TriggerPinType, {.label = "Trigger", .fieldType = FieldType::Bool, .color = s_TriggerColor});

   registry.RegisterGraphKind<AnimationTransition>(StateMachineGraphKind, {.label = "State Machine", .allowsCycles = true})
      .Field<&AnimationTransition::Duration>("duration", {.min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&AnimationTransition::Blend>("blend", {.enumValues = s_TransitionBlendValues})
      .Field<&AnimationTransition::IsSynchronised>("isSynchronised", {.label = "Synchronise"})
      .Field<&AnimationTransition::IsAtEnd>("isAtEnd", {.label = "At End"})
      .Field<&AnimationTransition::IsInterruptible>("isInterruptible", {.label = "Interruptible"})
      .Field<&AnimationTransition::Priority>("priority")
      .ListField<&AnimationTransition::ConditionGroups>("conditionGroups", {
                                                                              MakeListField<&TransitionConditionGroup::Conditions>("conditions", {
                                                                                                                                                    MakeField<&TransitionCondition::Input>("input", {.hint = FieldHint::GraphInput}),
                                                                                                                                                    MakeField<&TransitionCondition::Test>("test", {.enumValues = s_TransitionTestValues}),
                                                                                                                                                    MakeField<&TransitionCondition::Value>("value", {.speed = 0.01f}),
                                                                                                                                                 },
                                                                                                                                   {.label = "Condition"}),
                                                                           },
                                                        {.label = "Group"});
}


void
RegisterIKNodes(NodeRegistry& registry) {
   const NodeSettings ik = {.category = "IK", .graphKinds = {AnimationGraphKind}, .color = s_IKColor};
   const FieldSettings weight = {.min = 0.0f, .max = 1.0f, .speed = 0.005f};
   const FieldSettings axis = {.min = -1.0f, .max = 1.0f, .speed = 0.01f};
   const FieldSettings target = {.speed = 0.01f};
   const FieldSettings joint = {.hint = FieldHint::Joint};
   const std::string_view vector3 = GetFieldTypeName(FieldType::Vector3);
   const std::string_view quaternion = GetFieldTypeName(FieldType::Quaternion);

   registry.RegisterNode<TargetTransformNode>(TargetTransformNodeType, {.label = "Target Transform", .category = ik.category, .description = "The position and rotation of a target graph input's entity, in the skeleton's model space, for IK nodes to reach for. Each Animator says which entity a target input follows.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("target", TargetPinType, {.isRequired = true})
      .Output("position", vector3)
      .Output("rotation", quaternion);

   registry.RegisterNode<TwoBoneIKNode>(TwoBoneIKNodeType, {.label = "Two-Bone IK", .category = ik.category, .description = "Moves the end joint (a wrist or ankle) onto the target by turning the two joints above it, bending the middle one towards the pole, and turns the end joint to the target rotation, if one is linked, by the rotation weight. Exact, for arms and legs. Positions are in the skeleton's model space.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("input", PosePinType, {.label = "Pose", .isRequired = true})
      .Vector3Input<&TwoBoneIKNode::Target>("target", target)
      .Input("targetRotation", quaternion)
      .Input<&TwoBoneIKNode::RotationWeight>("rotationWeight", weight)
      .Input("pole", vector3)
      .Input<&TwoBoneIKNode::Weight>("weight", weight)
      .Field<&TwoBoneIKNode::EndJoint>("endJoint", joint)
      .Field<&TwoBoneIKNode::MiddleJoint>("middleJoint", joint)
      .Output("pose", PosePinType);

   registry.RegisterNode<AimIKNode>(AimIKNodeType, {.label = "Aim IK", .category = ik.category, .description = "Turns a chain, a little at each joint, so that a ray from its last joint (from the offset, along the aim axis) points at the target, no further than the maximum angle from the pose. Leave the first joint empty to turn the last joint alone (a head or an eye). Each joint but the last takes the chain weight's share of what is left to turn; the last does the rest. With a pole, rolls the up axis towards it.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("input", PosePinType, {.label = "Pose", .isRequired = true})
      .Vector3Input<&AimIKNode::Target>("target", target)
      .Input("pole", vector3)
      .Input<&AimIKNode::Weight>("weight", weight)
      .Field<&AimIKNode::FirstJoint>("firstJoint", joint)
      .Field<&AimIKNode::LastJoint>("lastJoint", joint)
      .Field<&AimIKNode::AimAxis>("aimAxis", axis)
      .Field<&AimIKNode::UpAxis>("upAxis", axis)
      .Field<&AimIKNode::Offset>("offset", {.speed = 0.001f})
      .Field<&AimIKNode::MaxAngle>("maxAngle", {.hint = FieldHint::Angle, .min = 0.0f, .max = std::numbers::pi_v<float>})
      .Field<&AimIKNode::ChainWeight>("chainWeight", weight)
      .Output("pose", PosePinType);

   registry.RegisterNode<FabrikNode>(FabrikNodeType, {.label = "FABRIK", .category = ik.category, .description = "Curves a chain of any length, from its first joint to its last, towards the target, iterating until it is within the tolerance or the iterations run out. For tails, tentacles and spines.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("input", PosePinType, {.label = "Pose", .isRequired = true})
      .Vector3Input<&FabrikNode::Target>("target", target)
      .Input<&FabrikNode::Weight>("weight", weight)
      .Field<&FabrikNode::FirstJoint>("firstJoint", joint)
      .Field<&FabrikNode::LastJoint>("lastJoint", joint)
      .Field<&FabrikNode::Iterations>("iterations", {.min = 1.0f, .max = 100.0f})
      .Field<&FabrikNode::Tolerance>("tolerance", {.min = 0.0f, .max = 1.0f, .speed = 0.0001f, .unit = "m"})
      .Output("pose", PosePinType);

   registry.RegisterNode<CcdIKNode>(CcdIKNodeType, {.label = "CCD IK", .category = ik.category, .description = "Turns a chain of any length towards the target one joint at a time, from the end towards the root, iterating until it is within the tolerance or the iterations run out. Keeps each joint within the character's joint limits (its Animator's Joint Limits) unless Limited is off. A smaller Max Step Angle spreads the turn along the chain.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("input", PosePinType, {.label = "Pose", .isRequired = true})
      .Vector3Input<&CcdIKNode::Target>("target", target)
      .Input<&CcdIKNode::Weight>("weight", weight)
      .Field<&CcdIKNode::FirstJoint>("firstJoint", joint)
      .Field<&CcdIKNode::LastJoint>("lastJoint", joint)
      .Field<&CcdIKNode::Iterations>("iterations", {.min = 1.0f, .max = 200.0f})
      .Field<&CcdIKNode::Tolerance>("tolerance", {.min = 0.0f, .max = 1.0f, .speed = 0.0001f, .unit = "m"})
      .Field<&CcdIKNode::MaxStepAngle>("maxStepAngle", {.hint = FieldHint::Angle, .min = 0.001f, .max = std::numbers::pi_v<float>})
      .Field<&CcdIKNode::IsLimited>("isLimited", {.label = "Limited"})
      .Output("pose", PosePinType);

   registry.RegisterNode<DlsIKNode>(DlsIKNodeType, {.label = "DLS IK", .category = ik.category, .description = "Turns a chain of any length towards the target, and its last joint to the target rotation if one is linked, by damped least squares, spreading the turn smoothly along the chain. Keeps each joint within the character's joint limits (its Animator's Joint Limits) unless Limited is off. Damping trades accuracy near the target for stability near straight poses.", .graphKinds = ik.graphKinds, .color = ik.color})
      .Input("input", PosePinType, {.label = "Pose", .isRequired = true})
      .Vector3Input<&DlsIKNode::Target>("target", target)
      .Input("targetRotation", quaternion)
      .Input<&DlsIKNode::Weight>("weight", weight)
      .Field<&DlsIKNode::FirstJoint>("firstJoint", joint)
      .Field<&DlsIKNode::LastJoint>("lastJoint", joint)
      .Field<&DlsIKNode::Iterations>("iterations", {.min = 1.0f, .max = 200.0f})
      .Field<&DlsIKNode::Tolerance>("tolerance", {.min = 0.0f, .max = 1.0f, .speed = 0.0001f, .unit = "m"})
      .Field<&DlsIKNode::Damping>("damping", {.min = 0.0f, .max = 1.0f, .speed = 0.001f})
      .Field<&DlsIKNode::MaxStepAngle>("maxStepAngle", {.hint = FieldHint::Angle, .min = 0.001f, .max = std::numbers::pi_v<float>})
      .Field<&DlsIKNode::RotationWeight>("rotationWeight", {.min = 0.0f, .max = 100.0f, .speed = 0.01f})
      .Field<&DlsIKNode::IsLimited>("isLimited", {.label = "Limited"})
      .Output("pose", PosePinType);
}


void
RegisterStateMachineNodes(NodeRegistry& registry) {
   const std::vector<std::string_view> states = {StateMachineGraphKind};

   registry.RegisterNode<StateMachineNode>(StateMachineNodeType, {.label = "State Machine", .category = "States", .description = "Plays one of its states at a time, moving between them by transitions that cross-fade from one to the next. Click [open] to open its states, and double-click its name to rename it.", .graphKinds = {AnimationGraphKind}, .color = s_StateColor, .titleField = "name"})
      .Field<&StateMachineNode::Name>("name")
      .Output("pose", PosePinType)
      .ChildGraph("states", StateMachineGraphKind);

   // A state's pose is passed back through its graph's interface rather than an Output Pose node,
   // which belongs to the graph as a whole.
   registry.RegisterNode<StateNode>(StateNodeType, {.label = "State", .category = "States", .description = "A state whose pose is made by a graph of its own. Click [open] to open it, and double-click its name to rename it. Links out of it are transitions to other states.", .graphKinds = states, .color = s_StateColor, .titleField = "name"})
      .Field<&StateNode::Name>("name")
      .Input("in", TransitionPinType, {.label = "In", .allowsManyLinks = true})
      .Output("out", TransitionPinType, {.label = "Out"})
      .ChildGraph("pose", AnimationGraphKind)
      .ChildGraphOutput("pose", PosePinType, {.isRequired = true});

   registry.RegisterNode<ClipStateNode>(ClipStateNodeType, {.label = "Clip State", .category = "States", .description = "A state that plays one clip, as a Play Clip node does. Links out of it are transitions to other states.", .graphKinds = states, .color = s_ClipColor, .titleField = "name"})
      .Field<&ClipStateNode::Name>("name")
      .Input("in", TransitionPinType, {.label = "In", .allowsManyLinks = true})
      .Input<&ClipStateNode::Clip>("clip", ClipPinType, s_ClipField)
      .Input<&ClipStateNode::Speed>("speed", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&ClipStateNode::IsLooping>("isLooping", {.label = "Loop"})
      .Input<&ClipStateNode::IsMirrored>("isMirrored", {.label = "Mirror"})
      .Output("out", TransitionPinType, {.label = "Out"});

   registry.RegisterNode<EntryNode>(EntryNodeType, {.label = "Entry", .category = "States", .description = "Link it to the state the machine starts in. More links, each with conditions, choose another state to start in when their conditions hold as the machine starts; the one link without conditions is the default.", .graphKinds = states, .color = s_EntryColor})
      .Output("start", TransitionPinType, {.label = "Start"});

   registry.RegisterNode<ExitNode>(ExitNodeType, {.label = "Exit", .category = "States", .description = "Transitions into it finish the machine, which stays in the state it was in until it starts again. An At End transition out of the state holding the machine then fires.", .graphKinds = states, .color = s_ExitColor})
      .Input("in", TransitionPinType, {.label = "In", .allowsManyLinks = true});

   registry.RegisterNode<AnyStateNode>(AnyStateNodeType, {.label = "Any State", .category = "States", .description = "Transitions out of it can fire from whichever state the machine is in, and are tried before that state's own: a hit reaction or a fall that can happen in any state.", .graphKinds = states, .color = s_AnyStateColor})
      .Output("out", TransitionPinType, {.label = "Out"});
}

}


void
RegisterAnimationNodes(NodeRegistry& registry) {
   registry.RegisterPinType(PosePinType, {.label = "Pose", .color = s_PoseColor});
   registry.RegisterPinType(ClipPinType, {.label = "Clip", .fieldType = FieldType::Guid, .hint = FieldHint::Asset, .assetType = "clip", .color = s_ClipColor});
   registry.RegisterPinType(TargetPinType, {.label = "Target", .color = s_TargetColor});
   RegisterStateMachineTypes(registry);
   // The nodes take Float and Bool inputs, which the compiled graph holds as floats (see
   // AnimationValueType), and clips, which it holds as AssetIds, and transitions test triggers,
   // held as Bools are, so those are the graph input types an animation graph can use, with the
   // Vector3s and Quaternions IK nodes reach for (held as three and four floats) and the targets
   // Target Transform nodes read.
   registry.RegisterGraphKind(AnimationGraphKind, {.inputTypes = {GetFieldTypeName(FieldType::Float), GetFieldTypeName(FieldType::Bool), TriggerPinType, ClipPinType, GetFieldTypeName(FieldType::Vector3), GetFieldTypeName(FieldType::Quaternion), TargetPinType}});
   registry.RegisterGraphProperties<AnimationGraphProperties>(AnimationGraphKind)
      .Field<&AnimationGraphProperties::Skeleton>("skeleton", {.hint = FieldHint::Asset, .assetType = "skeleton"});

   const NodeSettings clips = {.category = "Clips", .graphKinds = {AnimationGraphKind}, .color = s_ClipColor};

   // A node's clip is an input, so that a clip graph input can choose it (see AnimationNodes.h).
   // It is saved as the same Guid it was when it was a property, so older graphs load as they were.
   registry.RegisterNode<PlayClipNode>(PlayClipNodeType, {.label = "Play Clip", .category = clips.category, .description = "Plays a clip, looping or once, at a speed. Moves the character by the clip's root motion, and fires its events. Mirrored, it plays the clip left for right.", .graphKinds = clips.graphKinds, .color = clips.color})
      .Input<&PlayClipNode::Clip>("clip", ClipPinType, s_ClipField)
      .Input<&PlayClipNode::Speed>("speed", {.min = -10.0f, .max = 10.0f, .speed = 0.01f})
      .Field<&PlayClipNode::IsLooping>("isLooping", {.label = "Loop"})
      .Input<&PlayClipNode::IsMirrored>("isMirrored", {.label = "Mirror"})
      .Output("pose", PosePinType);

   registry.RegisterNode<SampleClipNode>(SampleClipNodeType, {.label = "Sample Clip", .category = clips.category, .description = "Shows a clip at a normalized time, from 0 (its start) to 1 (its end). Has no time of its own, so moves nothing and fires no events. Mirrored, it shows the clip left for right.", .graphKinds = clips.graphKinds, .color = clips.color})
      .Input<&SampleClipNode::Clip>("clip", ClipPinType, s_ClipField)
      .Input<&SampleClipNode::Time>("time", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Input<&SampleClipNode::IsMirrored>("isMirrored", {.label = "Mirror"})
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

   // The trigger has no field: a trigger is only ever a graph input that gameplay fires.
   registry.RegisterNode<OneShotNode>(OneShotNodeType, {.label = "One Shot", .category = "Blend", .description = "Plays the Action pose over the Base pose once each time the trigger fires, fading it in and out over the blend durations, through an optional bone mask. A looping clip plays one cycle. The trigger is ignored while the action plays. With Additive ticked, the action must come from additive clips and is added to the base. The root motion is the base's; the action's clip events are reported.", .graphKinds = clips.graphKinds, .color = s_BlendColor})
      .Input("base", PosePinType, {.isRequired = true})
      .Input("action", PosePinType, {.isRequired = true})
      .Input("trigger", TriggerPinType, {.isRequired = true})
      .Input<&OneShotNode::Weight>("weight", {.min = 0.0f, .max = 1.0f, .speed = 0.005f})
      .Field<&OneShotNode::BlendInDuration>("blendInDuration", {.label = "Blend In", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&OneShotNode::BlendOutDuration>("blendOutDuration", {.label = "Blend Out", .min = 0.0f, .max = 10.0f, .speed = 0.01f, .unit = "s"})
      .Field<&OneShotNode::IsAdditive>("isAdditive", {.label = "Additive"})
      .Field<&OneShotNode::Mask>("mask", {.hint = FieldHint::Asset})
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

   // In a state machine's graph too, where it can feed a Clip State's speed.
   registry.RegisterNode<CurveNode>(CurveNodeType, {.label = "Curve", .category = clips.category, .description = "The value of a curve of the clips playing, blended as their poses are, to link to any Float input, such as an IK node's weight. A weight reads it from the pose its node builds on, this frame; any other input from the whole pose, the frame before. It is 0 while no clip playing has the curve.", .graphKinds = {AnimationGraphKind, StateMachineGraphKind}, .color = clips.color})
      .Field<&CurveNode::Name>("name", {.tooltip = "The curve's name, as the clip viewer's Curves tab lists it"})
      .Output("value", GetFieldTypeName(FieldType::Float));

   RegisterIKNodes(registry);
   RegisterStateMachineNodes(registry);
}

}
