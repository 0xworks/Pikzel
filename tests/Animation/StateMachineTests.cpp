#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <any>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;

const pk::AssetId s_WalkId{.High = 3, .Low = 1};
const pk::AssetId s_StrafeId{.High = 3, .Low = 2};


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// One joint, at rest at (0, 1, 0).
pk::Skeleton
MakeSkeleton() {
   return pk::Skeleton({"Root"}, {pk::NoParent}, {Translation(0.0f, 1.0f, 0.0f)});
}


// Two seconds, in three frames: the joint moves from x = 0 to x = 4, and the root track from
// z = 0 to z = 2.
pk::Clip
MakeWalkClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 3};
   return pk::Clip(2.0f, 3, std::move(joints), {}, {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(4.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)});
}


// One second, in two frames, holding the joint at x = 10.
pk::Clip
MakeStrafeClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 1};
   return pk::Clip(1.0f, 2, std::move(joints), {}, {rtm::vector_set(10.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)});
}


// A graph whose output is a State Machine, built up state by state.
struct StateMachineFixture {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   pk::NodeId machine = pk::NodeId::Invalid;
   pk::NodeId entry = pk::NodeId::Invalid;

   StateMachineFixture() {
      pk::RegisterAnimationNodes(registry);
      const pk::NodeId output = pk::CreateNode(graph, registry, pk::OutputPoseNodeType);
      machine = pk::CreateNode(graph, registry, pk::StateMachineNodeType);
      REQUIRE(pk::CreateLink(graph, registry, {machine, "pose"}, {output, "pose"}));
      entry = pk::CreateNode(States(), registry, pk::EntryNodeType);
   }

   pk::Graph& States() {
      return *graph.FindNode(machine)->FindChild("states");
   }

   pk::NodeId AddClipState(const std::string& name, const pk::AssetId clip, const bool isLooping = true) {
      return AddClipState(States(), name, clip, isLooping);
   }

   pk::NodeId AddClipState(pk::Graph& states, const std::string& name, const pk::AssetId clip, const bool isLooping = true) {
      const pk::NodeId node = pk::CreateNode(states, registry, pk::ClipStateNodeType);
      std::any_cast<pk::ClipStateNode&>(states.FindNode(node)->properties) = {.Name = name, .Clip = clip, .IsLooping = isLooping};
      return node;
   }

   void SetEntry(const pk::NodeId state) {
      REQUIRE(pk::CreateLink(States(), registry, {entry, "start"}, {state, "in"}));
   }

   pk::AnimationTransition& AddTransition(const pk::NodeId from, const pk::NodeId to, pk::AnimationTransition properties) {
      return AddLink(States(), {from, "out"}, {to, "in"}, std::move(properties));
   }

   // A link of the Entry node, with conditions, choosing the state to start in.
   pk::AnimationTransition& AddEntryChoice(const pk::NodeId state, pk::AnimationTransition properties) {
      return AddLink(States(), {entry, "start"}, {state, "in"}, std::move(properties));
   }

   pk::AnimationTransition& AddLink(pk::Graph& states, const pk::PinRef from, const pk::PinRef to, pk::AnimationTransition properties) {
      REQUIRE(pk::CreateLink(states, registry, from, to));
      pk::Link& link = *states.FindLink(from, to);
      auto& transition = std::any_cast<pk::AnimationTransition&>(link.properties);
      transition = std::move(properties);
      return transition;
   }

   // A State whose pose is a State Machine of its own, with an Entry node.
   struct Nested {
      pk::NodeId state = pk::NodeId::Invalid;
      pk::NodeId machine = pk::NodeId::Invalid;
      pk::NodeId entry = pk::NodeId::Invalid;
      pk::Graph* states = nullptr;
   };

   Nested AddNestedMachine(const std::string& name) {
      Nested nested;
      nested.state = pk::CreateNode(States(), registry, pk::StateNodeType);
      std::any_cast<pk::StateNode&>(States().FindNode(nested.state)->properties).Name = name;
      pk::Graph& pose = *States().FindNode(nested.state)->FindChild("pose");
      nested.machine = pk::CreateNode(pose, registry, pk::StateMachineNodeType);
      const auto output = std::ranges::find(pose.GetNodes(), pk::InterfaceOutputNodeType, &pk::Node::type);
      REQUIRE(pk::CreateLink(pose, registry, {nested.machine, "pose"}, {output->id, "pose"}));
      nested.states = pose.FindNode(nested.machine)->FindChild("states");
      nested.entry = pk::CreateNode(*nested.states, registry, pk::EntryNodeType);
      return nested;
   }

   void AddBoolInput(const std::string& name) {
      graph.AddInput(pk::CreateGraphInput(registry, name, "Bool"));
   }

   void AddFloatInput(const std::string& name) {
      graph.AddInput(pk::CreateGraphInput(registry, name, "Float"));
   }

   void AddTriggerInput(const std::string& name) {
      graph.AddInput(pk::CreateGraphInput(registry, name, pk::TriggerPinType));
   }

   std::optional<pk::CompiledAnimationGraph> Compile(std::vector<pk::Diagnostic>& diagnostics) const {
      return pk::CompileAnimationGraph(graph, registry, diagnostics);
   }

   pk::CompiledAnimationGraph CompileOrFail() const {
      std::vector<pk::Diagnostic> diagnostics;
      std::optional<pk::CompiledAnimationGraph> compiled = Compile(diagnostics);
      for (const pk::Diagnostic& diagnostic : diagnostics) {
         UNSCOPED_INFO(pk::FormatDiagnostic(diagnostic, graph, registry));
      }
      REQUIRE(compiled.has_value());
      return std::move(*compiled);
   }
};


// A transition that fires while the Bool input is on.
pk::AnimationTransition
WhenOn(const std::string& input, const float duration = 0.2f) {
   return {.Duration = duration, .ConditionGroups = {{.Conditions = {{.Input = input, .Test = pk::TransitionTest::IsTrue}}}}};
}


// A transition that fires when any of the groups of conditions holds.
pk::AnimationTransition
WhenAny(std::vector<pk::TransitionConditionGroup> groups) {
   return {.Duration = 0.0f, .ConditionGroups = std::move(groups)};
}


bool
HasError(const std::vector<pk::Diagnostic>& diagnostics, const std::vector<pk::NodeId>& path) {
   return std::ranges::any_of(diagnostics, [&](const pk::Diagnostic& diagnostic) {
      return diagnostic.severity == pk::DiagnosticSeverity::Error && diagnostic.path == path;
   });
}


// The clips of a graph's slots, by id: the walk and the strafe clip.
struct Clips {
   pk::Clip walk = MakeWalkClip();
   pk::Clip strafe = MakeStrafeClip();

