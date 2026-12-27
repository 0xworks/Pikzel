#pragma once

#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/BlendSpace.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"

#include <array>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Compiled animation graphs: the runtime form of an authored animation graph (see
// AnimationNodes.h), and the compiler that makes it.
//
// An authored graph is made for editing: nodes held as type names and type-erased properties,
// links found by searching, values that may come from a link or from the node. The compiled
// graph is made for playing: a flat array of nodes, each a small struct of indices, with every
// question about where a value comes from answered once, by the compiler.
//
// Unlike the math graph (examples/NodeGraph/MathCompiler.h), an animation graph is not
// evaluated as a loop over every node. Only what reaches the output pose is compiled, and it is
// evaluated by following the tree of poses down from its root, so that parts of it that are not
// in use (the clips of states not active, the inputs of a blend at no weight) cost nothing,
// and a Play Clip that is not in use keeps its time rather than running on unseen.
//
// The compiled graph is never changed by playing it. Everything that changes (playback times,
// graph input values) belongs to an AnimationGraphInstance, one per character, so that a crowd of
// characters shares one compiled graph. It refers to clips by AssetId and to no skeleton:
// loading the clips, and checking they suit a character's skeleton, is the AnimationSystem's
// job, and the same graph plays on any skeleton its clips were made for. Clips chosen through
// clip graph inputs are part of an instance too, so that characters sharing a graph can play
// clips of their own in it. Bone masks are referred to by AssetId too, and resolved against a
// character's skeleton by whoever plays the graph, for the same reason.
namespace Pikzel {

class NodeRegistry;

// No node: the root of an empty graph, which leaves the skeleton in its rest pose.
inline constexpr uint32_t NoAnimationNode = std::numeric_limits<uint32_t>::max();

// No bone mask: a node with none applies to every joint.
inline constexpr uint32_t NoBoneMask = std::numeric_limits<uint32_t>::max();

// No value slot: for a flag that is never set, such as the Mirror of a Play Clip that always
// plays its clip as authored.
inline constexpr uint32_t NoAnimationValue = std::numeric_limits<uint32_t>::max();

enum class AnimationNodeKind : uint8_t {
   PlayClip,
   SampleClip,
   LayeredBlend,
   Additive,
   BlendSpace,
   StateMachine,
   IK,
   OneShot,
};

// Whether a node of the kind takes the poses of other nodes, rather than making one from a clip.
constexpr bool
TakesPoses(const AnimationNodeKind kind) {
   return kind != AnimationNodeKind::PlayClip && kind != AnimationNodeKind::SampleClip;
}

// One node of a compiled graph.
//
// Play Clip and Sample Clip are leaves, making a pose from a clip. Layered Blend, Additive and
// One Shot take the poses of two other nodes as their inputs. A Blend Space takes the poses of
// any number, held in its blend space (see AnimationBlendSpace) rather than in the node, and a
// State Machine the poses of its states, held in its state machine (see AnimationStateMachine). An
// IK node takes one pose, and corrects a chain of it (see AnimationIK.h).
struct AnimationGraphNode {
   AnimationNodeKind kind = AnimationNodeKind::PlayClip;
   // A Play Clip's or Sample Clip's clip: its clip slot (see CompiledAnimationGraph). Unused by
   // the others.
   uint32_t clip = 0;
   // The value slot (see CompiledAnimationGraph) of its one number: a Play Clip's speed, a
   // Sample Clip's normalized time, the weight of a Layered Blend, Additive, One Shot or IK node, or
   // the X of a Blend Space's point.
   uint32_t value = 0;
   // The value slot of a Blend Space's Synchronise flag, which is on while the slot is
   // not zero. A slot rather than a flag, so that gameplay can turn synchronisation on and off
   // through a Bool graph input. Unused by the others.
   uint32_t sync = 0;
   // The value slot of a Play Clip's or Sample Clip's Mirror flag (see Mirror.h), which is on
   // while the slot is not zero, or NoAnimationValue for a clip never mirrored, which most are.
   // Unused by the others.
   uint32_t mirror = NoAnimationValue;
   // The two input poses of a node that takes poses, as indices of nodes, which always come
   // before it: a Layered Blend's base and layer, an Additive's base and additive pose, a One
   // Shot's base and action. The first is always the one a weight of 0 gives. An IK node has only
   // the first, the pose it corrects. Unused by the others.
   std::array<uint32_t, 2> inputs = {NoAnimationNode, NoAnimationNode};
   // A Layered Blend's, Additive's or One Shot's bone mask: its mask slot (see
   // CompiledAnimationGraph), or NoBoneMask for none, which applies to every joint. Unused by the
   // others.
   uint32_t mask = NoBoneMask;
   // A Blend Space's blend space: an index into the compiled graph's (see GetBlendSpaces).
   // Unused by the others.
   uint32_t blendSpace = 0;
   // A State Machine's state machine: an index into the compiled graph's (see
   // GetStateMachines), which is also where the instance keeps which state it is in. Unused by
   // the others.
   uint32_t stateMachine = 0;
   // An IK node's IK: an index into the compiled graph's (see GetIKs). Unused by the others.
   uint32_t ik = 0;
   // A One Shot's settings: an index into the compiled graph's (see GetOneShots), which is also
   // where the instance keeps whether its action is playing. Unused by the others.
   uint32_t oneShot = 0;
   // A Play Clip's playback time, or a Blend Space's shared time (used while it is
   // synchronised), is kept in the instance, at this index. Unused by the others.
   uint32_t state = 0;
   // Whether a Play Clip loops. A Blend Space's shared time loops only if every Play
   // Clip in its sync group does, so that a one-shot in a sync group stops at its end rather than
   // going round.
   bool isLooping = true;
   // Whether the node's pose is additive (see AnimationNodes.h): true for what feeds an
   // Additive node's additive input, and everything beneath that, other than the base inputs
   // of Additive nodes there. A clip node uses it to refuse a clip of the other kind, and to
   // give identity (no difference) rather than the rest pose when it has no clip to play.
   bool isAdditive = false;
   // The authored node it was compiled from, so that tools can show what a node is doing in the
   // graph they edit: its path, as diagnostics name nodes (see Diagnostic), since a node's id is
   // unique only in its own graph, and a node inside a state's graph is in a graph of its own.
   // Empty for a node made by the compiler rather than from an authored one.
   std::vector<NodeId> source;

