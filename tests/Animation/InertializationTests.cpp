#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Inertialization.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <any>
#include <cmath>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;
constexpr float s_Step = 1.0f / 60.0f;

const pk::AssetId s_WalkId{.High = 4, .Low = 1};
const pk::AssetId s_HoldId{.High = 4, .Low = 2};


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::vqvf
Turned(const float angle, const float x) {
   return rtm::vqv_set(rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), angle), rtm::vector_set(x, 0.0f, 0.0f), rtm::vector_set(1.0f));
}


float
GetYaw(const rtm::quatf& rotation) {
   const float y = rtm::quat_get_y(rotation);
   const float w = rtm::quat_get_w(rotation);
   return 2.0f * std::atan2(w < 0.0f ? -y : y, std::abs(w));
}


pk::Skeleton
MakeSkeleton() {
   return pk::Skeleton({"Root"}, {pk::NoParent}, {Translation(0.0f, 1.0f, 0.0f)});
}


// Two seconds, in three frames: the joint moves at 2 m/s along x, from 0 to 4, and the root track
// at 1 m/s along z.
pk::Clip
MakeWalkClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 3};
   return pk::Clip(2.0f, 3, std::move(joints), {}, {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(4.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)});
}


// One second, holding the joint still at x = 10, with the root track moving 1 m along x.
pk::Clip
MakeHoldClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 1};
   return pk::Clip(1.0f, 2, std::move(joints), {}, {rtm::vector_set(10.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)});
}


// A State Machine of two Clip States, Walk and Hold, the walk going to the hold while "go" is on.
struct Machine {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   pk::NodeId machine = pk::NodeId::Invalid;
   pk::NodeId walk = pk::NodeId::Invalid;
   pk::NodeId hold = pk::NodeId::Invalid;

   explicit Machine(const pk::AnimationTransition& toHold, const bool isHoldLooping = true) {
      pk::RegisterAnimationNodes(registry);
      graph.AddInput(pk::CreateGraphInput(registry, "go", "Bool"));
      const pk::NodeId output = pk::CreateNode(graph, registry, pk::OutputPoseNodeType);
      machine = pk::CreateNode(graph, registry, pk::StateMachineNodeType);
      REQUIRE(pk::CreateLink(graph, registry, {machine, "pose"}, {output, "pose"}));
      const pk::NodeId entry = pk::CreateNode(States(), registry, pk::EntryNodeType);
      walk = AddClipState("Walk", s_WalkId, true);
      hold = AddClipState("Hold", s_HoldId, isHoldLooping);
      REQUIRE(pk::CreateLink(States(), registry, {entry, "start"}, {walk, "in"}));
      AddTransition(walk, hold, toHold);
   }

   pk::Graph& States() {
      return *graph.FindNode(machine)->FindChild("states");
   }

   pk::NodeId AddClipState(const std::string& name, const pk::AssetId clip, const bool isLooping) {
      const pk::NodeId node = pk::CreateNode(States(), registry, pk::ClipStateNodeType);
      std::any_cast<pk::ClipStateNode&>(States().FindNode(node)->properties) = {.Name = name, .Clip = clip, .IsLooping = isLooping};
      return node;
   }

   void AddTransition(const pk::NodeId from, const pk::NodeId to, const pk::AnimationTransition& properties) {
      REQUIRE(pk::CreateLink(States(), registry, {from, "out"}, {to, "in"}));
      std::any_cast<pk::AnimationTransition&>(States().FindLink({from, "out"}, {to, "in"})->properties) = properties;
   }

   pk::CompiledAnimationGraph Compile() const {
      std::vector<pk::Diagnostic> diagnostics;
      std::optional<pk::CompiledAnimationGraph> compiled = pk::CompileAnimationGraph(graph, registry, diagnostics);
      for (const pk::Diagnostic& diagnostic : diagnostics) {
         UNSCOPED_INFO(pk::FormatDiagnostic(diagnostic, graph, registry));
      }
      REQUIRE(compiled.has_value());
      return std::move(*compiled);
   }
};


pk::AnimationTransition
WhenGo(const pk::TransitionBlend blend, const float duration) {
   return {.Duration = duration, .Blend = blend, .ConditionGroups = {{.Conditions = {{.Input = "go", .Test = pk::TransitionTest::IsTrue}}}}};
}


struct Clips {
   pk::Clip walk = MakeWalkClip();
   pk::Clip hold = MakeHoldClip();