   std::vector<const pk::Clip*> For(const pk::AnimationGraphInstance& instance) const {
      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : instance.GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : id == s_StrafeId ? &strafe
                                                                   : nullptr);
      }
      return clips;
   }
};


// The State Machine node's state, as tools see it.
pk::AnimationNodeState
InspectMachine(const pk::AnimationGraphInstance& instance) {
   const pk::CompiledAnimationGraph& graph = instance.GetGraph();
   return instance.InspectNodes()[graph.GetRoot()];
}

}


TEST_CASE("A state machine compiles its states, transitions and conditions", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("moving");
   fixture.AddFloatInput("speed");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_StrafeId);
   const pk::NodeId run = fixture.AddClipState("Run", s_WalkId);
   fixture.SetEntry(idle);
   // Made in this order, but Run's has the lower priority number, so it is tried first.
   pk::AnimationTransition toWalk = WhenOn("moving");
   toWalk.Priority = 1;
   fixture.AddTransition(idle, walk, toWalk);
   fixture.AddTransition(idle, run, {.Priority = 0, .ConditionGroups = {{.Conditions = {{.Input = "speed", .Test = pk::TransitionTest::Greater, .Value = 3.0f}}}}});
   fixture.AddTransition(walk, idle, {.Duration = 0.5f, .IsAtEnd = true});
   fixture.AddTransition(run, idle, {.ConditionGroups = {{.Conditions = {{.Input = "moving", .Test = pk::TransitionTest::IsFalse}}}}});

   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   REQUIRE(compiled.GetStateMachines().size() == 1);
   const pk::AnimationGraphNode& root = compiled.GetNodes()[compiled.GetRoot()];
   CHECK(root.kind == pk::AnimationNodeKind::StateMachine);
   CHECK(root.source == std::vector{fixture.machine});

   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[root.stateMachine];
   REQUIRE(machine.states.size() == 3);
   CHECK(machine.entry == 0);
   CHECK(machine.states[0].name == "Idle");
   CHECK(machine.states[1].name == "Walk");
   CHECK(machine.states[2].source == std::vector{fixture.machine, run});
   // A Clip State is a Play Clip, named by the state's path.
   CHECK(compiled.GetNodes()[machine.states[1].node].kind == pk::AnimationNodeKind::PlayClip);
   CHECK(compiled.GetNodes()[machine.states[1].node].source == std::vector{fixture.machine, walk});

   REQUIRE(machine.states[0].transitionCount == 2);
   const pk::AnimationStateTransition& first = machine.transitions[machine.states[0].firstTransition];
   CHECK(first.target == 2);
   REQUIRE(first.groupCount == 1);
   const pk::AnimationConditionGroup& group = machine.groups[first.firstGroup];
   REQUIRE(group.conditionCount == 1);
   const pk::AnimationTransitionCondition& condition = machine.conditions[group.firstCondition];
   CHECK(condition.test == pk::TransitionTest::Greater);
   CHECK(condition.threshold == 3.0f);
   CHECK(condition.value == *compiled.FindInput("speed"));
   CHECK(machine.transitions[machine.states[0].firstTransition + 1].target == 1);

   const pk::AnimationStateTransition& atEnd = machine.transitions[machine.states[1].firstTransition];
   CHECK(atEnd.isAtEnd);
   CHECK(atEnd.duration == 0.5f);
   CHECK(atEnd.groupCount == 0);
   // Each state's pose may be the one blended into a buffer during a transition.
   CHECK(compiled.GetPoseBufferCount() == 1);
}


TEST_CASE("A State plays the pose its own graph passes to its output", "[animation][graph][states]") {
   StateMachineFixture fixture;
   const pk::NodeId state = pk::CreateNode(fixture.States(), fixture.registry, pk::StateNodeType);
   fixture.SetEntry(state);
   pk::Graph& pose = *fixture.States().FindNode(state)->FindChild("pose");
   const pk::NodeId play = pk::CreateNode(pose, fixture.registry, pk::PlayClipNodeType);
   std::any_cast<pk::PlayClipNode&>(pose.FindNode(play)->properties).Clip = s_WalkId;
   const auto output = std::ranges::find(pose.GetNodes(), pk::InterfaceOutputNodeType, &pk::Node::type);
   REQUIRE(output != pose.GetNodes().end());
   REQUIRE(pk::CreateLink(pose, fixture.registry, {play, "pose"}, {output->id, "pose"}));

   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   REQUIRE(machine.states.size() == 1);
   // The Play Clip inside the state is named by its full path, through the machine and the state.
   CHECK(compiled.GetNodes()[machine.states[0].node].source == std::vector{fixture.machine, state, play});
}


TEST_CASE("A state machine reports what it cannot compile", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("moving");
   fixture.AddFloatInput("speed");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   std::vector<pk::Diagnostic> diagnostics;

   SECTION("No entry") {
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, fixture.entry}));
   }
   SECTION("A transition with no conditions that is not At End") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, walk, {});
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, idle}));
   }
   SECTION("A condition group with no conditions") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, walk, WhenAny({{.Conditions = {{.Input = "moving"}}}, {}}));
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, idle}));
   }
   SECTION("A condition on a graph input that does not exist") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, walk, WhenOn("jumping"));
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, idle}));
   }
   SECTION("A Float tested as a Bool") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, walk, WhenOn("speed"));
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, idle}));
   }
   SECTION("A state that cannot be reached is only a warning") {
      fixture.SetEntry(idle);
      CHECK(fixture.Compile(diagnostics).has_value());
      CHECK(std::ranges::any_of(diagnostics, [&](const pk::Diagnostic& diagnostic) {
         return diagnostic.severity == pk::DiagnosticSeverity::Warning && diagnostic.path == std::vector{fixture.machine, walk};
      }));
   }
}


