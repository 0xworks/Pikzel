#pragma once

#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Inertialization.h"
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
// An IK node passes the first pass straight through to its input, as it has no time of its own.
// In the second it evaluates its input into its own pose and corrects that in place (see
// AnimationIK.h), with the chains handed to EvaluatePose. The targets handed with them, which
// must be given between the passes as they are resolved once root motion is known (see
// AnimationSystem), are written into the Target Transform nodes' value slots first.
//
// Curves
// ------
// A pose's curves (see Curves.h) are worked out by a walk of their own, EvaluateCurves, which makes
// the same choices as the second pass and blends by the same weights, but samples no joints. It
// needs only the times and weights the first pass leaves, so the curves of any node's pose can be
// had as soon as that node has been updated, without waiting for the pose. That is what lets a
// Curve node give a weight this update's value:
//
//  - A Layered Blend, Additive or One Shot, in the first pass, updates its base, then reads the
//    base's curves for its weight, which says whether its second input is played at all.
//  - An IK node, in the second pass, reads its input's before correcting it.
//
// Every other input a Curve node feeds is used to work the times out, so it has the value from the
// whole pose the last update made, written into its slot as the first pass starts. The whole
// pose's curves are worked out at the end of the second pass.
//
// Walking again for each node that asks costs little, as a clip has a few numbers for curves where
// it has a transform for every joint, and nothing in a graph whose weights read none.
//
// One Shots
// ---------
// A One Shot keeps, in the instance, whether its action is playing, how long it has played, and
// the weight its action has after the last update. In the first pass its base is updated as a
// Layered Blend's is. Then, if the action is not playing and the trigger is on, the action is
// restarted from its beginning and starts playing. While it plays, the time its leading clip has
// left (GetRemainingTime) is asked before it moves, as an At End transition asks: if this update
// reaches the end, the action plays exactly what is left, so that a looping clip does not go
// round, and stops; otherwise it plays the whole update. The weight is worked out from how long
// it has played and how long it has left (see OneShotNode in AnimationNodes.h), and kept, so that
// the second pass, and tools, use the weight the first pass decided on rather than working it out
// again. An action with nothing to keep time (no clip, or a paused one) has no end to play
// towards, so it stops as soon as it starts.
//
// A clip input given another clip as the graph plays changes what its nodes play, not where
// they are: a Play Clip keeps its normalized time, so a walk swapped for another walk carries on
// from the same point in its cycle.
//
// State machines
// --------------
// Each State Machine node keeps, in the instance, the state it is in and the transition it is
// making, if any. In the first pass, a State Machine that is not in a transition first looks for
// one to start, trying Any State's transitions and then its state's, in order, and taking the
// first whose conditions hold (see FindTransition). Starting one restarts the state it enters, from its beginning, or,
// for a synchronised transition, from the normalized time of the state it leaves. Then:
//
//  - Out of a transition, only the current state is updated: the others cost nothing.
//  - In one, the transition's time moves on by the update's time, and its weight, how far
//    through it is, is that time over its duration. Both states are updated, unless one is at a
//    negligible weight, and their root motion blended by the weight. The transition's time and
//    the state entered move on by the whole update, so a transition that ends partway through
//    an update loses none of it: a 0.5 s transition updated by 0.7 s ends with the state entered
//    0.7 s in, as if it had been played alone for the last 0.2 s.
//  - A transition whose time reaches its duration ends: the state entered becomes the current
//    one, and the next update may start another transition from it. One with no duration ends in
//    the update it starts in: a cut.
//
// Time in a transition always runs forwards, as a cross-fade does, even when the graph is played
// backwards.
//
// The second pass makes the same choices from where the first left the machine: the current
// state's pose, or, in a transition, the two states' poses blended by its weight.
//
// Events say when a state is entered (when a transition into it starts) and exited (when a
// transition out of it ends), beside clip events, in the order they happened.
//
// Interruptions
// -------------
// During an Interruptible transition, the machine also looks for a transition to start, as if
// it were already in the state it is going to: Any State's, then that state's own. One that
// starts interrupts the transition. The pose to fade from is itself a blend of two states, and
// the new transition may lead back into either of them, which restarts it, so the machine fades
// from a copy of the pose it last showed, held still, rather than from the two states playing
// on. That pose is copied in EvaluatePose, during every Interruptible transition (one pose per
// update), since the first pass has no skeleton to make it with. The held pose moves the
// character on as it moved in the update before the interruption, so a character interrupted
// mid-run does not slow down while the fade runs. The interrupted transition's states stop: the
// state it left is exited at once, and the one it entered becomes the current state, exited
// when the new transition ends. Without a pose to hold (a graph updated but never evaluated),
// the machine fades from the state it was going to, as if the transition had finished.
//
// Holding a pose is Unreal's answer (a pose snapshot); Unity instead fades from the interrupted
// blend as it plays on, which would need two transitions' worth of states to play at once.
//
// Inertialization
// ---------------
// An inertialized transition (TransitionBlend::Inertialize) is, to the first pass, a cut: the state
// it enters is restarted and becomes the current state at once, the state it leaves is exited in
// the same update (StateEntered, then StateExited), and only the current state is updated, so the
// root motion, events and warp windows are the state entered's alone. What remains of the
// transition is an offset, kept per machine, that decays over the transition's duration, its
// elapsed time moved on in the first pass like a cross-fade's.
//
// The offset is the second pass's. A machine with any inertialized transition keeps the last two
// poses it showed, and the update each was made in. On the first evaluation after an inertialized
// transition starts, the offset is measured (MeasureInertialization) from the pose shown in the
// update before, and its velocity from the one before that, against the state entered's pose; it
// is then added, decayed, to whatever the machine shows (ApplyInertialization) until the duration
// is up. Added to whatever the machine shows, so that a cross-fade starting while it decays fades
// from a pose that still has the offset, and an inertialized transition starting while another's
// offset decays measures from the pose with the old offset in it, which it replaces. Without a pose
// shown in the update before (a graph updated but not evaluated, or a machine nested in a state
// that was not playing), there is nothing to carry over, and the transition is a cut.
//
// Because the state left stops, an At End transition that inertializes waits for that state's very
// end rather than starting the duration before it. The end falls within an update, so that update
// is split: the state left plays what it has left, to its end, and the state entered the rest,
// their root motion joined. Otherwise the cut would drop the end of the clip, and a character
// moved by root motion would lose up to a step's movement, then stand still for one if the state
// entered has none.
//
// A machine starts in the state its Entry node chooses (ChooseEntry) from the graph inputs'
// values at the time: when the instance is made, for every machine, and again whenever Restart
// starts a machine over, as entering the state that holds it does. So the root machine chooses
// from the inputs' defaults, and a nested one from the inputs as they are when it is entered.
//
// A transition to an Exit starts no cross-fade. It marks the machine finished: the machine stays
// in its state, which goes on playing, and tries no more transitions until it is started again.
// A finished machine's pose counts as at its end (GetRemainingTime), which is what an At End
// transition in the machine above waits for. Since the machine above tries its transitions
// before its states are updated, it sees the finish in the update after the one it happens in.
//
// When a graph is compiled again while it plays, a new instance can carry over what the old one
// was doing (CarryOver), so that editing a graph while a scene plays does not send every
// character back to its start.
namespace Pikzel {

class Clip;
class Skeleton;

enum class AnimationGraphEventKind : uint8_t {
   // A clip event a Play Clip passed.
   Clip,
   // A transition into a state started.
   StateEntered,
   // A transition out of a state ended.
   StateExited,
};

// Something that happened in an update. A clip event names its clip, as a clip slot (whose clip
// is the instance's GetClips()[clip]), and the event, as an index into that clip's events. A
// state event names its state machine, as an index into the compiled graph's, and the state, as
// an index into that state machine's states. A state entered also says how much of the update, in
// seconds, it has already played: all of it, unless the update was split where the state left
// ended (an inertialized At End transition). It is 0 for the other kinds.
struct AnimationGraphEvent {
   AnimationGraphEventKind kind = AnimationGraphEventKind::Clip;
   uint32_t clip = 0;
   uint32_t event = 0;
   uint32_t stateMachine = 0;
   uint32_t state = 0;
   float timeInState = 0.0f;