   std::vector<const pk::Clip*> For(const pk::AnimationGraphInstance& instance) const {
      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : instance.GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : id == s_HoldId ? &hold
                                                                 : nullptr);
      }
      return clips;
   }
};


// Plays a graph a frame at a time, posing it every frame, as the animation system does.
struct Player {
   const pk::CompiledAnimationGraph& graph;
   pk::AnimationGraphInstance instance{graph};
   Clips clips;
   pk::Skeleton skeleton = MakeSkeleton();
   std::vector<rtm::vqvf> pose = std::vector<rtm::vqvf>(1);

   // The joint's x after a frame.
   float Step(const float deltaTime = s_Step, const bool isPosed = true) {
      instance.Update(clips.For(instance), deltaTime);
      if (isPosed) {
         instance.EvaluatePose(clips.For(instance), skeleton, pose);
      }
      return rtm::vector_get_x(pose[0].translation);
   }

   pk::AnimationNodeState Inspect() const {
      return instance.InspectNodes()[graph.GetRoot()];
   }
};

}


TEST_CASE("An inertialization offset starts at the source pose and ends at the target", "[animation][inertialization]") {
   const std::vector<rtm::vqvf> previous = {Turned(0.2f, 1.0f)};
   const std::vector<rtm::vqvf> source = {Turned(0.3f, 1.5f)};
   const std::vector<rtm::vqvf> target = {Turned(-0.4f, 3.0f)};
   std::vector<pk::InertializationOffset> offsets(1);
   pk::MeasureInertialization(source, previous, 0.1f, target, offsets);
   CHECK_THAT(rtm::vector_get_x(offsets[0].translation), WithinAbs(-1.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(offsets[0].translationVelocity), WithinAbs(5.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(offsets[0].rotation), WithinAbs(0.7f, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(offsets[0].angularVelocity), WithinAbs(1.0f, 1e-3f));

   SECTION("At the switch, the target with the offset is the source") {
      std::vector<rtm::vqvf> pose = target;
      pk::ApplyInertialization(offsets, 0.0f, 0.5f, pose);
      CHECK_THAT(rtm::vector_get_x(pose[0].translation), WithinAbs(1.5f, s_Tolerance));
      CHECK_THAT(GetYaw(pose[0].rotation), WithinAbs(0.3f, 1e-5f));
   }
   SECTION("From the duration on, the target is unchanged") {
      for (const float time : {0.5f, 0.75f}) {
         std::vector<rtm::vqvf> pose = target;
         pk::ApplyInertialization(offsets, time, 0.5f, pose);
         CHECK(rtm::vector_get_x(pose[0].translation) == 3.0f);
         CHECK(rtm::quat_near_equal(pose[0].rotation, target[0].rotation, 0.0f));
      }
   }
   SECTION("The offset leaves the source at the source's velocity") {
      // Over a short time the fade has hardly begun: the joint moves on at 5 m/s and 1 rad/s.
      const float time = 1e-3f;
      std::vector<rtm::vqvf> pose = target;
      pk::ApplyInertialization(offsets, time, 0.5f, pose);
      CHECK_THAT((rtm::vector_get_x(pose[0].translation) - 1.5f) / time, WithinAbs(5.0f, 0.01f));
      CHECK_THAT((GetYaw(pose[0].rotation) - 0.3f) / time, WithinAbs(1.0f, 0.01f));
   }
   SECTION("Without a step there is no velocity") {
      pk::MeasureInertialization(source, previous, 0.0f, target, offsets);
      CHECK(rtm::vector_get_x(offsets[0].translationVelocity) == 0.0f);
      CHECK(rtm::vector_get_y(offsets[0].angularVelocity) == 0.0f);
   }
}


TEST_CASE("An inertialization offset decays smoothly to nothing over its duration", "[animation][inertialization]") {
   CHECK(pk::GetInertializationFade(0.0f, 0.3f) == 1.0f);
   CHECK(pk::GetInertializationFade(0.3f, 0.3f) == 0.0f);
   CHECK(pk::GetInertializationFade(1.0f, 0.3f) == 0.0f);
   CHECK(pk::GetInertializationFade(0.0f, 0.0f) == 0.0f);
   CHECK_THAT(pk::GetInertializationFade(0.15f, 0.3f), WithinAbs(0.5f, s_Tolerance));
   // Flat at both ends: hardly any change over the first and last hundredth.
   CHECK(pk::GetInertializationFade(0.003f, 0.3f) > 0.9999f);
   CHECK(pk::GetInertializationFade(0.297f, 0.3f) < 1e-4f);
   float last = 1.0f;
   for (int i = 1; i <= 100; ++i) {
      const float fade = pk::GetInertializationFade(0.003f * static_cast<float>(i), 0.3f);
      CHECK(fade <= last);
      last = fade;
   }
}


TEST_CASE("An inertialization offset's velocity is limited by the offset", "[animation][inertialization]") {
   // The joint is 1 m from the target, moving at speed along x, over a 1 s decay: the x it reaches
   // furthest from the target (the largest), or closest past it (the smallest).
   const auto sweep = [](const float source, const float speed) {
      const std::vector<rtm::vqvf> target = {Translation(0.0f, 0.0f, 0.0f)};
      const std::vector<rtm::vqvf> sourcePose = {Translation(source, 0.0f, 0.0f)};
      const std::vector<rtm::vqvf> previous = {Translation(source - 0.01f * speed, 0.0f, 0.0f)};
      std::vector<pk::InertializationOffset> offsets(1);
      pk::MeasureInertialization(sourcePose, previous, 0.01f, target, offsets);
      float largest = -100.0f;
      float smallest = 100.0f;
      for (int i = 0; i <= 1000; ++i) {
         std::vector<rtm::vqvf> pose = target;
         pk::ApplyInertialization(offsets, 0.001f * static_cast<float>(i), 1.0f, pose);
         const float x = rtm::vector_get_x(pose[0].translation);
         largest = std::max(largest, x);
         smallest = std::min(smallest, x);
      }
      return std::pair(largest, smallest);
   };

   SECTION("Moving away from the target fast, it swings out by about an eighth of its offset") {
      const auto [largest, smallest] = sweep(1.0f, 30.0f);
      CHECK(largest > 1.12f);
      CHECK(largest < 1.14f);
   }
   SECTION("Moving towards the target fast, it passes it by about 7% of its offset") {
      const auto [largest, smallest] = sweep(1.0f, -30.0f);
      CHECK(largest == 1.0f);
      CHECK(smallest < -0.06f);
      CHECK(smallest > -0.08f);
   }
   SECTION("Slower than the limit, the velocity is carried in full") {
      const auto [largest, smallest] = sweep(1.0f, 0.5f);
      // (1 + 0.5 u) w(u) peaks at about 1.046.
      CHECK(largest > 1.03f);
      CHECK(largest < 1.055f);
   }
   SECTION("At the target, it is not carried at all") {
      const auto [largest, smallest] = sweep(0.0f, 1.0f);
      CHECK(largest == 0.0f);
      CHECK(smallest == 0.0f);
   }
}


TEST_CASE("An inertialized transition switches at once and carries the pose's velocity on", "[animation][graph][states][inertialization]") {
   // A long decay for the size of the offset (9 m), so that its curve is easy to see.
   Machine machine(WhenGo(pk::TransitionBlend::Inertialize, 1.0f));
   const pk::CompiledAnimationGraph compiled = machine.Compile();
   CHECK(compiled.GetStateMachines()[0].transitions[0].blend == pk::TransitionBlend::Inertialize);
   Player player{compiled};

   // The walk moves the joint along x at 2 m/s.
   float last = 0.0f;
   float beforeLast = 0.0f;
   for (int i = 0; i < 30; ++i) {
      beforeLast = last;
      last = player.Step();
   }
   CHECK_THAT(last, WithinAbs(1.0f, 1e-4f));

   player.instance.SetInput("go", true);
   const float first = player.Step();
   const pk::AnimationNodeState state = player.Inspect();

   SECTION("The state entered is current at once, and the state left exited") {
      CHECK(state.currentState == 1u);
      CHECK_FALSE(state.nextState.has_value());
      CHECK(state.inertialization == 0u);
      CHECK_THAT(state.inertializationProgress, WithinAbs(s_Step, s_Tolerance));
      const std::span<const pk::AnimationGraphEvent> events = player.instance.GetEvents();
      REQUIRE(events.size() == 2);
      CHECK(events[0].kind == pk::AnimationGraphEventKind::StateEntered);
      CHECK(events[0].state == 1);
      CHECK(events[1].kind == pk::AnimationGraphEventKind::StateExited);
      CHECK(events[1].state == 0);
   }
   SECTION("Root motion is the state entered's alone") {
      // The hold's root track moves along x, the walk's along z.
      CHECK_THAT(rtm::vector_get_x(player.instance.GetRootMotion().translation), WithinAbs(s_Step, 1e-5f));
      CHECK_THAT(rtm::vector_get_z(player.instance.GetRootMotion().translation), WithinAbs(0.0f, 1e-6f));
   }
   SECTION("No pop on the first frame") {
      // The joint moves on as the walk was moving it, where a cross-fade over the same time
      // would have moved it 9 m / 60 = 0.15 m towards the hold in one frame.
      CHECK_THAT(first - last, WithinAbs(2.0f * s_Step, 0.005f));
   }
   SECTION("The velocity is continuous") {
      const float before = (last - beforeLast) / s_Step;
      const float after = (first - last) / s_Step;
      CHECK_THAT(before, WithinAbs(2.0f, 1e-3f));
      CHECK_THAT(after, WithinAbs(before, 0.3f));
      // And it changes only gradually: a cross-fade would jump to 11 m/s.
      const float second = player.Step();
      CHECK_THAT((second - first) / s_Step, WithinAbs(after, 1.5f));
   }
   SECTION("The offset is gone by the duration, leaving the hold exactly") {
      // Just short of a second at 60 frames a second, from the frame the transition started on.
      float x = first;
      for (int i = 1; i < 59; ++i) {
         x = player.Step();
      }
      CHECK(x < 10.0f);
      CHECK(player.Inspect().inertialization.has_value());
      x = player.Step();
      x = player.Step();
      CHECK(x == 10.0f);
      CHECK_FALSE(player.Inspect().inertialization.has_value());
      CHECK(player.Step() == 10.0f);
   }
}


TEST_CASE("An inertialized transition with no pose shown before it cuts", "[animation][graph][states][inertialization]") {
   Machine machine(WhenGo(pk::TransitionBlend::Inertialize, 0.3f));
   const pk::CompiledAnimationGraph compiled = machine.Compile();
   Player player{compiled};
   // Updated but never posed, as on a server: there is nothing to carry on from.
   player.Step(s_Step, false);
   player.instance.SetInput("go", true);
   CHECK(player.Step() == 10.0f);
   CHECK_FALSE(player.Inspect().inertialization.has_value());
}


TEST_CASE("A cross-fade is unchanged by inertialization", "[animation][graph][states][inertialization]") {
   pk::AnimationTransition transition = WhenGo(pk::TransitionBlend::CrossFade, 0.3f);
   CHECK(pk::AnimationTransition{}.Blend == pk::TransitionBlend::CrossFade);
   Machine machine(transition);
   const pk::CompiledAnimationGraph compiled = machine.Compile();
   CHECK(compiled.GetStateMachines()[0].transitions[0].blend == pk::TransitionBlend::CrossFade);
   Player player{compiled};
   for (int i = 0; i < 30; ++i) {
      player.Step();
   }
   player.instance.SetInput("go", true);
   // The walk at 1 + 2/60 blended with the hold at 10 by a sixtieth over 0.3 s.
   const float weight = s_Step / 0.3f;
   const float walk = 1.0f + (2.0f * s_Step);
   CHECK_THAT(player.Step(), WithinAbs(walk + ((10.0f - walk) * weight), 1e-4f));
   const pk::AnimationNodeState state = player.Inspect();
   CHECK(state.nextState == 1u);
   CHECK_FALSE(state.inertialization.has_value());
   REQUIRE(player.instance.GetEvents().size() == 1);
   CHECK(player.instance.GetEvents()[0].kind == pk::AnimationGraphEventKind::StateEntered);
}


TEST_CASE("An inertialized At End transition waits for the very end of its state", "[animation][graph][states][inertialization]") {
   const auto run = [](const pk::TransitionBlend blend) {
      // The hold, not looping, goes back to the walk At End.
      Machine machine(WhenGo(pk::TransitionBlend::Inertialize, 0.0f), false);
      machine.AddTransition(machine.hold, machine.walk, {.Duration = 0.25f, .Blend = blend, .IsAtEnd = true});
      const pk::CompiledAnimationGraph compiled = machine.Compile();
      Player player{compiled};
      player.instance.SetInput("go", true);
      // Steps of an eighth of a second, which add up exactly.
      player.Step(0.125f);
      player.instance.SetInput("go", false);
      float time = 0.125f;
      while (player.Inspect().currentState == 1u && !player.Inspect().nextState && time < 2.0f) {
         player.Step(0.125f);
         time += 0.125f;
      }
      return time;
   };
   // A cross-fade starts within 0.25 s (and the update) of the hold's one-second end, in the
   // update after 0.625 s; an inertialized transition in the update that reaches the end.
   CHECK(run(pk::TransitionBlend::CrossFade) == 0.75f);
   CHECK(run(pk::TransitionBlend::Inertialize) == 1.0f);
}


TEST_CASE("An inertialized At End transition splits the update its state ends in", "[animation][graph][states][inertialization]") {
   Machine machine(WhenGo(pk::TransitionBlend::Inertialize, 0.0f), false);
   machine.AddTransition(machine.hold, machine.walk, {.Duration = 0.25f, .Blend = pk::TransitionBlend::Inertialize, .IsAtEnd = true});
   const pk::CompiledAnimationGraph compiled = machine.Compile();
   Player player{compiled};
   player.instance.SetInput("go", true);
   player.Step(0.25f);
   player.instance.SetInput("go", false);
   player.Step(0.25f);
   player.Step(0.25f);
   REQUIRE(player.Inspect().currentState == 1u);
   // 0.75 s into the hold's second: an update of 0.4 s plays the hold's last 0.25 s, moving the
   // character 0.25 m along x, then the walk for 0.15 s, 0.15 m along z.
   player.Step(0.4f);
   CHECK(player.Inspect().currentState == 0u);
   CHECK_THAT(rtm::vector_get_x(player.instance.GetRootMotion().translation), WithinAbs(0.25f, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(player.instance.GetRootMotion().translation), WithinAbs(0.15f, 1e-4f));
   // The event says how long the walk has played, for gameplay that takes over from here.
   const auto entered = std::ranges::find(player.instance.GetEvents(), pk::AnimationGraphEventKind::StateEntered, &pk::AnimationGraphEvent::kind);
   REQUIRE(entered != player.instance.GetEvents().end());
   CHECK_THAT(entered->timeInState, WithinAbs(0.15f, 1e-4f));
}


TEST_CASE("A transition's blend is saved in graph files and compiled assets", "[animation][graph][states][inertialization]") {
   Machine machine(WhenGo(pk::TransitionBlend::Inertialize, 0.3f));

   std::vector<pk::Diagnostic> diagnostics;
   const std::string saved = pk::SerializeGraph(machine.graph, machine.registry);
   const pk::Graph read = pk::DeserializeGraph(saved, machine.registry, diagnostics);
   CHECK(diagnostics.empty());
   const pk::Link* link = read.FindNode(machine.machine)->FindChild("states")->FindLink({machine.walk, "out"}, {machine.hold, "in"});
   REQUIRE(link != nullptr);
   CHECK(std::any_cast<const pk::AnimationTransition&>(link->properties).Blend == pk::TransitionBlend::Inertialize);

   // Files saved before transitions had a blend load as cross-fades.
   pk::Json old = pk::Json::parse(saved);
   for (pk::Json& node : old["nodes"]) {
      if (node.contains("children")) {
         for (pk::Json& oldLink : node["children"]["states"]["links"]) {
            REQUIRE(oldLink["properties"].contains("blend"));
            oldLink["properties"].erase("blend");
         }
      }
   }
   const pk::Graph loaded = pk::DeserializeGraph(old.dump(), machine.registry, diagnostics);
   CHECK(diagnostics.empty());
   const pk::Link* oldLink = loaded.FindNode(machine.machine)->FindChild("states")->FindLink({machine.walk, "out"}, {machine.hold, "in"});
   CHECK(std::any_cast<const pk::AnimationTransition&>(oldLink->properties).Blend == pk::TransitionBlend::CrossFade);

   const pk::AnimationGraphAsset asset{.name = "Machine", .graph = machine.Compile()};
   const pk::AssetId id{.High = 9, .Low = 8};
   const pk::AnimationGraphAsset back = pk::DeserializeAsset<pk::AnimationGraphAsset>(pk::SerializeAsset(id, asset), id);
   CHECK(back.graph == asset.graph);
   CHECK(back.graph.GetStateMachines()[0].transitions[0].blend == pk::TransitionBlend::Inertialize);
}