TEST_CASE("A state machine cross-fades between states when a transition's conditions hold", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("strafing");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("strafing", 1.0f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> pose(1);

   // Out of a transition, only the current state plays.
   instance.Update(clips.For(instance), 0.5f);
   CHECK(instance.GetEvents().empty());
   CHECK(InspectMachine(instance).currentState == 0u);
   CHECK_FALSE(InspectMachine(instance).nextState.has_value());

   // The condition holds: the transition starts and plays this update's time. The walk is a
   // second into its two, at x = 2, the strafe at x = 10, half way through a 1 s cross-fade.
   instance.SetInput("strafing", true);
   instance.Update(clips.For(instance), 0.5f);
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateEntered, .stateMachine = 0, .state = 1, .timeInState = 0.5f});
   CHECK(InspectMachine(instance).nextState == 1u);
   CHECK_THAT(InspectMachine(instance).transitionProgress, WithinAbs(0.5f, s_Tolerance));
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(6.0f, s_Tolerance));

   // The weights tools see are the transition's.
   const std::vector<pk::AnimationNodeState> nodes = instance.InspectNodes();
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   CHECK_THAT(nodes[machine.states[0].node].weight, WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(nodes[machine.states[1].node].weight, WithinAbs(0.5f, s_Tolerance));

   // The transition ends, and the walk is left.
   instance.Update(clips.For(instance), 0.5f);
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateExited, .stateMachine = 0, .state = 0});
   CHECK(InspectMachine(instance).currentState == 1u);
   CHECK_FALSE(InspectMachine(instance).nextState.has_value());
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(10.0f, s_Tolerance));
}


TEST_CASE("A transition that ends partway through an update loses none of its time", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   fixture.SetEntry(strafe);
   fixture.AddTransition(strafe, walk, WhenOn("go", 0.5f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.7f);
   // Entered and exited in one update, and the walk has played all 0.7 s of its two.
   REQUIRE(instance.GetEvents().size() == 2);
   CHECK(instance.GetEvents()[0].kind == pk::AnimationGraphEventKind::StateEntered);
   CHECK(instance.GetEvents()[1].kind == pk::AnimationGraphEventKind::StateExited);
   CHECK(InspectMachine(instance).currentState == 1u);
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   CHECK_THAT(*instance.InspectNodes()[machine.states[1].node].time, WithinAbs(0.35f, s_Tolerance));
}


TEST_CASE("A transition of no duration cuts to its state at once", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("go", 0.0f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> pose(1);

   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.0f);
   CHECK(InspectMachine(instance).currentState == 1u);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(10.0f, s_Tolerance));
}


TEST_CASE("An At End transition starts when its state nears its end", "[animation][graph][states]") {
   StateMachineFixture fixture;
   // The walk, playing once, lasts 2 s; the transition takes 0.5 s, so it must start by 1.5 s.
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId, false);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, {.Duration = 0.5f, .IsAtEnd = true});
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   // From 0 s: 1.25 s further would leave 0.75 s, more than the transition takes.
   instance.Update(clips.For(instance), 0.25f);
   CHECK_FALSE(InspectMachine(instance).nextState.has_value());
   instance.Update(clips.For(instance), 1.0f);
   CHECK_FALSE(InspectMachine(instance).nextState.has_value());
   // From 1.25 s, an update of 0.25 s leaves the walk 0.5 s from its end: the transition starts,
   // and plays that update.
   instance.Update(clips.For(instance), 0.25f);
   CHECK(InspectMachine(instance).nextState == 1u);
   CHECK_THAT(InspectMachine(instance).transitionProgress, WithinAbs(0.5f, s_Tolerance));
   // It ends just as the walk does.
   instance.Update(clips.For(instance), 0.25f);
   CHECK(InspectMachine(instance).currentState == 1u);
}


TEST_CASE("A synchronised transition starts its state where the state left is in its cycle", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   pk::AnimationTransition transition = WhenOn("go", 1.0f);
   const bool isSynchronised = GENERATE(true, false);
   transition.IsSynchronised = isSynchronised;
   fixture.AddTransition(walk, strafe, transition);
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   // Half way through the walk's cycle.
   instance.Update(clips.For(instance), 1.0f);
   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.0f);
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   // The transition has no weight yet, so the strafe has not moved: it is where it started.
   CHECK_THAT(*instance.InspectNodes()[machine.states[1].node].time, WithinAbs(isSynchronised ? 0.5f : 0.0f, s_Tolerance));
}


TEST_CASE("A trigger fires a transition in the update after it is set, and no other", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddTriggerInput("jump");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("jump", 0.0f));
   fixture.AddTransition(strafe, walk, WhenOn("jump", 0.0f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   CHECK(compiled.GetInputs()[0].type == pk::AnimationValueType::Trigger);
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   instance.SetInput("jump", true);
   instance.Update(clips.For(instance), 0.1f);
   CHECK(InspectMachine(instance).currentState == 1u);
   CHECK(instance.GetInputValues()[0] == 0.0f);
   // Had it stayed on, it would have fired the way back too.
   instance.Update(clips.For(instance), 0.1f);
   CHECK(InspectMachine(instance).currentState == 1u);
}


TEST_CASE("A trigger can only be tested by transitions", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddTriggerInput("jump");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, {.ConditionGroups = {{.Conditions = {{.Input = "jump", .Test = pk::TransitionTest::IsFalse}}}}});
   std::vector<pk::Diagnostic> diagnostics;
   CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   CHECK(HasError(diagnostics, {fixture.machine, walk}));
}


TEST_CASE("Transitions are tried in priority order, and only one starts", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId first = fixture.AddClipState("First", s_StrafeId);
   const pk::NodeId second = fixture.AddClipState("Second", s_StrafeId);
   fixture.SetEntry(idle);
   pk::AnimationTransition later = WhenOn("go");
   later.Priority = 2;
   fixture.AddTransition(idle, first, later);
   pk::AnimationTransition sooner = WhenOn("go");
   sooner.Priority = 1;
   fixture.AddTransition(idle, second, sooner);
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.0f);
   CHECK(InspectMachine(instance).nextState == 2u);
}


TEST_CASE("A state machine nested in a state's graph runs inside it", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId outer = pk::CreateNode(fixture.States(), fixture.registry, pk::StateNodeType);
   fixture.SetEntry(outer);
   pk::Graph& pose = *fixture.States().FindNode(outer)->FindChild("pose");
   const pk::NodeId inner = pk::CreateNode(pose, fixture.registry, pk::StateMachineNodeType);
   const auto output = std::ranges::find(pose.GetNodes(), pk::InterfaceOutputNodeType, &pk::Node::type);
   REQUIRE(pk::CreateLink(pose, fixture.registry, {inner, "pose"}, {output->id, "pose"}));
   pk::Graph& innerStates = *pose.FindNode(inner)->FindChild("states");
   const pk::NodeId innerEntry = pk::CreateNode(innerStates, fixture.registry, pk::EntryNodeType);
   const pk::NodeId walk = pk::CreateNode(innerStates, fixture.registry, pk::ClipStateNodeType);
   std::any_cast<pk::ClipStateNode&>(innerStates.FindNode(walk)->properties) = {.Name = "Walk", .Clip = s_WalkId};
   const pk::NodeId strafe = pk::CreateNode(innerStates, fixture.registry, pk::ClipStateNodeType);
   std::any_cast<pk::ClipStateNode&>(innerStates.FindNode(strafe)->properties) = {.Name = "Strafe", .Clip = s_StrafeId};
   REQUIRE(pk::CreateLink(innerStates, fixture.registry, {innerEntry, "start"}, {walk, "in"}));
   REQUIRE(pk::CreateLink(innerStates, fixture.registry, {walk, "out"}, {strafe, "in"}));
   std::any_cast<pk::AnimationTransition&>(innerStates.FindLink({walk, "out"}, {strafe, "in"})->properties) = WhenOn("go", 0.0f);

   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   REQUIRE(compiled.GetStateMachines().size() == 2);
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> result(1);

   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.0f);
   instance.EvaluatePose(clips.For(instance), skeleton, result);
   CHECK_THAT(rtm::vector_get_x(result[0].translation), WithinAbs(10.0f, s_Tolerance));
   // The inner Clip State is named by the path through both machines.
   const pk::AnimationStateMachine& innerMachine = compiled.GetStateMachines()[compiled.GetNodes()[compiled.GetStateMachines()[1].states[0].node].stateMachine];
   CHECK(innerMachine.states[1].source == std::vector{fixture.machine, outer, inner, strafe});
}