   bool operator==(const AnimationGraphEvent&) const = default;
};

// A clip's warp window that played in an update (see MotionWarping.h), for the animation system
// to warp the update's root motion with: the clip slot (whose clip is the instance's
// GetClips()[clip]), the window, as an index into that clip's warp windows, and the stretch of
// the clip that played. Only clips whose root motion the graph uses report their windows: those
// laid over a base by a Layered Blend, Additive or One Shot do not, as their movement is not
// the character's. A clip played mirrored reports that it was, so that the window's contact is
// mirrored too (see WarpRootMotion).
struct AnimationGraphWarp {
   uint32_t clip = 0;
   uint32_t window = 0;
   PlaybackSpan span;
   bool isMirrored = false;
};

// What an IK node did in the last evaluation.
enum class IKNodeStatus : uint8_t {
   // It was not evaluated: not in use, or no pose has been evaluated yet.
   NotEvaluated,
   // At a negligible weight, so its input passed through.
   Skipped,
   // Its joints could not be found on the skeleton (see ResolveIKChains).
   NoChain,
   // Its target has no value.
   NoTargetValue,
   Solved,
};

// An IK node's last solve, for tools: what it reached for, and how near it came. Positions are in
// the skeleton's model space.
struct AnimationIKState {
   IKNodeStatus status = IKNodeStatus::NotEvaluated;
   // While Solved: whether the target was reached, and by how far it was missed (see IKResult).
   bool isReached = false;
   float error = 0.0f;
   // While Solved: the target's position, and the pole's, if it has one.
   std::array<float, 3> target = {};
   std::optional<std::array<float, 3>> pole;