   bool operator==(const AnimationGraphNode&) const = default;
};

// What a Blend Space node blends (see BlendSpace.h and AnimationNodes.h): its samples' poses, and
// where each is placed. Kept apart from the node, as the number of samples varies.
//
// A one-dimensional blend space has positions, sorted from lowest to highest with no two the
// same, and its inputs are in the same order: the compiler sorts them. A two-dimensional one has
// points, any two of them apart, in the order the samples were authored, and the value slot of
// its point's Y (its X is the node's value).
struct AnimationBlendSpace {
   // The node whose pose is each sample's, as for a node's inputs: each before the Blend Space
   // node, and the input of no other node.
   std::vector<uint32_t> inputs;
   // One per input, for a one-dimensional blend space; empty for a two-dimensional one.
   std::vector<float> positions;
   // One per input, for a two-dimensional blend space; empty for a one-dimensional one.
   std::vector<std::array<float, 2>> points;
   // The value slot of the Y of a two-dimensional blend space's point. Unused by one of one
   // dimension.
   uint32_t y = 0;
   // The samples, by index into inputs, sorted from lowest to highest, that keep their own time
   // rather than sharing a sync group's: an idle in the middle of walks and jogs, say (see
   // AnimationNodes.h). Usually none.
   std::vector<uint32_t> unsynchronised;
   // The points' triangulation. Worked out from the points by CompiledAnimationGraph's
   // constructor, which replaces whatever it is given, so that it is never saved, and never
   // disagrees with the points.
   BlendSpaceTriangulation triangulation;

   bool IsTwoDimensional() const;
   // Whether the sample shares a sync group's time: whether it is not in unsynchronised.
   bool IsSynchronised(uint32_t sample) const;