TEST_CASE("An instance of a recompiled graph carries over its state machines' states", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("go", 1.0f));
   const pk::CompiledAnimationGraph before = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance previous(before);
   previous.SetInput("go", true);
   previous.Update(clips.For(previous), 0.25f);

   // Edited and compiled again: a new compiled graph, which the old instance knows nothing of.
   const pk::NodeId added = fixture.AddClipState("Added", s_WalkId);
   fixture.AddTransition(added, walk, WhenOn("go"));
   const pk::CompiledAnimationGraph after = fixture.CompileOrFail();
   pk::AnimationGraphInstance instance(after);
   instance.CarryOver(previous);

   // The transition is taken as finished, in the state it was going to.
   const pk::AnimationNodeState machine = InspectMachine(instance);
   CHECK(after.GetStateMachines()[0].states[*machine.currentState].name == "Strafe");
   CHECK_FALSE(machine.nextState.has_value());
   CHECK(instance.GetInputValues()[0] == 1.0f);
   // The walk keeps its time.
   const pk::AnimationStateMachine& states = after.GetStateMachines()[0];
   CHECK_THAT(*instance.InspectNodes()[states.states[0].node].time, WithinAbs(0.125f, s_Tolerance));
}


TEST_CASE("A compiled state machine survives being written and read", "[animation][graph][states][asset]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   fixture.AddTriggerInput("jump");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, {.Duration = 0.3f, .IsSynchronised = true, .ConditionGroups = {{.Conditions = {{.Input = "go"}, {.Input = "jump"}}}, {.Conditions = {{.Input = "go", .Test = pk::TransitionTest::IsFalse}}}}});
   fixture.AddTransition(strafe, walk, {.IsAtEnd = true});

   const pk::AnimationGraphAsset asset{.name = "Machine", .graph = fixture.CompileOrFail()};
   const pk::AssetId id{.High = 9, .Low = 9};
   const pk::AnimationGraphAsset read = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(id, asset), id);
   CHECK(read.graph == asset.graph);
}


TEST_CASE("A state machine's transitions and their conditions are saved in the graph file", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddFloatInput("speed");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, {.Duration = 0.4f, .Priority = 3, .ConditionGroups = {{.Conditions = {{.Input = "speed", .Test = pk::TransitionTest::Less, .Value = 0.5f}}}, {.Conditions = {{.Input = "speed", .Test = pk::TransitionTest::Greater, .Value = 2.0f}}}}});

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph read = pk::DeserializeGraph(pk::SerializeGraph(fixture.graph, fixture.registry), fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   const pk::Graph& states = *read.FindNode(fixture.machine)->FindChild("states");
   const pk::Link* link = states.FindLink({walk, "out"}, {strafe, "in"});
   REQUIRE(link != nullptr);
   const auto& transition = std::any_cast<const pk::AnimationTransition&>(link->properties);
   CHECK(transition.Duration == 0.4f);
   CHECK(transition.Priority == 3);
   REQUIRE(transition.ConditionGroups.size() == 2);
   REQUIRE(transition.ConditionGroups[0].Conditions.size() == 1);
   CHECK(transition.ConditionGroups[0].Conditions[0].Input == "speed");
   CHECK(transition.ConditionGroups[0].Conditions[0].Test == pk::TransitionTest::Less);
   CHECK(transition.ConditionGroups[0].Conditions[0].Value == 0.5f);
   REQUIRE(transition.ConditionGroups[1].Conditions.size() == 1);
   CHECK(transition.ConditionGroups[1].Conditions[0].Test == pk::TransitionTest::Greater);
   CHECK(std::any_cast<const pk::ClipStateNode&>(states.FindNode(strafe)->properties).Name == "Strafe");
}


TEST_CASE("A transition fires when any of its condition groups holds", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("grounded");
   fixture.AddTriggerInput("jump");
   fixture.AddFloatInput("fall");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   // (grounded and jump) or fall > 1
   fixture.AddTransition(walk, strafe, WhenAny({
                                          {.Conditions = {{.Input = "grounded"}, {.Input = "jump"}}},
                                          {.Conditions = {{.Input = "fall", .Test = pk::TransitionTest::Greater, .Value = 1.0f}}},
                                       }));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;

   SECTION("Part of a group is not enough") {
      pk::AnimationGraphInstance instance(compiled);
      instance.SetInput("jump", true);
      instance.Update(clips.For(instance), 0.0f);
      CHECK(InspectMachine(instance).currentState == 0u);
      instance.SetInput("grounded", true);
      instance.SetInput("fall", 0.5f);
      instance.Update(clips.For(instance), 0.0f);
      CHECK(InspectMachine(instance).currentState == 0u);
   }
   SECTION("The whole of the first group") {
      pk::AnimationGraphInstance instance(compiled);
      instance.SetInput("grounded", true);
      instance.SetInput("jump", true);
      instance.Update(clips.For(instance), 0.0f);
      CHECK(InspectMachine(instance).currentState == 1u);
   }
   SECTION("The second group alone") {
      pk::AnimationGraphInstance instance(compiled);
      instance.SetInput("fall", 2.0f);
      instance.Update(clips.For(instance), 0.0f);
      CHECK(InspectMachine(instance).currentState == 1u);
   }
}