   bool operator==(const AnimationIKState&) const = default;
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
   // The weight of a Layered Blend, Additive or IK node, clamped to [0, 1] as it is used, or the
   // weight a One Shot's action has now (0 while it is not playing).
   std::optional<float> blendWeight;
   // A Blend Space's point (Y is 0 for one of one dimension).
   std::optional<std::array<float, 2>> point;
   // Whether a Blend Space is synchronised.
   bool isSynchronised = false;
   // A State Machine's current state, and, in a transition, the state it is going to and how far
   // through the transition it is, from 0 to 1: indices into its state machine's states. Of the
   // State Machine's share, the current state has 1 - progress and the next state progress (the
   // current state all of it, out of a transition).
   std::optional<uint32_t> currentState;
   std::optional<uint32_t> nextState;
   // In a transition, which one: an index into its state machine's transitions, which says
   // whether it left a state or Any State.
   std::optional<uint32_t> transition;
   float transitionProgress = 0.0f;
   // Whether a State Machine's transition fades from the pose held when it interrupted another,
   // rather than from currentState, which is then not played (see "Interruptions").
   bool isFromHeldPose = false;
   // While an inertialized transition's offset decays (see "Inertialization"), which transition
   // (an index into its state machine's transitions) and how far through the decay it is, from 0
   // to 1. The machine is in the state the transition entered, currentState.
   std::optional<uint32_t> inertialization;
   float inertializationProgress = 0.0f;
   // Whether a State Machine has finished, by a transition to its Exit.
   bool isFinished = false;
   // An IK node's last solve.
   std::optional<AnimationIKState> ik;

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

   // Return false if the graph has no Vector3 (or Quaternion) input of that name.
   bool SetVector3Input(std::string_view name, const rtm::vector4f& value);
   bool SetQuaternionInput(std::string_view name, const rtm::quatf& value);
   // The Vector3 or Quaternion input at index (of CompiledAnimationGraph::GetVectorInputs) as
   // four floats: x, y, z, and 0 for a Vector3 or w for a Quaternion.
   void SetVectorInput(uint32_t index, const std::array<float, 4>& value);
   std::array<float, 4> GetVectorInput(uint32_t index) const;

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
   //
   // Trigger graph inputs are turned off again at the end: they fire the transitions they can in
   // the update after they are set, and no other.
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
   // ik holds what IK nodes need: their chains, resolved for skeleton, and the targets' values in
   // its model space (see AnimationIKInputs). An IK node with no chain or no target passes its
   // input through, and so does every IK node when ik is left empty.
   //
   // Throws std::invalid_argument if clips or masks is not one per slot, a mask is neither empty
   // nor one weight per joint, pose is not one transform per joint, or ik's chains or targets
   // are neither empty nor one per IK node and target input.
   void EvaluatePose(std::span<const Clip* const> clips, const Skeleton& skeleton, std::span<rtm::vqvf> pose, std::span<const std::span<const float>> masks = {}, const AnimationIKInputs& ik = {});