   bool operator==(const AnimationBlendSpace&) const = default;
};

// One test of a graph input by a transition (see TransitionCondition in AnimationNodes.h), with
// the input resolved to its value slot.
struct AnimationTransitionCondition {
   uint32_t value = 0;
   TransitionTest test = TransitionTest::IsTrue;
   float threshold = 0.0f;

   bool operator==(const AnimationTransitionCondition&) const = default;
};

// Conditions that must all hold together (see TransitionConditionGroup in AnimationNodes.h): a
// range of its state machine's conditions.
struct AnimationConditionGroup {
   uint32_t firstCondition = 0;
   uint32_t conditionCount = 0;

   bool operator==(const AnimationConditionGroup&) const = default;
};

// The target of a transition into an Exit node, which finishes its machine rather than entering
// a state (see AnimationNodes.h).
inline constexpr uint32_t ExitStateTarget = std::numeric_limits<uint32_t>::max();

// A transition out of a state or out of Any State (see AnimationTransition in AnimationNodes.h),
// or one of the Entry node's choices of the state to start in, which use only the target and the
// groups.
struct AnimationStateTransition {
   // The state it enters, as an index into its state machine's states, or ExitStateTarget.
   uint32_t target = 0;
   float duration = 0.0f;
   TransitionBlend blend = TransitionBlend::CrossFade;
   bool isSynchronised = false;
   bool isAtEnd = false;
   bool isInterruptible = false;
   // Its condition groups, any of which lets it fire: a range of its state machine's groups.
   // None means it needs no conditions (it is At End).
   uint32_t firstGroup = 0;
   uint32_t groupCount = 0;

   bool operator==(const AnimationStateTransition&) const = default;
};

// One state of a state machine.
struct AnimationMachineState {
   // The node whose pose is the state's, as for a node's inputs: before the State Machine node,
   // and the input of no other node.
   uint32_t node = 0;
   // The transitions out of it, in the order they are tried: a range of its state machine's
   // transitions.
   uint32_t firstTransition = 0;
   uint32_t transitionCount = 0;
   // As authored, for the events of the state being entered and exited.
   std::string name;
   // The authored state node, by its path (see AnimationGraphNode::source): what a running
   // instance keeps its state by when its graph is compiled again, and what tools show it on.
   std::vector<NodeId> source;

   bool operator==(const AnimationMachineState&) const = default;
};

// What a State Machine node moves between (see AnimationNodes.h). Kept apart from the node, as
// the number of states and transitions varies. Each state's transitions, each transition's
// condition groups and each group's conditions are contiguous ranges of the arrays here, so that
// the whole machine is four flat arrays rather than vectors of vectors. The Any State
// transitions follow the last state's transitions, and the Entry node's conditional choices
// follow those.
struct AnimationStateMachine {
   std::vector<AnimationMachineState> states;
   std::vector<AnimationStateTransition> transitions;
   std::vector<AnimationConditionGroup> groups;
   std::vector<AnimationTransitionCondition> conditions;
   // The state it starts in when none of the Entry node's conditional choices holds.
   uint32_t entry = 0;
   // The transitions out of Any State, tried before the current state's own, in the order they
   // are tried: a range of the transitions, after every state's.
   uint32_t firstAnyStateTransition = 0;
   uint32_t anyStateTransitionCount = 0;
   // The Entry node's conditional choices, in the order they are tried: a range of the
   // transitions, after Any State's.
   uint32_t firstEntryTransition = 0;
   uint32_t entryTransitionCount = 0;

   // Whether any transition leads to an Exit, so that the machine can finish.
   bool HasExit() const;

   bool operator==(const AnimationStateMachine&) const = default;
};

// What a One Shot node needs beyond its inputs, weight and mask (see OneShotNode in
// AnimationNodes.h).
struct AnimationOneShot {
   // The value slot of the trigger graph input that starts it.
   uint32_t trigger = 0;
   // Seconds, 0 or more. 0 snaps the action in (or out).
   float blendInDuration = 0.0f;
   float blendOutDuration = 0.0f;
   // Whether the action is added to the base, as by an Additive node, rather than laid over it.
   bool isAdditive = false;