TEST_CASE("Version 2 graph files, whose transitions had one list of conditions, are migrated", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("go"));
   fixture.AddTransition(strafe, walk, {.IsAtEnd = true});
   const std::string current = pk::SerializeGraph(fixture.graph, fixture.registry);

   // As version 2 wrote it: each transition's one group as a plain list of conditions, and none
   // as an empty list.
   pk::Json old = pk::Json::parse(current);
   old["version"] = 2;
   for (pk::Json& node : old["nodes"]) {
      if (!node.contains("children")) {
         continue;
      }
      for (pk::Json& link : node["children"]["states"]["links"]) {
         pk::Json& properties = link["properties"];
         const pk::Json groups = properties["conditionGroups"];
         properties.erase("conditionGroups");
         properties["conditions"] = groups.empty() ? pk::Json::array() : groups[0]["conditions"];
      }
   }
   REQUIRE(old.dump().find("conditionGroups") == std::string::npos);

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(old.dump(), fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == current);
}


TEST_CASE("The Entry node's links choose the state a machine starts in", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddFloatInput("side");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   fixture.AddEntryChoice(strafe, {.ConditionGroups = {{.Conditions = {{.Input = "side", .Test = pk::TransitionTest::Greater, .Value = 0.5f}}}}});
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();

   // The default, and the one choice after the states' transitions (there are none).
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   CHECK(machine.entry == 0);
   CHECK(machine.firstEntryTransition == 0);
   REQUIRE(machine.entryTransitionCount == 1);
   CHECK(machine.transitions[0].target == 1);
   CHECK(machine.transitions[0].groupCount == 1);

   // A new instance chooses from the inputs' defaults: side is 0.
   pk::AnimationGraphInstance instance(compiled);
   CHECK(InspectMachine(instance).currentState == 0u);
}


TEST_CASE("A nested machine chooses its entry as its state is entered", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   fixture.AddBoolInput("left");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const StateMachineFixture::Nested moving = fixture.AddNestedMachine("Moving");
   fixture.SetEntry(idle);
   fixture.AddTransition(idle, moving.state, WhenOn("go", 0.0f));
   const pk::NodeId walk = fixture.AddClipState(*moving.states, "Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState(*moving.states, "Strafe", s_StrafeId);
   REQUIRE(pk::CreateLink(*moving.states, fixture.registry, {moving.entry, "start"}, {walk, "in"}));
   fixture.AddLink(*moving.states, {moving.entry, "start"}, {strafe, "in"}, WhenOn("left"));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   std::vector<rtm::vqvf> pose(1);

   // Inputs set after the instance is made, so its machines started in their defaults, but
   // before Moving is entered, which starts its machine again.
   const bool isLeft = GENERATE(true, false);
   pk::AnimationGraphInstance instance(compiled);
   instance.SetInput("left", isLeft);
   instance.SetInput("go", true);
   instance.Update(clips.For(instance), 0.0f);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   // The strafe holds x = 10; the walk starts at x = 0.
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(isLeft ? 10.0f : 0.0f, s_Tolerance));
}


TEST_CASE("A state machine reports Entry and Exit links it cannot compile", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId exit = pk::CreateNode(fixture.States(), fixture.registry, pk::ExitNodeType);
   std::vector<pk::Diagnostic> diagnostics;

   SECTION("Two links without conditions") {
      fixture.SetEntry(idle);
      fixture.SetEntry(walk);
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, fixture.entry}));
   }
   SECTION("No link without conditions") {
      fixture.AddEntryChoice(idle, WhenOn("go"));
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, fixture.entry}));
   }
   SECTION("The Entry linked to an Exit") {
      fixture.SetEntry(idle);
      fixture.AddLink(fixture.States(), {fixture.entry, "start"}, {exit, "in"}, WhenOn("go"));
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, fixture.entry}));
   }
   SECTION("A transition to an Exit that waits for nothing") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, exit, {});
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, idle}));
   }
   SECTION("An Exit nothing leads to is only a warning") {
      fixture.SetEntry(idle);
      fixture.AddTransition(idle, walk, WhenOn("go"));
      CHECK(fixture.Compile(diagnostics).has_value());
      CHECK(std::ranges::any_of(diagnostics, [&](const pk::Diagnostic& diagnostic) {
         return diagnostic.severity == pk::DiagnosticSeverity::Warning && diagnostic.path == std::vector{fixture.machine, exit};
      }));
   }
}


TEST_CASE("A nested machine's Exit lets the machine above leave At End", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("stand");
   fixture.AddBoolInput("sit");
   // Sitting holds a machine that loops the strafe (1 s) until stand is on, then plays the walk
   // (2 s) once, as a stand up, and exits at its end.
   const StateMachineFixture::Nested sitting = fixture.AddNestedMachine("Sitting");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   fixture.SetEntry(sitting.state);
   fixture.AddTransition(sitting.state, idle, {.Duration = 0.0f, .IsAtEnd = true});
   fixture.AddTransition(idle, sitting.state, WhenOn("sit", 0.0f));
   const pk::NodeId sit = fixture.AddClipState(*sitting.states, "Sit", s_StrafeId);
   const pk::NodeId standUp = fixture.AddClipState(*sitting.states, "Stand Up", s_WalkId, false);
   const pk::NodeId exit = pk::CreateNode(*sitting.states, fixture.registry, pk::ExitNodeType);
   REQUIRE(pk::CreateLink(*sitting.states, fixture.registry, {sitting.entry, "start"}, {sit, "in"}));
   fixture.AddLink(*sitting.states, {sit, "out"}, {standUp, "in"}, WhenOn("stand", 0.0f));
   fixture.AddLink(*sitting.states, {standUp, "out"}, {exit, "in"}, {.Duration = 0.0f, .IsAtEnd = true});

   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const pk::AnimationGraphNode& root = compiled.GetNodes()[compiled.GetRoot()];
   const pk::AnimationStateMachine& outer = compiled.GetStateMachines()[root.stateMachine];
   const uint32_t innerNode = outer.states[0].node;
   const pk::AnimationStateMachine& inner = compiled.GetStateMachines()[compiled.GetNodes()[innerNode].stateMachine];
   CHECK(inner.HasExit());
   CHECK_FALSE(outer.HasExit());
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);
   const auto innerState = [&] {
      return instance.InspectNodes()[innerNode];
   };

   // The looping sit passes its end every second, but the machine above waits for the Exit.
   for (int i = 0; i < 5; ++i) {
      instance.Update(clips.For(instance), 0.5f);
   }
   CHECK(InspectMachine(instance).currentState == 0u);

   // Standing: the stand up plays, and has 2 s to go.
   instance.SetInput("stand", true);
   instance.Update(clips.For(instance), 0.0f);
   CHECK(innerState().currentState == 1u);
   instance.Update(clips.For(instance), 1.0f);
   CHECK_FALSE(innerState().isFinished);
   // It reaches its end in this update, and its transition to the Exit fires.
   instance.Update(clips.For(instance), 1.0f);
   CHECK(innerState().isFinished);
   CHECK(innerState().currentState == 1u);
   CHECK(InspectMachine(instance).currentState == 0u);
   // The machine above sees the finish in the next update, and leaves At End. The finished
   // machine makes no more transitions meanwhile.
   instance.Update(clips.For(instance), 0.1f);
   CHECK(InspectMachine(instance).currentState == 1u);

   // Entering Sitting again starts its machine over, at its entry and no longer finished.
   instance.SetInput("stand", false);
   instance.SetInput("sit", true);
   instance.Update(clips.For(instance), 0.0f);
   CHECK(InspectMachine(instance).currentState == 0u);
   CHECK(innerState().currentState == 0u);
   CHECK_FALSE(innerState().isFinished);
}