   // The curves of the pose the last EvaluatePose made (see Curves.h).
   std::span<const CurveValue> GetCurves() const;

   // How far the graph's root motion moved the character in the last update, in the skeleton's
   // model space (see RootMotion.h).
   const rtm::vqvf& GetRootMotion() const;

   // The clip events passed in the last update, in the order they were passed.
   std::span<const AnimationGraphEvent> GetEvents() const;

   // The warp windows played in the last update, in the order they were played: usually none,
   // or one, from the clip of the move being played; two while a state machine cross-fades
   // between moves that both have one.
   std::span<const AnimationGraphWarp> GetWarps() const;

   // What each IK node did in the last EvaluatePose, one per IK of the compiled graph (GetIKs).
   std::span<const AnimationIKState> GetIKStates() const;

   // The state of every node of the compiled graph, in the graph's order, as the instance stands
   // now: what the last update left, under the graph input values set since. For tools, such as
   // the graph editor showing a character's graph as it plays; it allocates, and is not needed
   // to play the graph. Its weights make the same choices of inputs as the passes do.
   std::vector<AnimationNodeState> InspectNodes() const;

   // Takes what it can from previous, an instance of another compiled graph, normally an older
   // compile of the same source: the values of graph inputs and clip inputs of the same name and
   // type, the times of Play Clips and Blend Spaces compiled from the same authored node (by
   // source path), the state each State Machine is in, by the state's authored node, and where
   // each One Shot is in its action, by the One Shot's authored node. A
   // transition previous was making is taken as finished, in the state it was going to. Anything
   // it cannot match stays as a new instance has it. previous's graph must still be alive.
   void CarryOver(const AnimationGraphInstance& previous);

private:
   // Where a State Machine node is: its current state, and, in a transition, which one (an index
   // into its state machine's transitions) and how long it has run.
   struct MachineState {
      uint32_t current = 0;
      std::optional<uint32_t> transition;
      float elapsed = 0.0f;
      // Whether a transition to its Exit has fired since it last started.
      bool isFinished = false;
      // Whether the transition fades from the held pose (MachinePoses::held) rather than from
      // the current state, having interrupted another.
      bool isFromHeldPose = false;
      // Whether MachinePoses::last holds the pose of the transition now running, as last
      // evaluated: what an interruption would hold.
      bool hasLastPose = false;
      // The root motion of the last update and its length, and, while fading from the held
      // pose, those of the update before the interruption, which the held pose goes on moving
      // at. Unset, and not read, while their steps are 0.
      rtm::vqvf lastMotion{};
      float lastStep = 0.0f;
      rtm::vqvf heldMotion{};
      float heldStep = 0.0f;
      // While an inertialized transition's offset decays: which transition, how long it has
      // decayed, and whether the offset has yet to be measured, in the next evaluation.
      std::optional<uint32_t> inertialization;
      float inertializationElapsed = 0.0f;
      bool isInertializationPending = false;
   };

   // The poses a State Machine keeps for interruptions: the last one it evaluated, during an
   // Interruptible transition, and the one held since an interruption, each with its curves.
   // Swapped when a transition is interrupted. Empty until a machine first needs them.
   //
   // And for inertialization, in a machine with an inertialized transition: the last two poses it
   // showed, the updates they were shown in (as counted by m_UpdateCount) and the step between
   // them, and the offsets being decayed.
   struct MachinePoses {
      std::vector<rtm::vqvf> last;
      std::vector<rtm::vqvf> held;
      CurveValues lastCurves;
      CurveValues heldCurves;
      std::vector<rtm::vqvf> shown;
      std::vector<rtm::vqvf> shownBefore;
      uint64_t shownUpdate = 0;
      uint64_t shownBeforeUpdate = 0;
      float shownStep = 0.0f;
      std::vector<InertializationOffset> offsets;
   };