   bool operator==(const AnimationOneShot&) const = default;
};

// The types of value an animation graph input can have.
//
// All are held as floats, in the one array of value slots (see CompiledAnimationGraph): a Bool
// as 1 (true) or 0 (false), and read as true when not zero. One array keeps slots, constants and
// the Animator's saved values (a map of name to float) simple, at the cost of the slots not
// carrying their type: the compiler, which links only Bool inputs to Bool pins, and the
// constructor's checks of graph inputs' types, are what keep a node reading the right kind of
// value. The type is kept so that tools can show a Bool as a checkbox rather than a number.
//
// A Trigger is a Bool that the instance turns off again after each update (see
// AnimationGraphInstance::Update): a signal that something should happen once, such as a jump.
// Only transitions can test one, and only One Shots read one.
enum class AnimationValueType : uint8_t {
   Float,
   Bool,
   Trigger,
};

// A value supplied by gameplay, by name, such as a character's speed.
struct AnimationGraphInput {
   std::string name;
   AnimationValueType type = AnimationValueType::Float;
   // For a Bool, 1 or 0. For a Trigger, always 0.
   float defaultValue = 0.0f;
   // Hints for tools that set the input's value, copied from the source graph's input (see
   // GraphInput): limits (min == max means none) and a unit to show after the value. They are
   // kept in the compiled graph because tools such as the Animator's inspector only see that,
   // not the source. Nothing enforces the limits: gameplay may set any value. Unused by Bools.
   float min = 0.0f;
   float max = 0.0f;
   std::string unit;

   bool operator==(const AnimationGraphInput&) const = default;
};

enum class AnimationVectorType : uint8_t {
   Vector3,
   Quaternion,
};

// A Vector3 or Quaternion value supplied by gameplay, by name, such as a point for a hand to reach
// for. Its value is in consecutive value slots: three floats for a Vector3 (x, y, z), four for a
// Quaternion (x, y, z, w).
struct AnimationVectorInput {
   std::string name;
   AnimationVectorType type = AnimationVectorType::Vector3;
   // A Vector3's has w = 0; a Quaternion's is a unit quaternion.
   std::array<float, 4> defaultValue = {0.0f, 0.0f, 0.0f, 0.0f};
   // Its first value slot.
   uint32_t slot = 0;

   // How many value slots it takes.
   uint32_t GetSlotCount() const;

   bool operator==(const AnimationVectorInput&) const = default;
};

// A Target Transform node (see AnimationNodes.h): the target input it reads, and the value slots
// it writes that input's position (three) and rotation (four) into, in the skeleton's model space.
// They are slots among the constants, which an instance overwrites before each evaluation, while
// the target has an entity.
struct AnimationTargetTransform {
   uint32_t target = 0;
   uint32_t position = 0;
   uint32_t rotation = 0;

   bool operator==(const AnimationTargetTransform&) const = default;
};

// A curve read by Curve nodes (see AnimationNodes.h): its name, and the value slot its value is
// written into. Like a Target Transform's, it is a slot among the constants, which an instance
// overwrites.
struct AnimationCurveSlot {
   std::string name;
   uint32_t slot = 0;
   // The node whose pose the curve is read from, in the same update: the first input of the node
   // whose weight it is. NoAnimationNode for the graph's whole pose, as it was in the last update.
   uint32_t pose = NoAnimationNode;

