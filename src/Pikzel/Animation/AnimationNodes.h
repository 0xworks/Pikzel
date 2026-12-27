#pragma once

#include "Pikzel/Asset/AssetId.h"

#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstdint>
#include <numbers>
#include <string>
#include <string_view>
#include <vector>

// The animation graph's node types, as authored: what each node's properties are, and how they
// are registered with the node graph framework (see docs/NodeGraph.md).
//
// An animation graph ("anim") is a tree of poses flowing into one output node. Poses come from
// two sources, and are combined by blending:
//
//  - Play Clip plays a clip as the Animator does: its time moves on by itself, at a speed, and
//    loops or stops at the end. It gives the graph root motion and clip events. Mirrored, it
//    plays the clip as its mirror image, left for right, root motion included (see Mirror.h),
//    so that one vault serves either hand.
//  - Sample Clip shows a clip at a time given to it, from a graph input or a value on the node. It
//    has no time of its own, so, like scrubbing a clip in the clip viewer, it moves nothing and fires nothing.
//    Mirrored, it shows the clip left for right, so that a lean or aim pose authored to one side
//    serves the other.
//  - Blend Space 1D and Blend Space 2D mix any number of poses, each placed at a point along one
//    parameter or in a space of two, by where a point given to them falls among theirs: a walk,
//    jog and run by speed, or those and their strafes by speed and direction (see BlendSpace.h).
//    Their root motion is mixed with them (see Blend.h). A Blend Space 1D of two samples, at 0
//    and 1, is a plain blend of two poses by a weight.
//  - Layered Blend lays one pose over another through a bone mask: the upper body waving over
//    legs that walk.
//  - Additive adds an additive pose (a difference, such as a lean or a breath) to another pose,
//    optionally through a bone mask.
//  - One Shot plays an action (a pickup, a reload, a flinch) over another pose once each time a
//    trigger fires, fading it in and out again, while the pose beneath carries on.
//  - Two-Bone IK, Aim IK and FABRIK correct a pose so that a chain of it reaches for, or
//    points at, a target (see "IK" below). Target Transform gives them the position and rotation
//    of an entity the Animator names.
//  - Curve gives the value of one of the pose's curves (see Curves.h), to feed any Float input: a
//    weight, a speed, a blend space's point.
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
inline constexpr std::string_view OneShotNodeType = "anim.oneShot";
inline constexpr std::string_view BlendSpace1DNodeType = "anim.blendSpace1D";
inline constexpr std::string_view BlendSpace2DNodeType = "anim.blendSpace2D";
inline constexpr std::string_view OutputPoseNodeType = "anim.output";
inline constexpr std::string_view CurveNodeType = "anim.curve";
inline constexpr std::string_view TwoBoneIKNodeType = "anim.twoBoneIK";
inline constexpr std::string_view AimIKNodeType = "anim.aimIK";
inline constexpr std::string_view FabrikNodeType = "anim.fabrik";
inline constexpr std::string_view CcdIKNodeType = "anim.ccdIK";
inline constexpr std::string_view DlsIKNodeType = "anim.dlsIK";
inline constexpr std::string_view TargetTransformNodeType = "anim.targetTransform";

// Gives the value of the named curve (see Curves.h), or 0 where there is no such curve. So a clip
// can say how strongly a hand should reach for its target, by a curve linked to an IK node's weight.
//
// Which pose the curve is read from depends on what it is linked to:
//
//  - A weight of a node that builds on a pose (an IK node, or a Layered Blend, Additive or One Shot)
//    reads that pose, the node's input or base, as it is in this update.
//  - Any other input (a speed, a time, a blend space's point) reads the graph's whole pose, as it
//    was in the last update, and 0 in the first. These decide where the clips' times get to, and
//    how they are mixed, which the curves' values follow from, so this update's cannot be had.
//
// A layer's weight therefore cannot come from a curve that only the layer's own clips have: it is
// read from the base's.
struct CurveNode {
   std::string Name;
};

struct PlayClipNode {
   AssetId Clip;
   // 1 plays the clip as authored, 2 twice as fast, and a negative speed backwards. An input,
   // so that gameplay can drive it through a graph input.
   float Speed = 1.0f;
   bool IsLooping = true;
   // Plays the clip left for right (see Mirror.h). An input, so that gameplay can choose the side
   // as a move starts. It is read on every update, so it should not change while the clip plays.
   bool IsMirrored = false;
};