   // Where a One Shot node is: whether its action is playing, for how long it has played, and the
   // weight it is laid over the base at, as of the last update.
   struct OneShotState {
      bool isPlaying = false;
      float elapsed = 0.0f;
      float weight = 0.0f;
   };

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
   // How far through its transition a State Machine is, from 0 to 1: 1 for one of no duration,
   // and 0 out of a transition.
   float GetTransitionWeight(const AnimationGraphNode& node) const;
   rtm::vqvf UpdateStateMachine(const AnimationGraphNode& node, std::span<const Clip* const> clips, float deltaTime);
   rtm::vqvf UpdateMachineStates(const AnimationGraphNode& node, std::span<const Clip* const> clips, float deltaTime);
   // The first transition that can start now, out of Any State or the State Machine's current
   // state (in a transition, the state it is going to), as an index into its state machine's
   // transitions: a group of its conditions holds and, for one At End, the state will be within
   // the transition's duration of its end by the end of the update.
   std::optional<uint32_t> FindTransition(const AnimationGraphNode& node, std::span<const Clip* const> clips, float deltaTime) const;
   // Whether any of a transition's condition groups holds, or it has none.
   bool IsAnyGroupTrue(const AnimationStateMachine& machine, const AnimationStateTransition& transition) const;
   bool IsRestart(const AnimationStateMachine& machine, const AnimationStateTransition& transition) const;
   bool IsConditionTrue(const AnimationTransitionCondition& condition) const;
   // The state a machine starts in: the first of its Entry node's choices whose conditions hold,
   // or its default.
   uint32_t ChooseEntry(const AnimationStateMachine& machine) const;
   // How many seconds of playback the node's pose has left before its leading clip reaches its
   // end (its start, when played backwards), at its current rate; nothing if no clip leads it,
   // or its clip is paused. direction is 1, or -1 when the graph is played backwards. A State
   // Machine with an Exit has none left once it has finished, and is never otherwise at its end.
   std::optional<float> GetRemainingTime(uint32_t index, std::span<const Clip* const> clips, float direction) const;
   // Puts the node's pose back to its start, as when the state holding it is entered: every
   // Play Clip and Blend Space beneath at its start (a Play Clip at its end, at a negative
   // speed), or, given a time, at that normalized time, and every State Machine in the state its
   // Entry node chooses now.
   void Restart(uint32_t index, std::optional<float> time);
   // sync is the stretch of shared time a synchronised Blend Space above the node played in this
   // update, or null when the node is in no synchronised Blend Space.
   rtm::vqvf UpdateNode(uint32_t index, std::span<const Clip* const> clips, float deltaTime, const PlaybackSpan* sync);
   std::optional<float> GetRate(uint32_t index, std::span<const Clip* const> clips) const;
   // Reports the clip events a Play Clip passed over span, and returns its root motion over it.
   rtm::vqvf PlaySpan(const AnimationGraphNode& node, const Clip& clip, const PlaybackSpan& span);
   float GetSampleTime(const AnimationGraphNode& node, const Clip& clip) const;
   // Whether a Layered Blend, Additive or One Shot adds its second input rather than blending it.
   bool IsOverlayAdditive(const AnimationGraphNode& node) const;
   // Whether a Play Clip's Mirror flag is on.
   bool IsMirrored(const AnimationGraphNode& node) const;
   void EvaluateNode(uint32_t index, std::span<const Clip* const> clips, std::span<const std::span<const float>> masks, const AnimationIKInputs& ik, const Skeleton& skeleton, std::span<rtm::vqvf> pose, uint32_t poseBuffer);
   void EvaluateStateMachine(uint32_t index, std::span<const Clip* const> clips, std::span<const std::span<const float>> masks, const AnimationIKInputs& ik, const Skeleton& skeleton, std::span<rtm::vqvf> pose, uint32_t poseBuffer);
   // Writes the curves of the node's pose, as the last update left it, into curves (see "Curves"
   // above). curveBuffer is as EvaluateNode's poseBuffer.
   void EvaluateCurves(uint32_t index, std::span<const Clip* const> clips, CurveValues& curves, uint32_t curveBuffer = 0);
   // Works out the curves of a node's pose, if any Curve node reads them, and writes them into
   // their slots.
   void ReadPoseCurves(uint32_t pose, std::span<const Clip* const> clips);
   void WriteCurveSlots(uint32_t pose, std::span<const CurveValue> curves);
   // Adds a State Machine's inertialized offset to the pose it shows, measuring it first if its
   // transition has just started, and keeps the pose for the next one (see "Inertialization").
   void InertializeStateMachine(const AnimationGraphNode& node, std::span<rtm::vqvf> pose);
   // Starts a One Shot's action if its trigger is on, and moves the action on while it plays (see
   // "One Shots" above). Its base is updated by the caller.
   void UpdateOneShot(const AnimationGraphNode& node, std::span<const Clip* const> clips, float deltaTime);
   // Corrects the pose an IK node's input left, in place.
   void ApplyIKNode(const AnimationGraphNode& node, const AnimationIKInputs& ik, const Skeleton& skeleton, std::span<rtm::vqvf> pose);
   // A node's weight, clamped to [0, 1].
   float GetBlendWeight(const AnimationGraphNode& node) const;
   // The weight a Layered Blend, Additive or One Shot lays its second input over its first at: the
   // node's weight, or, for a One Shot, its action's weight as of the last update.
   float GetOverlayWeight(const AnimationGraphNode& node) const;
   // A clip node's clip, or null if it has none, or one of the wrong kind (additive or not).
   static const Clip* FindClip(const AnimationGraphNode& node, std::span<const Clip* const> clips);
   bool IsSynchronised(const AnimationGraphNode& node) const;
   // The normalized time of the Play Clip that leads the node's pose: the clip itself, for a
   // Blend Space the leader of its heaviest sample, and for a Layered Blend or Additive
   // that of its base. Nothing if no Play Clip is beneath it.
   std::optional<float> GetLeaderTime(uint32_t index) const;