   bool operator==(const AnimationCurveSlot&) const = default;
};

// The compiled graph.
//
// The values nodes read are slots in one array of floats per instance, laid out as
//
//    [graph inputs | Vector3 and Quaternion graph inputs | constants]
//
// Graph inputs are set on each instance: a Float, Bool or trigger in one slot each, so that a
// graph input's index is its slot, and a Vector3 or Quaternion in three or four (see
// AnimationVectorInput). Constants are the values written on nodes for inputs that are not
// linked; they are copied into an instance once, when it is made, as they never change without
// the graph being compiled again. The outputs of Target Transform nodes have slots among them
// too, which the instance overwrites before each evaluation (see AnimationTargetTransform):
// their number is not known until every node has been compiled, and slots after the constants
// would need renumbering once it is. So do the values of Curve nodes (see AnimationCurveSlot).
//
// The clips nodes play are slots of their own, in a second array of AssetIds, laid out the
// same way:
//
//    [clip graph inputs | clips chosen on nodes]
//
// Clips are kept apart from the numbers because an AssetId does not fit in a float, and because
// they are used differently: numbers are read as the graph plays, while clips must be found and
// loaded by whoever plays the graph before it can play them. GetClips holds the clip of every
// slot as the graph was authored (a clip input's default, which may be none), and an instance
// starts with these.
//
// The bone masks nodes use are a third array of AssetIds, one per mask chosen on a node, each
// once. A mask is resolved against the character's skeleton by whoever plays the graph, and
// handed to the instance with the clips (see AnimationGraphInstance::EvaluatePose).
//
// Blend Space nodes have their samples in a fourth array, of AnimationBlendSpaces, one per node,
// and State Machine nodes their states in a fifth, of AnimationStateMachines, likewise. IK nodes
// have their joints and settings in a sixth, of AnimationIKs.
//
// The targets Target Transform nodes read are a seventh array, of the names of the target graph
// inputs, given their transforms by whoever plays the graph before each evaluation (see
// AnimationIK.h), and the Target Transform nodes themselves an eighth. One Shot nodes have their
// triggers and blend durations in a ninth, of AnimationOneShots.
//
// The nodes are in the order the compiler finished them, inputs before the nodes that take them,
// as a skeleton's joints come parents first. The constructor checks this, and that each node is
// the input of at most one other, which is what makes the nodes a tree: following inputs from
// the root can neither loop nor reach a node twice.
class CompiledAnimationGraph {
public:
   // A graph with no nodes, which leaves the skeleton in its rest pose.
   CompiledAnimationGraph() = default;

   // root is the node whose pose is the graph's result, or NoAnimationNode for a graph with no
   // nodes. clips holds a clip for each clip slot, the first clipInputs.size() of them the
   // defaults of the clip inputs named in clipInputs. Throws std::invalid_argument if root is not
   // a node (or is NoAnimationNode when there are nodes), a node is of no known kind, a leaf's
   // clip is not a clip slot, a node's value (or a Blend Space's sync) is not a slot, or is a graph
   // input of the wrong type, an input pose is not a node before it or is another node's input
   // too, a mask is neither NoBoneMask nor a mask slot, or there are more clip inputs than
   // clips. For a Blend Space, also if its blend space is not one, is another node's too, has no
   // samples, or has positions or points that are not one per sample, not finite, not sorted
   // (in one dimension) or not apart, or unsynchronised samples that are not samples or not sorted
   // and apart. For a State Machine, if its state machine is not one, is another node's too, has
   // no states, an entry that is not a state, or a state whose transitions, or a transition whose
   // target, conditions or duration, are not its own, or a condition that tests a value slot
   // that is not one, or tests it in a way its type cannot be. For an IK node, if its IK is not one,
   // is another node's too, has the wrong number of joints for its solver, a target position that
   // is not in slots, or a position, rotation or pole whose slots are not slots, or that names a
   // Target Transform that is not one. For a One Shot, if its settings are not one, are another
   // node's too, have a trigger that is not a trigger graph input, or a blend duration that is not
   // a finite number of seconds, 0 or more. Also if a Vector3 or Quaternion input's slots do not
   // follow the graph inputs' and the last one's, a Target Transform's target is not a target
   // input or its slots are not constants, or a curve's slot is not a constant or its pose not a
   // node.
   CompiledAnimationGraph(std::vector<AnimationGraphNode> nodes, uint32_t root, std::vector<AssetId> clips, std::vector<AnimationGraphInput> inputs, std::vector<float> constants, std::vector<std::string> clipInputs = {}, std::vector<AssetId> masks = {}, std::vector<AnimationBlendSpace> blendSpaces = {}, std::vector<AnimationStateMachine> stateMachines = {}, std::vector<AnimationIK> iks = {}, std::vector<std::string> targetInputs = {}, std::vector<AnimationVectorInput> vectorInputs = {}, std::vector<AnimationTargetTransform> targetTransforms = {}, std::vector<AnimationOneShot> oneShots = {}, std::vector<AnimationCurveSlot> curveSlots = {});