struct SampleClipNode {
   AssetId Clip;
   // How far through the clip to show it, from 0 (its start) to 1 (its end): normalized time, as
   // everywhere in the animation system (see Playback.h). An input, normally linked to a
   // graph input.
   float Time = 0.0f;
   // Shows the clip left for right (see Mirror.h). An input, so that gameplay can choose the side.
   bool IsMirrored = false;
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

// Plays its "action" pose over its "base" pose once each time its trigger fires: an action that
// interrupts part of what the character is doing without leaving it, such as picking something up
// or firing a weapon while walking. Unreal calls this playing a montage in a slot.
//
// When the trigger fires, the action starts again from its beginning (see
// AnimationGraphInstance::Restart) and plays until its leading clip reaches its end, the way an At
// End transition finds the end of a state. A looping clip plays one cycle. The action's weight
// rises from 0 to the node's weight over the blend-in duration, holds, and falls back to 0 over
// the blend-out duration before the end, so the action fades over the base rather than snapping
// in and out. A shot shorter than its two blends together never reaches full weight. While the
// action is not playing the node is its base alone, and the action is neither updated nor sampled.
//
// The trigger is ignored while the action plays: a shot always finishes. Restarting
// a shot already playing, as a rapid-fire weapon might want, is left until a game needs it.
//
// Otherwise it is a Layered Blend (or, with Additive ticked, an Additive) whose weight moves by
// itself: the action goes over the base through an optional bone mask, the root motion is the
// base's (an upper-body reload should not move the character), and only the base shares a sync
// group above. The action keeps time of its own, and its clip events are reported, which is how
// gameplay learns when the hand closes on the item or the muzzle flashes.
//
// The blend durations are properties rather than inputs: how an action fades is part of its
// design. The weight is an input, so gameplay can scale a shot down, as for any layer.
struct OneShotNode {
   float Weight = 1.0f;
   // Seconds.
   float BlendInDuration = 0.1f;
   float BlendOutDuration = 0.1f;
   // Whether the action is a difference added to the base (from additive clips) rather than a
   // pose laid over it.
   bool IsAdditive = false;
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
// limited rate is a later step; until then, smooth the value in gameplay.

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

// IK
// --
// The IK nodes each take a pose and give it back with one chain corrected (see
// Animation/AnimationIK.h and the IK subsystem, IK/). What they reach for are ordinary values in
// the skeleton's model space: a Vector3 target position, a Vector3 pole and, for Two-Bone IK, a
// Quaternion target rotation. So a target can be written on the node, or come from a Vector3
// graph input (whose default is set in the graph, and which each Animator can set too), or from
// a Target Transform node.
//
// The target position is bound to a field, so an unlinked target is the point written on the
// node. The pole and the target rotation are optional, and can only be linked: unlinked, the bend
// (or roll) is left as the pose has it, and the end joint keeps its rotation relative to the limb.
// A fixed pole is a Vector3 graph input with a default.
//
// Model space is the space of the skeleton's own entity (its SkeletonPose's), which may carry the
// model's import scale and axes: a model imported in centimetres, Z up, has its targets written
// in centimetres, Z up, too.
//
// Joints are named, as a bone mask names them, and found on each skeleton the graph plays on.
// A name the skeleton does not have leaves the node out, passing its pose through unchanged, and
// is reported.
//
// Each has a weight, from 0 (the pose as it came in) to 1 (fully corrected), which blends the
// corrected joint-local rotations with the incoming ones, so that IK can fade in as a hand
// nears a handle and out as it leaves. An IK node at a negligible weight is skipped.
//
// IK works on full poses: an IK node beneath an Additive node's additive input, where poses are
// differences, is refused.

// The pin type of a target: a place in the world, an entity's transform, given by whoever plays
// the graph. It has no FieldType, so it can only come from a target graph input, which the
// Animator binds to an entity, and only a Target Transform node takes one.
inline constexpr std::string_view TargetPinType = "anim.Target";

// The properties of an animation graph as a whole (see Graph::GetProperties): the skeleton it
// is authored against. Tools list its joints for the joints IK nodes name to be chosen from,
// and point out names it does not have. A compiled graph keeps it (AnimationGraphAsset::skeleton)
// but does not need it: the graph plays on any skeleton, resolving the joints it names against
// each, through the joint map from this one on a skeleton of another rig (see AnimationIK.h).
struct AnimationGraphProperties {
   AssetId Skeleton;
};

// Gives the position and rotation of a target graph input in the skeleton's model space. Whoever
// plays the graph works them out from the target's entity before each evaluation, once the
// update's root motion is known (see AnimationSystem), so the graph never reads the scene. While
// the target has no entity, IK nodes reading its position do nothing, and its rotation or pole
// counts as unlinked.
struct TargetTransformNode {};

// Moves the end joint (a wrist, an ankle) onto the target, turning its parent and grandparent:
// exact, for arms and legs (see IK/TwoBoneIK.h). The middle joint bends towards the pole. With
// a target rotation linked, the end joint takes it too, by the Rotation Weight, for a hand that
// must grip a handle the right way round.
//
// The Rotation Weight is its own input, apart from the Weight, so that one node can place a hand
// by position alone (Rotation Weight 0, the hand keeping its turn relative to the forearm) or
// palm down on a surface (Rotation Weight 1) as gameplay chooses, rather than needing a node for
// each.
struct TwoBoneIKNode {
   rtm::vector4f Target = rtm::vector_zero();
   std::string EndJoint;
   // Overrides the end joint's parent as the middle joint (the elbow or knee), for a rig with
   // twist joints between them. Empty for the parent.
   std::string MiddleJoint;
   float Weight = 1.0f;
   float RotationWeight = 1.0f;
};

// Turns a chain, a little at each joint, so that a ray carried by its last joint points at the
// target: a head or an eye looking (the last joint alone, with no First Joint), a spine and head
// looking, or a spine and arms aiming a weapon held in the hand (see IK/AimIK.h). The ray starts
// at Offset from the last joint and points along its Aim Axis. Each joint but the last takes the
// Chain Weight's share of what is left to turn, from the root out, and the last does the rest. The
// ray turns no further than Max Angle from where the pose points it. With a pole, the up axis is
// rolled towards it.
//
// One node covers both a single joint and a chain, rather than a separate Look At node, since a
// look-at is exactly Aim IK of one joint with no offset.
//
// The chain is named by its first and last joints, with one weight for all of them, rather than a
// weight per joint: one weight distributes a turn the way it is usually wanted, and keeps the node
// as simple to author as the others.
struct AimIKNode {
   rtm::vector4f Target = rtm::vector_zero();
   std::string FirstJoint;
   std::string LastJoint;
   std::array<float, 3> AimAxis = {0.0f, 0.0f, 1.0f};
   std::array<float, 3> UpAxis = {0.0f, 1.0f, 0.0f};
   std::array<float, 3> Offset = {};
   float MaxAngle = std::numbers::pi_v<float>;
   float ChainWeight = 0.5f;
   float Weight = 1.0f;
};

// Curves a chain of any length, from its first joint to its last, towards the target (see
// IK/Fabrik.h): for tails, tentacles and spines. Iterations and Tolerance trade cost for
// accuracy: a distant crowd character can solve with two iterations, the hero with ten.
struct FabrikNode {
   rtm::vector4f Target = rtm::vector_zero();
   std::string FirstJoint;
   std::string LastJoint;
   uint32_t Iterations = 10;
   float Tolerance = 0.001f;
   float Weight = 1.0f;
};

// Turns a chain of any length towards the target one joint at a time, from the end towards the
// root (see IK/Ccd.h), keeping each joint within the character's joint limits (see
// AnimationIKInputs::jointLimits) unless Limited is off. Max Step Angle spreads the turn along the
// chain, at the cost of iterations: CCD otherwise curls the end of the chain first.
struct CcdIKNode {
   rtm::vector4f Target = rtm::vector_zero();
   std::string FirstJoint;
   std::string LastJoint;
   uint32_t Iterations = 20;
   float Tolerance = 0.001f;
   float MaxStepAngle = std::numbers::pi_v<float>;
   bool IsLimited = true;
   float Weight = 1.0f;
};

// Turns a chain of any length towards the target position and, if one is linked, the target
// rotation for its last joint, by damped least squares (see IK/Dls.h), keeping each joint within
// the character's joint limits unless Limited is off. Spreads the turn smoothly along the chain.
// Damping trades accuracy near the target for stability near straight poses; Rotation Weight says
// how much the rotation counts against the position when both cannot be met.
struct DlsIKNode {
   rtm::vector4f Target = rtm::vector_zero();
   std::string FirstJoint;
   std::string LastJoint;
   uint32_t Iterations = 30;
   float Tolerance = 0.001f;
   float Damping = 0.05f;
   float MaxStepAngle = 0.5f;
   float RotationWeight = 1.0f;
   bool IsLimited = true;
   float Weight = 1.0f;
};

// State machines
// --------------
// A State Machine node plays one of several states at a time, and moves between them by
// transitions, cross-fading from one to the next. Its states are nodes of a child graph of their
// own kind ("anim.states"), and its transitions are the links between them, which carry the
// transition's properties (AnimationTransition). Links may form cycles there, as a walk goes to a
// run and back.
//
//  - A State owns an "anim" child graph of its own, whose pose, passed back through the graph's
//    output, is the state's: anything a graph can make, a blend space, a layer, even another
//    state machine.
//  - A Clip State plays one clip, as a Play Clip does, with no child graph. Most states in
//    practice are just a clip, and a Clip State keeps those small.
//  - The Entry node's links name the states the machine may start in. One of them has no
//    conditions: the default. The others are tried first, by priority and then in the order
//    they were made, and the first with a group of conditions that holds names the state instead,
//    so that one machine can start an attack to the left or the right. They are chosen each time
//    the machine starts, when the graph is made and whenever a state holding it is entered. Their
//    other properties (duration, Synchronise, At End) are not used.
//  - Links into an Exit node are transitions out of the machine. When one fires, the machine has
//    finished: it stays in the state it was in, and makes no more transitions until it starts
//    again. Its pose then counts as being at its end, so an At End transition out of the state in
//    the machine above, whose graph holds it, fires. Without an Exit, a nested machine never
//    finishes, and an At End transition above follows the end of the clip of whichever state it
//    is in. An Exit lets a nested machine play its way out, a stand up after a sit, before the
//    machine above moves on.
//  - Links out of an Any State node are transitions from whichever state the machine is in,
//    tried before that state's own: a hit reaction or a fall that can happen in any of them,
//    without a link from each. One to the state the machine is already in (or going to) is
//    passed over, so the state is not restarted while its conditions hold, unless it is
//    inertialized and every group of its conditions needs a trigger: a trigger holds for one
//    update, so the state restarts once each time it fires, as a second step up straight after
//    the first. A machine may have any number of Any State nodes, for tidiness; their links are
//    tried together.
//
// Each state has a name, shown as its node's title and given with the events of the state being
// entered and exited (see AnimationGraphInstance).
//
// Only the state being played is updated and sampled; during a transition, the two being
// crossed between. The others cost nothing, and their clips keep their times until the state is
// entered again, when they start again from the beginning.
//
// A state machine keeps time of its own: it is never part of a sync group above it (a
// synchronised Blend Space), whose shared time would make its states jump as they are entered.

inline constexpr std::string_view StateMachineGraphKind = "anim.states";

// The pin type of the links between states. It carries no value: the links are transitions.
inline constexpr std::string_view TransitionPinType = "anim.Transition";

// The pin type of a trigger graph input: a Bool that gameplay sets to fire something once, such
// as a jump, and that is cleared again after the update that reads it (see
// AnimationGraphInstance::Update). A pin type of its own, rather than a Bool, so that a trigger
// can only be tested by a transition or start a One Shot, and not linked to a node's Bool input,
// which would see it on for only one update.
inline constexpr std::string_view TriggerPinType = "anim.Trigger";

inline constexpr std::string_view StateMachineNodeType = "anim.stateMachine";
inline constexpr std::string_view StateNodeType = "anim.state";
inline constexpr std::string_view ClipStateNodeType = "anim.clipState";
inline constexpr std::string_view EntryNodeType = "anim.entry";
inline constexpr std::string_view ExitNodeType = "anim.exit";
inline constexpr std::string_view AnyStateNodeType = "anim.anyState";

// How a transition's condition tests its graph input. A Bool or trigger is tested for being on
// or off, a Float compared with the condition's value. Equality is left out, as Floats are rarely
// exactly equal: use a Bool.
enum class TransitionTest : uint8_t {
   IsTrue,
   IsFalse,
   Greater,
   Less,
};

// How a transition takes the machine from one state's pose to the next.
enum class TransitionBlend : uint8_t {
   // Both states play for the duration, and their poses are blended linearly from one to the
   // other.
   CrossFade,
   // The state entered takes over at once, and the difference between the pose last shown and
   // its pose, with the velocity the pose had, decays to nothing over the duration (see
   // Inertialization.h). The state left stops.
   Inertialize,
};

// One test of a graph input.
struct TransitionCondition {
   // The graph input, by name.
   std::string Input;
   TransitionTest Test = TransitionTest::IsTrue;
   // What a Greater or Less test compares the input with. Unused by the others.
   float Value = 0.0f;
};

// Conditions that must all hold together: one reason for a transition to fire, such as "grounded
// and jump fired".
struct TransitionConditionGroup {
   std::vector<TransitionCondition> Conditions;
};

// The properties of a link between states: the transition from the state it leaves to the one it
// enters.
//
// A transition's conditions are in groups. It can fire when any group holds, and a group holds
// when all of its conditions do: "(A and B) or C" is the groups [A, B] and [C]. Any mix of "and"
// and "or" can be written this way, and there is no precedence to get wrong.
//
// A transition fires when its conditions hold and, if it is At End, when the state it leaves
// is within the transition's duration of its end, for "play this, then that". At most one
// transition fires from a state in an update: the first, by priority (lowest first), then by the
// order the transitions were made in, whose conditions hold. A transition with no conditions that
// is not At End would fire as soon as its state was entered, so it is refused, and so is an empty
// group, which would always hold and make the other groups pointless.
//
// A cross-fade (the default) plays both states while it runs, and blends their poses linearly over
// the duration. Unless it is Interruptible, once it starts, it finishes, and the state it enters
// decides what happens next. An Interruptible one lets the transitions out of the state it enters
// (and those of Any State) start while it runs: a jump can start halfway through a walk to a run.
// The transition that interrupts it fades from the pose the machine last showed, held still.
//
// An inertialized transition switches to the state it enters at once, and carries the pose's
// offset from it, and the pose's velocity, on into that state's pose, decaying to nothing over
// the duration. Nothing is left running to interrupt, so the state entered's transitions can
// start straight away, Interruptible or not, and At End waits for the very end of the state it
// leaves, as nothing of that state is shown once it starts.
struct AnimationTransition {
   // How long the cross-fade, or the inertialized offset's decay, takes, in seconds. 0 switches
   // at once.
   float Duration = 0.2f;
   TransitionBlend Blend = TransitionBlend::CrossFade;
   // Whether the state entered starts at the normalized time the state it leaves is at, rather
   // than at its start: a walk to a run, keeping the feet in step.
   bool IsSynchronised = false;
   // Whether it waits for the state it leaves to near its end (see above).
   bool IsAtEnd = false;
   // Whether another transition may start while it runs (see above).
   bool IsInterruptible = false;
   uint32_t Priority = 0;
   std::vector<TransitionConditionGroup> ConditionGroups;
};

struct StateMachineNode {
   // Shown as the node's title, to tell a graph's state machines apart (a locomotion machine and
   // an upper-body one, say). Only tools read it.
   std::string Name = "State Machine";
};

struct StateNode {
   std::string Name = "State";
};

// Plays a clip as a Play Clip node does.
struct ClipStateNode {
   std::string Name = "State";
   AssetId Clip;
   float Speed = 1.0f;
   bool IsLooping = true;
   bool IsMirrored = false;
};

struct EntryNode {};

struct ExitNode {};

struct AnyStateNode {};

// Registers the "anim" and "anim.states" graph kinds, their pin types, and the nodes above.
void RegisterAnimationNodes(NodeRegistry& registry);

}