   const CompiledAnimationGraph* m_Graph;
   // [graph inputs | Vector3 and Quaternion graph inputs | constants], as the compiled graph lays
   // them out.
   std::vector<float> m_Values;
   // Whether each Target Transform node's target had a value in the last evaluation, so that its
   // outputs did.
   std::vector<bool> m_IsTargetSet;
   // [clip inputs | clips chosen on nodes], likewise.
   std::vector<AssetId> m_Clips;
   // Each Play Clip's normalized time, and each Blend Space's shared time, at its node's state index.
   std::vector<float> m_Times;
   // Each State Machine node's state, at its node's stateMachine index.
   std::vector<MachineState> m_Machines;
   // Each State Machine node's poses for interruptions and inertialization, likewise.
   std::vector<MachinePoses> m_MachinePoses;
   // Whether each State Machine has an inertialized transition, so must keep the poses it shows.
   std::vector<bool> m_IsMachineInertialized;
   // How many times Update has run, so that a pose kept for inertialization is known to be from
   // the update before.
   uint64_t m_UpdateCount = 0;
   // Each One Shot node's state, at its node's oneShot index.
   std::vector<OneShotState> m_OneShots;
   // The poses nodes hold their inputs other than their first in: GetPoseBufferCount() of them,
   // one after another, each of the skeleton's joint count.
   std::vector<rtm::vqvf> m_PoseBuffers;
   // Likewise for EvaluateCurves, and the curves of the pose ReadPoseCurves was last asked for.
   std::vector<CurveValues> m_CurveBuffers;
   CurveValues m_ReadCurves;
   // The curves of the graph's pose.
   CurveValues m_Curves;
   // Room for MirrorPose to work in: two transforms per joint.
   std::vector<rtm::vqvf> m_MirrorScratch;
   // Each IK node's last solve, at its node's ik index, and the chain being solved, kept between
   // evaluations so that they allocate only once.
   std::vector<AnimationIKState> m_IKStates;
   AnimationIKScratch m_IKScratch;

   rtm::vqvf m_RootMotion;
   std::vector<AnimationGraphEvent> m_Events;
   // The events one node passed. Kept between updates so that it allocates only once.
   std::vector<uint32_t> m_CrossedEvents;
   std::vector<AnimationGraphWarp> m_Warps;
   // Whether the root motion of the nodes being updated is the character's, so that their warp
   // windows count: false while updating what a Layered Blend, Additive or One Shot lays over
   // its base.
   bool m_IsRootMotionUsed = true;
};

}