TEST_CASE("A compiled state machine's Entry choices and Exits survive being written and read", "[animation][graph][states][asset]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId exit = pk::CreateNode(fixture.States(), fixture.registry, pk::ExitNodeType);
   fixture.SetEntry(walk);
   fixture.AddEntryChoice(strafe, WhenOn("go"));
   fixture.AddTransition(walk, strafe, WhenOn("go"));
   fixture.AddTransition(strafe, exit, {.IsAtEnd = true});

   const pk::AnimationGraphAsset asset{.name = "Machine", .graph = fixture.CompileOrFail()};
   const pk::AnimationStateMachine& machine = asset.graph.GetStateMachines()[0];
   CHECK(machine.firstEntryTransition == 2);
   CHECK(machine.entryTransitionCount == 1);
   CHECK(machine.transitions[1].target == pk::ExitStateTarget);
   const pk::AssetId id{.High = 9, .Low = 9};
   const pk::AnimationGraphAsset read = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(id, asset), id);
   CHECK(read.graph == asset.graph);
}


TEST_CASE("An Interruptible transition is interrupted, fading from the pose it showed, held", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("strafing");
   fixture.AddBoolInput("jumping");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId jump = fixture.AddClipState("Jump", s_WalkId);
   fixture.SetEntry(walk);
   pk::AnimationTransition toStrafe = WhenOn("strafing", 1.0f);
   const bool isInterruptible = GENERATE(true, false);
   toStrafe.IsInterruptible = isInterruptible;
   fixture.AddTransition(walk, strafe, toStrafe);
   fixture.AddTransition(strafe, jump, WhenOn("jumping", 1.0f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   CHECK(compiled.GetStateMachines()[0].transitions[0].isInterruptible == isInterruptible);
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> pose(1);

   // Halfway from the walk, at x = 2, to the strafe, at x = 10.
   instance.Update(clips.For(instance), 0.5f);
   instance.SetInput("strafing", true);
   instance.Update(clips.For(instance), 0.5f);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(6.0f, s_Tolerance));
   const rtm::vqvf heldMotion = instance.GetRootMotion();

   instance.SetInput("jumping", true);
   instance.Update(clips.For(instance), 0.5f);
   if (!isInterruptible) {
      // The transition runs to its end, and the jump waits for the next update.
      REQUIRE(instance.GetEvents().size() == 1);
      CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateExited, .stateMachine = 0, .state = 0});
      CHECK(InspectMachine(instance).currentState == 1u);
      CHECK_FALSE(InspectMachine(instance).nextState.has_value());
      return;
   }

   // The walk is left at once, and the strafe, now the state being left, is not played: the
   // jump fades in over the pose held at x = 6. The jump has played 0.5 s, to x = 1.
   REQUIRE(instance.GetEvents().size() == 2);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateExited, .stateMachine = 0, .state = 0});
   CHECK(instance.GetEvents()[1] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateEntered, .stateMachine = 0, .state = 2, .timeInState = 0.5f});
   const pk::AnimationNodeState machineState = InspectMachine(instance);
   CHECK(machineState.currentState == 1u);
   CHECK(machineState.nextState == 2u);
   CHECK(machineState.isFromHeldPose);
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   CHECK(instance.InspectNodes()[machine.states[1].node].weight == 0.0f);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(3.5f, s_Tolerance));
   // The held pose goes on moving as the machine moved before the interruption, blended with the
   // jump's 0.5 m forwards.
   const rtm::vqvf expected = pk::BlendRootMotion(heldMotion, Translation(0.0f, 0.0f, 0.5f), 0.5f);
   CHECK(rtm::vector_all_near_equal3(instance.GetRootMotion().translation, expected.translation, s_Tolerance));

   // The new transition ends, leaving the strafe.
   instance.Update(clips.For(instance), 0.5f);
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.kind = pk::AnimationGraphEventKind::StateExited, .stateMachine = 0, .state = 1});
   CHECK(InspectMachine(instance).currentState == 2u);
   CHECK_FALSE(InspectMachine(instance).isFromHeldPose);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(2.0f, s_Tolerance));
}


TEST_CASE("An interruption may lead back to the state the interrupted transition left", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("strafing");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   fixture.SetEntry(walk);
   pk::AnimationTransition toStrafe = WhenOn("strafing", 1.0f);
   toStrafe.IsInterruptible = true;
   fixture.AddTransition(walk, strafe, toStrafe);
   fixture.AddTransition(strafe, walk, {.Duration = 1.0f, .ConditionGroups = {{.Conditions = {{.Input = "strafing", .Test = pk::TransitionTest::IsFalse}}}}});
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> pose(1);

   instance.SetInput("strafing", true);
   instance.Update(clips.For(instance), 0.5f);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   // The walk at x = 1, half a cross-fade from the strafe's x = 10.
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(5.5f, s_Tolerance));

   // Changing its mind: the walk restarts, and fades in over the held pose.
   instance.SetInput("strafing", false);
   instance.Update(clips.For(instance), 0.25f);
   CHECK(InspectMachine(instance).nextState == 0u);
   instance.EvaluatePose(clips.For(instance), skeleton, pose);
   // The walk 0.25 s in, at x = 0.5, a quarter of the way in over the held x = 5.5.
   CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(0.75f * 5.5f + 0.25f * 0.5f, s_Tolerance));
}