   std::span<const AnimationGraphNode> GetNodes() const;
   uint32_t GetRoot() const;
   // The clip of each clip slot as authored: the defaults of the clip inputs (null for one
   // with no default), then the clips chosen on nodes, each once.
   std::span<const AssetId> GetClips() const;
   std::span<const AnimationGraphInput> GetInputs() const;
   std::span<const float> GetConstants() const;
   // The names of the clip graph inputs, in the order of their clip slots, which are the first.
   std::span<const std::string> GetClipInputs() const;
   // The bone mask of each mask slot.
   std::span<const AssetId> GetMasks() const;
   // The blend space of each Blend Space node, by its blendSpace.
   std::span<const AnimationBlendSpace> GetBlendSpaces() const;
   // The state machine of each State Machine node, by its stateMachine.
   std::span<const AnimationStateMachine> GetStateMachines() const;
   // The IK of each IK node, by its ik.
   std::span<const AnimationIK> GetIKs() const;
   // The names of the target graph inputs, by index.
   std::span<const std::string> GetTargetInputs() const;
   std::span<const AnimationVectorInput> GetVectorInputs() const;
   std::span<const AnimationTargetTransform> GetTargetTransforms() const;
   // The settings of each One Shot node, by its oneShot.
   std::span<const AnimationOneShot> GetOneShots() const;
   // The curves Curve nodes read, each once for each pose it is read from.
   std::span<const AnimationCurveSlot> GetCurveSlots() const;

   // The index of the Float or Bool graph input with the name, which is also its value slot.
   std::optional<uint32_t> FindInput(std::string_view name) const;
   // The index of the clip graph input with the name, which is also its clip slot.
   std::optional<uint32_t> FindClipInput(std::string_view name) const;
   // The index of the target graph input with the name.
   std::optional<uint32_t> FindTargetInput(std::string_view name) const;
   // The index of the Vector3 or Quaternion graph input with the name.
   std::optional<uint32_t> FindVectorInput(std::string_view name) const;

   // How many value slots, and playback states, an instance needs.
   uint32_t GetValueCount() const;
   uint32_t GetStateCount() const;

   // How many poses an instance must hold, besides the one it evaluates into, to blend: one per
   // level of nodes that take poses nested in inputs other than their first (see
   // AnimationGraphInstance::EvaluateNode).
   uint32_t GetPoseBufferCount() const;

   bool operator==(const CompiledAnimationGraph&) const = default;

private:
   std::vector<AnimationGraphNode> m_Nodes;
   uint32_t m_Root = NoAnimationNode;
   std::vector<AssetId> m_Clips;
   std::vector<AnimationGraphInput> m_Inputs;
   std::vector<float> m_Constants;
   std::vector<std::string> m_ClipInputs;
   std::vector<AssetId> m_Masks;
   std::vector<AnimationBlendSpace> m_BlendSpaces;
   std::vector<AnimationStateMachine> m_StateMachines;
   std::vector<AnimationIK> m_IKs;
   std::vector<std::string> m_TargetInputs;
   std::vector<AnimationVectorInput> m_VectorInputs;
   std::vector<AnimationTargetTransform> m_TargetTransforms;
   std::vector<AnimationOneShot> m_OneShots;
   std::vector<AnimationCurveSlot> m_CurveSlots;
   // Derived from the nodes.
   uint32_t m_StateCount = 0;
   uint32_t m_PoseBufferCount = 0;
};

// Compiles an animation graph (see AnimationNodes.h). Validates it first; returns nothing, with
// diagnostics saying why, if it has errors. Nodes that do not lead to the output pose are left
// out, with a warning, as they could not affect it.
std::optional<CompiledAnimationGraph> CompileAnimationGraph(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics);

}