TEST_CASE("A machine never evaluated fades from the state an interruption cut short", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("strafing");
   fixture.AddBoolInput("jumping");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId jump = fixture.AddClipState("Jump", s_WalkId);
   fixture.SetEntry(walk);
   pk::AnimationTransition toStrafe = WhenOn("strafing", 1.0f);
   toStrafe.IsInterruptible = true;
   fixture.AddTransition(walk, strafe, toStrafe);
   fixture.AddTransition(strafe, jump, WhenOn("jumping", 1.0f));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   const Clips clips;
   pk::AnimationGraphInstance instance(compiled);

   instance.SetInput("strafing", true);
   instance.Update(clips.For(instance), 0.5f);
   instance.SetInput("jumping", true);
   instance.Update(clips.For(instance), 0.5f);
   CHECK(InspectMachine(instance).nextState == 2u);
   CHECK_FALSE(InspectMachine(instance).isFromHeldPose);
   // The strafe goes on playing, as the state being left.
   const pk::AnimationStateMachine& machine = compiled.GetStateMachines()[0];
   CHECK_THAT(instance.InspectNodes()[machine.states[1].node].weight, WithinAbs(0.5f, s_Tolerance));
}


TEST_CASE("Any State's transitions fire from whichever state the machine is in", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("hit");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId run = fixture.AddClipState("Run", s_WalkId);
   const pk::NodeId flinch = fixture.AddClipState("Flinch", s_StrafeId);
   const pk::NodeId anyState = pk::CreateNode(fixture.States(), fixture.registry, pk::AnyStateNodeType);
   fixture.SetEntry(idle);
   // Idle's own transition holds too, but Any State's are tried first.
   fixture.AddTransition(idle, run, WhenOn("hit", 0.0f));
   fixture.AddLink(fixture.States(), {anyState, "out"}, {flinch, "in"}, WhenOn("hit", 0.0f));

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   // Flinch has no link from a state, but Any State reaches it.
   CHECK(diagnostics.empty());
   const pk::AnimationStateMachine& machine = compiled->GetStateMachines()[0];
   CHECK(machine.firstAnyStateTransition == 1);
   REQUIRE(machine.anyStateTransitionCount == 1);
   CHECK(machine.transitions[machine.firstAnyStateTransition].target == 2);
   CHECK(machine.firstEntryTransition == 2);

   const Clips clips;
   pk::AnimationGraphInstance instance(*compiled);
   instance.SetInput("hit", true);
   instance.Update(clips.For(instance), 0.1f);
   CHECK(InspectMachine(instance).currentState == 2u);
   // Still hit, but the machine is already flinching: it is not restarted.
   instance.Update(clips.For(instance), 0.1f);
   CHECK(instance.GetEvents().empty());
   CHECK_THAT(*instance.InspectNodes()[machine.states[2].node].time, WithinAbs(0.2f, s_Tolerance));
}


TEST_CASE("An inertialized Any State transition on a trigger restarts the state the machine is in", "[animation][graph][states][inertialization]") {
   StateMachineFixture fixture;
   fixture.AddTriggerInput("step");
   fixture.AddBoolInput("hit");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId step = fixture.AddClipState("Step", s_StrafeId);
   const pk::NodeId anyState = pk::CreateNode(fixture.States(), fixture.registry, pk::AnyStateNodeType);
   fixture.SetEntry(idle);
   pk::AnimationTransition onStep = WhenOn("step", 0.1f);
   onStep.Blend = pk::TransitionBlend::Inertialize;
   fixture.AddLink(fixture.States(), {anyState, "out"}, {step, "in"}, onStep);
   // On a Bool, held, it would restart the state on every update, so it never does.
   pk::AnimationTransition onHit = WhenOn("hit", 0.1f);
   onHit.Blend = pk::TransitionBlend::Inertialize;
   fixture.AddLink(fixture.States(), {anyState, "out"}, {idle, "in"}, onHit);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   const pk::AnimationStateMachine& machine = compiled->GetStateMachines()[0];
   const Clips clips;
   pk::AnimationGraphInstance instance(*compiled);
   const auto stepTime = [&] {
      return *instance.InspectNodes()[machine.states[1].node].time;
   };

   instance.SetInput("step", true);
   instance.Update(clips.For(instance), 0.1f);
   REQUIRE(InspectMachine(instance).currentState == 1u);
   instance.Update(clips.For(instance), 0.2f);
   CHECK_THAT(stepTime(), WithinAbs(0.3f, s_Tolerance));

   // Fired again in the step, it starts the step again.
   instance.SetInput("step", true);
   instance.Update(clips.For(instance), 0.1f);
   CHECK(InspectMachine(instance).currentState == 1u);
   CHECK_THAT(stepTime(), WithinAbs(0.1f, s_Tolerance));
   const std::span<const pk::AnimationGraphEvent> events = instance.GetEvents();
   CHECK(std::ranges::count(events, pk::AnimationGraphEventKind::StateEntered, &pk::AnimationGraphEvent::kind) == 1);

   // A held Bool does not restart the state it leads to.
   instance.SetInput("hit", true);
   instance.Update(clips.For(instance), 0.1f);
   REQUIRE(InspectMachine(instance).currentState == 0u);
   instance.Update(clips.For(instance), 0.1f);
   CHECK(instance.GetEvents().empty());
}


TEST_CASE("A state machine reports Any State links it cannot compile", "[animation][graph][states]") {
   StateMachineFixture fixture;
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId anyState = pk::CreateNode(fixture.States(), fixture.registry, pk::AnyStateNodeType);
   fixture.SetEntry(idle);
   fixture.AddTransition(idle, walk, {.IsAtEnd = true});
   std::vector<pk::Diagnostic> diagnostics;

   SECTION("Unlinked, it is only unused") {
      CHECK(fixture.Compile(diagnostics).has_value());
      CHECK(std::ranges::any_of(diagnostics, [&](const pk::Diagnostic& diagnostic) {
         return diagnostic.severity == pk::DiagnosticSeverity::Warning && diagnostic.path == std::vector{fixture.machine, anyState};
      }));
   }
   SECTION("A transition with no conditions that is not At End") {
      fixture.AddLink(fixture.States(), {anyState, "out"}, {walk, "in"}, {});
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasError(diagnostics, {fixture.machine, anyState}));
   }
}


TEST_CASE("A compiled state machine's Any State and interruptible transitions survive being written and read", "[animation][graph][states][asset]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("go");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId anyState = pk::CreateNode(fixture.States(), fixture.registry, pk::AnyStateNodeType);
   fixture.SetEntry(walk);
   fixture.AddTransition(walk, strafe, WhenOn("go")).IsInterruptible = true;
   fixture.AddLink(fixture.States(), {anyState, "out"}, {walk, "in"}, WhenOn("go"));

   const pk::AnimationGraphAsset asset{.name = "Machine", .graph = fixture.CompileOrFail()};
   const pk::AnimationStateMachine& machine = asset.graph.GetStateMachines()[0];
   CHECK(machine.transitions[0].isInterruptible);
   CHECK(machine.anyStateTransitionCount == 1);
   const pk::AssetId id{.High = 9, .Low = 9};
   const pk::AnimationGraphAsset read = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(id, asset), id);
   CHECK(read.graph == asset.graph);
}


TEST_CASE("Renaming a graph input renames it wherever the graph names it", "[animation][graph][states]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("moving");
   fixture.AddBoolInput("armed");
   const pk::NodeId idle = fixture.AddClipState("Idle", s_WalkId);
   const pk::NodeId walk = fixture.AddClipState("Walk", s_StrafeId);
   fixture.SetEntry(idle);
   // In the second condition of the second group, beside another input.
   const pk::AnimationTransition& toWalk = fixture.AddTransition(idle, walk, WhenAny({{.Conditions = {{.Input = "armed"}}}, {.Conditions = {{.Input = "armed"}, {.Input = "moving"}}}}));
   // In a machine nested in a state, and in a graph input node.
   const StateMachineFixture::Nested nested = fixture.AddNestedMachine("Aim");
   const pk::NodeId low = fixture.AddClipState(*nested.states, "Low", s_WalkId);
   const pk::NodeId high = fixture.AddClipState(*nested.states, "High", s_StrafeId);
   REQUIRE(pk::CreateLink(*nested.states, fixture.registry, {nested.entry, "start"}, {low, "in"}));
   const pk::AnimationTransition& toHigh = fixture.AddLink(*nested.states, {low, "out"}, {high, "in"}, WhenOn("moving"));
   const pk::NodeId reader = pk::CreateNode(fixture.graph, fixture.registry, pk::GraphInputNodeType);
   const auto& read = std::any_cast<const pk::GraphInputNode&>(fixture.graph.FindNode(reader)->properties);
   std::any_cast<pk::GraphInputNode&>(fixture.graph.FindNode(reader)->properties).Input = "moving";

   pk::RenameInputReferences(fixture.graph, fixture.registry, "moving", "isMoving");
   fixture.graph.FindInput("moving")->name = "isMoving";

   CHECK(toWalk.ConditionGroups[0].Conditions[0].Input == "armed");
   CHECK(toWalk.ConditionGroups[1].Conditions[0].Input == "armed");
   CHECK(toWalk.ConditionGroups[1].Conditions[1].Input == "isMoving");
   CHECK(toHigh.ConditionGroups[0].Conditions[0].Input == "isMoving");
   CHECK(read.Input == "isMoving");
   fixture.CompileOrFail();
}


TEST_CASE("Transitions fade curves, from the held pose's too, and an inertialized one takes the new state's", "[animation][graph][states][curves]") {
   StateMachineFixture fixture;
   fixture.AddBoolInput("strafing");
   fixture.AddBoolInput("jumping");
   const pk::NodeId walk = fixture.AddClipState("Walk", s_WalkId);
   const pk::NodeId strafe = fixture.AddClipState("Strafe", s_StrafeId);
   const pk::NodeId jump = fixture.AddClipState("Jump", s_WalkId);
   fixture.SetEntry(walk);
   const bool isInertialized = GENERATE(false, true);
   pk::AnimationTransition toStrafe = WhenOn("strafing", 1.0f);
   toStrafe.IsInterruptible = !isInertialized;
   toStrafe.Blend = isInertialized ? pk::TransitionBlend::Inertialize : pk::TransitionBlend::CrossFade;
   fixture.AddTransition(walk, strafe, toStrafe);
   fixture.AddTransition(strafe, jump, WhenOn("jumping", 1.0f));
   // A masked layer over the machine, which leaves its curves alone, at the weight of the curve.
   pk::Graph& graph = fixture.graph;
   const auto output = std::ranges::find(graph.GetNodes(), pk::OutputPoseNodeType, &pk::Node::type)->id;
   REQUIRE(graph.RemoveLink({fixture.machine, "pose"}, {output, "pose"}));
   const pk::NodeId curve = pk::CreateNode(graph, fixture.registry, pk::CurveNodeType);
   std::any_cast<pk::CurveNode&>(graph.FindNode(curve)->properties).Name = "Plant";
   const pk::NodeId over = pk::CreateNode(graph, fixture.registry, pk::SampleClipNodeType);
   std::any_cast<pk::SampleClipNode&>(graph.FindNode(over)->properties).Clip = s_StrafeId;
   const pk::NodeId layer = pk::CreateNode(graph, fixture.registry, pk::LayeredBlendNodeType);
   std::any_cast<pk::LayeredBlendNode&>(graph.FindNode(layer)->properties).Mask = {.High = 9, .Low = 9};
   REQUIRE(pk::CreateLink(graph, fixture.registry, {fixture.machine, "pose"}, {layer, "base"}));
   REQUIRE(pk::CreateLink(graph, fixture.registry, {over, "pose"}, {layer, "layer"}));
   REQUIRE(pk::CreateLink(graph, fixture.registry, {curve, "value"}, {layer, "weight"}));
   REQUIRE(pk::CreateLink(graph, fixture.registry, {layer, "pose"}, {output, "pose"}));
   const pk::CompiledAnimationGraph compiled = fixture.CompileOrFail();
   Clips clips;
   clips.walk = pk::ReplaceCurves(clips.walk, {{.name = "Plant", .values = {1.0f}}});
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::AnimationGraphInstance instance(compiled);
   std::vector<rtm::vqvf> pose(1);
   const auto getPlant = [&] {
      const std::array mask = {1.0f};
      const std::array<std::span<const float>, 1> masks = {mask};
      instance.EvaluatePose(clips.For(instance), skeleton, pose, masks);
      const float plant = pk::FindCurveValue(instance.GetCurves(), "Plant").value_or(0.0f);
      // The first pass read the same value for the layer's weight, in the same update.
      CHECK_THAT(instance.InspectNodes()[compiled.GetRoot()].blendWeight.value(), WithinAbs(plant, s_Tolerance));
      return plant;
   };

   instance.Update(clips.For(instance), 0.5f);
   CHECK_THAT(getPlant(), WithinAbs(1.0f, s_Tolerance));
   instance.SetInput("strafing", true);
   instance.Update(clips.For(instance), 0.5f);
   if (isInertialized) {
      CHECK_THAT(getPlant(), WithinAbs(0.0f, s_Tolerance));
      return;
   }
   CHECK_THAT(getPlant(), WithinAbs(0.5f, s_Tolerance));

   // Interrupted, the held pose has the 0.5 it showed, and the jump, half in, has 1.
   instance.SetInput("jumping", true);
   instance.Update(clips.For(instance), 0.5f);
   CHECK_THAT(getPlant(), WithinAbs(0.75f, s_Tolerance));
}
