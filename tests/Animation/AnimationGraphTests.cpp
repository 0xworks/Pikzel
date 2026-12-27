#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Graph/Graph.h"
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
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;

const pk::AssetId s_WalkId{.High = 1, .Low = 1};
const pk::AssetId s_WaveId{.High = 1, .Low = 2};
const pk::AssetId s_StrafeId{.High = 1, .Low = 3};
const pk::AssetId s_BodyId{.High = 1, .Low = 4};
const pk::AssetId s_ArmsId{.High = 1, .Low = 5};
const pk::AssetId s_MaskId{.High = 2, .Low = 1};
const pk::AssetId s_OtherMaskId{.High = 2, .Low = 2};


// A blend of two poses by a weight, as compiled: a Blend Space 1D with samples at 0 and 1, whose
// X is the weight. Reads its X from value slot value and its Synchronise flag from sync.
pk::AnimationGraphNode
MakeBlendNode(const uint32_t value, const uint32_t sync, const uint32_t state = 0, const uint32_t blendSpace = 0) {
   return {.kind = pk::AnimationNodeKind::BlendSpace, .value = value, .sync = sync, .blendSpace = blendSpace, .state = state};
}


pk::AnimationBlendSpace
MakeTwoPoseBlendSpace(const uint32_t a, const uint32_t b) {
   return {.inputs = {a, b}, .positions = {0.0f, 1.0f}};
}


// The inputs of a compiled Blend Space: its samples' nodes.
std::span<const uint32_t>
GetBlendInputs(const pk::CompiledAnimationGraph& graph, const pk::AnimationGraphNode& node) {
   return graph.GetBlendSpaces()[node.blendSpace].inputs;
}


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// One joint, at rest at (0, 1, 0).
pk::Skeleton
MakeSkeleton() {
   return pk::Skeleton({"Root"}, {pk::NoParent}, {Translation(0.0f, 1.0f, 0.0f)});
}


// A clip of two seconds, in three frames, whose joint moves from x = 0 to x = 4 and whose root
// track moves from z = 0 to z = 2, with an event at 1 second.
pk::Clip
MakeClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 3};
   return pk::Clip(
      2.0f,
      3,
      std::move(joints),
      {},
      {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(4.0f, 1.0f, 0.0f)},
      {},
      {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)},
      {pk::ClipEvent{.name = "Step", .time = 1.0f}}
   );
}


// A clip of one second, in two frames, that holds its joint at x = 10 and whose root track
// moves sideways, from x = 0 to x = 1.
pk::Clip
MakeStrafeClip() {
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 1};
   return pk::Clip(1.0f, 2, std::move(joints), {}, {rtm::vector_set(10.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)});
}


float
GetX(const rtm::vqvf& transform) {
   return rtm::vector_get_x(transform.translation);
}


// Two joints: a root at rest at (0, 1, 0), and an arm below it at (1, 0, 0).
pk::Skeleton
MakeArmSkeleton() {
   return pk::Skeleton({"Root", "Arm"}, {pk::NoParent, 0}, {Translation(0.0f, 1.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)});
}


// A clip of MakeArmSkeleton of two seconds, in three frames, whose root moves from x = 0 to
// x = 4, and whose arm stays at x = 1. Its root track moves from z = 0 to z = 2.
pk::Clip
MakeBodyClip() {
   std::vector<pk::ClipJoint> joints(2);
   joints[0].translation = {.first = 0, .count = 3};
   joints[1].translation = {.first = 3, .count = 1};
   return pk::Clip(2.0f, 3, std::move(joints), {}, {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(4.0f, 1.0f, 0.0f), rtm::vector_set(1.0f, 0.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)});
}


// A clip of MakeArmSkeleton of one second, in two frames, holding the root at x = 10 and the
// arm at x = 20. Its root track moves sideways, from x = 0 to x = 1.
pk::Clip
MakeArmsClip() {
   std::vector<pk::ClipJoint> joints(2);
   joints[0].translation = {.first = 0, .count = 1};
   joints[1].translation = {.first = 1, .count = 1};
   return pk::Clip(1.0f, 2, std::move(joints), {}, {rtm::vector_set(10.0f, 1.0f, 0.0f), rtm::vector_set(20.0f, 0.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)});
}


struct AnimationGraphFixture {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   pk::NodeId output = pk::NodeId::Invalid;

   AnimationGraphFixture() {
      pk::RegisterAnimationNodes(registry);
      output = pk::CreateNode(graph, registry, pk::OutputPoseNodeType);
   }

   pk::NodeId AddPlayClip(const pk::AssetId clip, const float speed = 1.0f, const bool isLooping = true) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::PlayClipNodeType);
      auto& properties = std::any_cast<pk::PlayClipNode&>(graph.FindNode(node)->properties);
      properties = {.Clip = clip, .Speed = speed, .IsLooping = isLooping};
      return node;
   }

   pk::NodeId AddSampleClip(const pk::AssetId clip, const float time) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::SampleClipNodeType);
      std::any_cast<pk::SampleClipNode&>(graph.FindNode(node)->properties) = {.Clip = clip, .Time = time};
      return node;
   }

   pk::NodeId AddInput(const std::string& name, const float defaultValue) {
      pk::GraphInput input = pk::CreateGraphInput(registry, name, "Float");
      input.defaultValue = defaultValue;
      graph.AddInput(std::move(input));
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
      std::any_cast<pk::GraphInputNode&>(graph.FindNode(node)->properties).Input = name;
      return node;
   }

   pk::NodeId AddBoolInput(const std::string& name, const bool defaultValue) {
      pk::GraphInput input = pk::CreateGraphInput(registry, name, "Bool");
      input.defaultValue = defaultValue;
      graph.AddInput(std::move(input));
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
      std::any_cast<pk::GraphInputNode&>(graph.FindNode(node)->properties).Input = name;
      return node;
   }

   // A blend of a and b by a weight: a Blend Space 1D with a at 0 and b at 1, whose X ("x") is
   // the weight.
   pk::NodeId AddBlend(const pk::NodeId a, const pk::NodeId b, const float weight, const bool isSynchronised = false) {
      return AddBlendSpace1D({{a, 0.0f}, {b, 1.0f}}, weight, isSynchronised);
   }

   pk::NodeId AddLayeredBlend(const pk::NodeId base, const pk::NodeId layer, const float weight, const pk::AssetId mask = {}) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::LayeredBlendNodeType);
      std::any_cast<pk::LayeredBlendNode&>(graph.FindNode(node)->properties) = {.Weight = weight, .Mask = mask};
      REQUIRE(pk::CreateLink(graph, registry, {base, "pose"}, {node, "base"}));
      REQUIRE(pk::CreateLink(graph, registry, {layer, "pose"}, {node, "layer"}));
      return node;
   }

   pk::NodeId AddTriggerInput(const std::string& name) {
      graph.AddInput(pk::CreateGraphInput(registry, name, pk::TriggerPinType));
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
      std::any_cast<pk::GraphInputNode&>(graph.FindNode(node)->properties).Input = name;
      return node;
   }

   // A One Shot of action over base, started by the trigger graph input node trigger, if one is
   // given.
   pk::NodeId AddOneShot(const pk::NodeId base, const pk::NodeId action, const pk::NodeId trigger, const pk::OneShotNode& properties = {}) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::OneShotNodeType);
      std::any_cast<pk::OneShotNode&>(graph.FindNode(node)->properties) = properties;
      REQUIRE(pk::CreateLink(graph, registry, {base, "pose"}, {node, "base"}));
      REQUIRE(pk::CreateLink(graph, registry, {action, "pose"}, {node, "action"}));
      if (trigger != pk::NodeId::Invalid) {
         REQUIRE(pk::CreateLink(graph, registry, {trigger, std::string(pk::GraphInputNodePin)}, {node, "trigger"}));
      }
      return node;
   }

   pk::NodeId AddAdditive(const pk::NodeId base, const pk::NodeId additive, const float weight, const pk::AssetId mask = {}) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::AdditiveNodeType);
      std::any_cast<pk::AdditiveNode&>(graph.FindNode(node)->properties) = {.Weight = weight, .Mask = mask};
      REQUIRE(pk::CreateLink(graph, registry, {base, "pose"}, {node, "base"}));
      REQUIRE(pk::CreateLink(graph, registry, {additive, "pose"}, {node, "additive"}));
      return node;
   }

   // A Blend Space 1D of the given samples, each a pose and its position, in that order.
   pk::NodeId AddBlendSpace1D(const std::vector<std::pair<pk::NodeId, float>>& samples, const float x, const bool isSynchronised = false) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::BlendSpace1DNodeType);
      auto& properties = std::any_cast<pk::BlendSpace1DNode&>(graph.FindNode(node)->properties);
      properties = {.X = x, .IsSynchronised = isSynchronised};
      properties.Samples.clear();
      for (std::size_t i = 0; i < samples.size(); ++i) {
         properties.Samples.push_back({.X = samples[i].second});
         REQUIRE(pk::CreateLink(graph, registry, {samples[i].first, "pose"}, {node, pk::MakeListPinName("samples", i)}));
      }
      return node;
   }

   pk::NodeId AddBlendSpace2D(const std::vector<std::pair<pk::NodeId, std::array<float, 2>>>& samples, const float x, const float y, const bool isSynchronised = false) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::BlendSpace2DNodeType);
      auto& properties = std::any_cast<pk::BlendSpace2DNode&>(graph.FindNode(node)->properties);
      properties = {.X = x, .Y = y, .IsSynchronised = isSynchronised};
      properties.Samples.clear();
      for (std::size_t i = 0; i < samples.size(); ++i) {
         properties.Samples.push_back({.X = samples[i].second[0], .Y = samples[i].second[1]});
         REQUIRE(pk::CreateLink(graph, registry, {samples[i].first, "pose"}, {node, pk::MakeListPinName("samples", i)}));
      }
      return node;
   }

   // Leaves a blend space's sample, by its index as authored, out of synchronisation.
   void UnsynchroniseSample(const pk::NodeId blendSpace, const std::size_t sample) {
      std::any& properties = graph.FindNode(blendSpace)->properties;
      if (auto* oneDimensional = std::any_cast<pk::BlendSpace1DNode>(&properties)) {
         oneDimensional->Samples[sample].IsSynchronised = false;
      } else {
         std::any_cast<pk::BlendSpace2DNode&>(properties).Samples[sample].IsSynchronised = false;
      }
   }

   void LinkToOutput(const pk::NodeId node) {
      REQUIRE(pk::CreateLink(graph, registry, {node, "pose"}, {output, "pose"}));
   }

   std::optional<pk::CompiledAnimationGraph> Compile(std::vector<pk::Diagnostic>& diagnostics) const {
      return pk::CompileAnimationGraph(graph, registry, diagnostics);
   }
};


bool
HasDiagnosticAt(const std::vector<pk::Diagnostic>& diagnostics, const pk::DiagnosticSeverity severity, const pk::NodeId node) {
   for (const pk::Diagnostic& diagnostic : diagnostics) {
      if (diagnostic.severity == severity && diagnostic.path == std::vector{node}) {
         return true;
      }
   }
   return false;
}

}


TEST_CASE("A Play Clip into the output compiles to one node reading a constant speed", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddPlayClip(s_WalkId, 1.5f, false));

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(diagnostics.empty());

   REQUIRE(compiled->GetNodes().size() == 1);
   const pk::AnimationGraphNode& node = compiled->GetNodes()[0];
   CHECK(node.kind == pk::AnimationNodeKind::PlayClip);
   CHECK_FALSE(node.isLooping);
   CHECK(compiled->GetRoot() == 0);
   CHECK(compiled->GetClips().size() == 1);
   CHECK(compiled->GetClips()[0] == s_WalkId);
   CHECK(compiled->GetStateCount() == 1);
   // No graph inputs, so the speed is the first constant.
   REQUIRE(compiled->GetConstants().size() == 1);
   CHECK(node.value == 0);
   CHECK(compiled->GetConstants()[0] == 1.5f);
}


TEST_CASE("Animation graphs without an output pose, or with a node missing its clip, do not compile", "[animation][graph]") {
   SECTION("No output") {
      pk::NodeRegistry registry;
      pk::RegisterAnimationNodes(registry);
      pk::Graph graph{std::string(pk::AnimationGraphKind)};
      pk::CreateNode(graph, registry, pk::PlayClipNodeType);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(pk::CompileAnimationGraph(graph, registry, diagnostics).has_value());
      CHECK(pk::HasErrors(diagnostics));
   }

   SECTION("Output not linked") {
      const AnimationGraphFixture fixture;
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, fixture.output));
   }

   SECTION("No clip") {
      AnimationGraphFixture fixture;
      const pk::NodeId play = fixture.AddPlayClip({});
      fixture.LinkToOutput(play);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, play));
   }
}


TEST_CASE("Animation graphs allow only the graph input types their nodes take", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::GraphKindDescription* kind = fixture.registry.FindGraphKind(pk::AnimationGraphKind);
   REQUIRE(kind != nullptr);
   CHECK(kind->IsInputTypeAllowed("Float"));
   CHECK(kind->IsInputTypeAllowed("Bool"));
   CHECK(kind->IsInputTypeAllowed("Vector3"));
   CHECK(kind->IsInputTypeAllowed("Quaternion"));
   CHECK_FALSE(kind->IsInputTypeAllowed("Float3"));
   CHECK_FALSE(kind->IsInputTypeAllowed("String"));

   // A graph input of another type, as a hand-edited file might have, is an error.
   fixture.graph.AddInput(pk::CreateGraphInput(fixture.registry, "colour", "Float3"));
   std::vector<pk::Diagnostic> diagnostics;
   CHECK_FALSE(fixture.Compile(diagnostics));
   CHECK(pk::HasErrors(diagnostics));
}


TEST_CASE("Graph inputs keep their limits and unit when compiled", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::NodeId sample = fixture.AddSampleClip(s_WalkId, 0.0f);
   const pk::NodeId time = fixture.AddInput("time", 0.25f);
   pk::GraphInput* input = fixture.graph.FindInput("time");
   REQUIRE(input != nullptr);
   input->min = 0.0f;
   input->max = 1.0f;
   input->unit = "s";
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {time, std::string(pk::GraphInputNodePin)}, {sample, "time"}));
   fixture.LinkToOutput(sample);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetInputs().size() == 1);
   const pk::AnimationGraphInput& compiledInput = compiled->GetInputs()[0];
   CHECK(compiledInput.defaultValue == 0.25f);
   CHECK(compiledInput.min == 0.0f);
   CHECK(compiledInput.max == 1.0f);
   CHECK(compiledInput.unit == "s");
}


TEST_CASE("Nodes that do not lead to the output are left out, with a warning", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddPlayClip(s_WalkId));
   const pk::NodeId unused = fixture.AddPlayClip(s_WaveId);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetNodes().size() == 1);
   CHECK(compiled->GetClips().size() == 1);
   CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Warning, unused));
}


TEST_CASE("A Play Clip advances its time, loops, and reports root motion and events", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddPlayClip(s_WalkId));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&clip};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // Half a second of a two-second clip: a quarter of the way, before the event.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   CHECK(instance.GetEvents().empty());

   // A whole second more passes the event at 1 s.
   instance.Update(clips, 1.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(3.0f, s_Tolerance));
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.clip = 0, .event = 0});

   // A second more loops back to a quarter of the way, still moving forwards.
   instance.Update(clips, 1.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(1.0f, s_Tolerance));
}


TEST_CASE("A Sample Clip shows its clip at a graph input's time, and moves nothing", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::NodeId sample = fixture.AddSampleClip(s_WalkId, 0.0f);
   const pk::NodeId time = fixture.AddInput("time", 0.25f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {time, std::string(pk::GraphInputNodePin)}, {sample, "time"}));
   fixture.LinkToOutput(sample);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetStateCount() == 0);
   CHECK(compiled->FindInput("time") == 0u);
   CHECK(compiled->GetNodes()[0].value == 0);

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&clip};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   instance.Update(clips, 1.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK(rtm::vector_all_equal3(instance.GetRootMotion().translation, rtm::vector_zero()));

   CHECK(instance.SetInput("time", 0.75f));
   CHECK_FALSE(instance.SetInput("speed", 1.0f));
   CHECK(instance.GetInputValues()[0] == 0.75f);
   instance.Update(clips, 1.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(3.0f, s_Tolerance));
   CHECK(instance.GetEvents().empty());
}


TEST_CASE("A node whose clip is missing gives the rest pose and keeps its time", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddPlayClip(s_WalkId));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip clip = MakeClip();
   std::array<const pk::Clip*, 1> clips = {nullptr};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK(GetX(pose[0]) == 0.0f);
   CHECK(rtm::vector_get_y(pose[0].translation) == 1.0f);

   // Once the clip is there, it plays from its start.
   clips[0] = &clip;
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK(GetX(pose[0]) == 0.0f);

   // The wrong number of clips is refused.
   CHECK_THROWS_AS(instance.Update({}, 0.5f), std::invalid_argument);
}


TEST_CASE("An empty compiled graph gives the rest pose", "[animation][graph]") {
   const pk::CompiledAnimationGraph empty;
   const pk::Skeleton skeleton = MakeSkeleton();
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(empty);
   instance.Update({}, 1.0f);
   instance.EvaluatePose({}, skeleton, pose);
   CHECK(rtm::vector_get_y(pose[0].translation) == 1.0f);
}


TEST_CASE("Compiled animation graphs check their indices", "[animation][graph]") {
   const pk::AnimationGraphNode node{.clip = 0, .value = 0};
   CHECK_NOTHROW(pk::CompiledAnimationGraph({node}, 0, {s_WalkId}, {}, {1.0f}));
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({node}, 1, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({node}, pk::NoAnimationNode, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({node}, 0, {}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({node}, 0, {s_WalkId}, {}, {}), std::invalid_argument);
   CHECK_NOTHROW(pk::CompiledAnimationGraph({}, pk::NoAnimationNode, {}, {}, {}));
}


TEST_CASE("A blend of two poses compiles its inputs before itself", "[animation][graph][blend]") {
   AnimationGraphFixture fixture;
   const pk::NodeId play = fixture.AddPlayClip(s_WalkId);
   const pk::NodeId sample = fixture.AddSampleClip(s_WaveId, 0.5f);
   const pk::NodeId blend = fixture.AddBlend(play, sample, 0.0f);
   const pk::NodeId weight = fixture.AddInput("weight", 0.25f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {blend, "x"}));
   fixture.LinkToOutput(blend);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(diagnostics.empty());

   REQUIRE(compiled->GetNodes().size() == 3);
   CHECK(compiled->GetNodes()[0].source == std::vector{play});
   CHECK(compiled->GetNodes()[1].source == std::vector{sample});
   const pk::AnimationGraphNode& node = compiled->GetNodes()[2];
   CHECK(node.kind == pk::AnimationNodeKind::BlendSpace);
   CHECK(node.source == std::vector{blend});
   CHECK(std::ranges::equal(GetBlendInputs(*compiled, node), std::array<uint32_t, 2>{0, 1}));
   CHECK(node.value == 0);
   CHECK(compiled->GetRoot() == 2);
   CHECK(compiled->GetClips().size() == 2);
   CHECK(compiled->GetPoseBufferCount() == 1);
}


TEST_CASE("A pose used twice does not compile", "[animation][graph][blend]") {
   AnimationGraphFixture fixture;
   const pk::NodeId play = fixture.AddPlayClip(s_WalkId);
   fixture.LinkToOutput(fixture.AddBlend(play, play, 0.5f));

   std::vector<pk::Diagnostic> diagnostics;
   CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, play));
}


TEST_CASE("A blend of two poses mixes their poses and root motion, and plays only the inputs it uses", "[animation][graph][blend]") {
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.0f);
   const pk::NodeId weight = fixture.AddInput("weight", 0.5f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {blend, "x"}));
   fixture.LinkToOutput(blend);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetClips()[0] == s_WalkId);

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // Half a second, half and half: the walk a quarter through (x = 1, moved 0.5 forwards) and the
   // strafe halfway (x = 10, moved 0.5 sideways). The movements blend to 0.5 along the diagonal,
   // not the 0.35 interpolating them would give.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(5.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_length3(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(rtm::vector_get_z(instance.GetRootMotion().translation), s_Tolerance));

   // At weight 0, only the walk plays: halfway now, passing its event.
   CHECK(instance.SetInput("weight", 0.0f));
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.0f, s_Tolerance));
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.clip = 0, .event = 0});

   // A weight beyond 1 counts as 1: only the strafe plays, from where it was left.
   CHECK(instance.SetInput("weight", 3.0f));
   instance.Update(clips, 0.25f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(10.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.25f, s_Tolerance));
   CHECK(instance.GetEvents().empty());

   // Back to half and half, with no time passing: the walk is still halfway, where weight 0 left it.
   CHECK(instance.SetInput("weight", 0.5f));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(6.0f, s_Tolerance));
}


TEST_CASE("Nested blends each get a pose to blend in", "[animation][graph][blend]") {
   AnimationGraphFixture fixture;
   // The walk's joint is at x = 0, 2 and 4 at times 0, 0.5 and 1.
   const pk::NodeId inner = fixture.AddBlend(fixture.AddSampleClip(s_WalkId, 1.0f), fixture.AddSampleClip(s_WalkId, 0.5f), 0.5f);

   SECTION("In b, a blend needs a pose of its own besides its parent's") {
      fixture.LinkToOutput(fixture.AddBlend(fixture.AddSampleClip(s_WalkId, 0.0f), inner, 0.5f));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      CHECK(compiled->GetPoseBufferCount() == 2);

      const pk::Skeleton skeleton = MakeSkeleton();
      const pk::Clip walk = MakeClip();
      const std::array<const pk::Clip*, 1> clips = {&walk};
      std::array<rtm::vqvf, 1> pose{};
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.0f);
      instance.EvaluatePose(clips, skeleton, pose);
      // Half of 0, and half of the inner blend's 3.
      CHECK_THAT(GetX(pose[0]), WithinAbs(1.5f, s_Tolerance));
   }

   SECTION("In a, a blend needs one too, as which sample is blended into its parent's pose depends on the point") {
      fixture.LinkToOutput(fixture.AddBlend(inner, fixture.AddSampleClip(s_WalkId, 0.0f), 0.5f));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      CHECK(compiled->GetPoseBufferCount() == 2);

      const pk::Skeleton skeleton = MakeSkeleton();
      const pk::Clip walk = MakeClip();
      const std::array<const pk::Clip*, 1> clips = {&walk};
      std::array<rtm::vqvf, 1> pose{};
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.0f);
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK_THAT(GetX(pose[0]), WithinAbs(1.5f, s_Tolerance));
   }
}


TEST_CASE("Compiled animation graphs check their nodes' inputs", "[animation][graph][blend]") {
   const pk::AnimationGraphNode leaf{.clip = 0, .value = 0};
   const auto blend = [](const uint32_t a, const uint32_t b) {
      return pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::LayeredBlend, .value = 0, .inputs = {a, b}};
   };
   CHECK_NOTHROW(pk::CompiledAnimationGraph({leaf, leaf, blend(0, 1)}, 2, {s_WalkId}, {}, {1.0f}));
   // An input that is not before the blend: itself, a later node, or no node.
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, blend(0, 2)}, 2, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, blend(0, 2), leaf}, 1, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, blend(0, pk::NoAnimationNode)}, 2, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   // A node that is the input of two nodes, or of a node and the root.
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, blend(0, 0)}, 1, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, blend(0, 1), blend(0, 2)}, 3, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, blend(0, 1)}, 0, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
   // A blend plays no clip, so needs none to be valid, but its weight must be a slot.
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::LayeredBlend, .value = 1, .inputs = {0, 1}}}, 2, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
}


TEST_CASE("A synchronised blend keeps a time of its own, which loops only if all its clips do", "[animation][graph][blend][sync]") {
   AnimationGraphFixture fixture;
   const pk::NodeId once = fixture.AddPlayClip(s_WalkId, 1.0f, false);
   const pk::NodeId inner = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddSampleClip(s_WaveId, 0.0f), 0.5f, true);

   SECTION("Every clip loops") {
      fixture.LinkToOutput(fixture.AddBlend(fixture.AddPlayClip(s_StrafeId), inner, 0.5f, true));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
      CHECK(compiled->GetConstants()[root.sync - compiled->GetInputs().size()] == 1.0f);
      CHECK(root.isLooping);
      // Two Play Clips and two blend spaces.
      CHECK(compiled->GetStateCount() == 4);
   }

   SECTION("One clip plays once") {
      fixture.LinkToOutput(fixture.AddBlend(once, inner, 0.5f, true));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
      CHECK(compiled->GetConstants()[root.sync - compiled->GetInputs().size()] == 1.0f);
      CHECK_FALSE(root.isLooping);
      // The inner blend's own clips all loop.
      CHECK(compiled->GetNodes()[GetBlendInputs(*compiled, root)[1]].isLooping);
   }
}


TEST_CASE("A synchronised blend plays its clips at one shared time, at a blend of their rates", "[animation][graph][blend][sync]") {
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.0f, true);
   const pk::NodeId weight = fixture.AddInput("weight", 0.5f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {blend, "x"}));
   fixture.LinkToOutput(blend);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // The two-second walk goes at 0.5 clips a second and the one-second strafe at 1, so half and
   // half goes at 0.75: half a second brings both to 0.375. The walk's joint is then at x = 1.5
   // (unsynchronised, it would be at 1) and it has moved 0.75 forwards; the strafe 0.375 sideways.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 1.5f + 0.5f * 10.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_length3(instance.GetRootMotion().translation), WithinAbs(0.5f * 0.75f + 0.5f * 0.375f, s_Tolerance));

   // At weight 1, the strafe alone sets the pace, and the walk, blended out, keeps its time.
   CHECK(instance.SetInput("weight", 1.0f));
   instance.Update(clips, 0.25f);
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.0f, s_Tolerance));

   // Back to the walk alone, with no time passing: it rejoins at the shared time, 0.625 (x = 2.5),
   // without jumping the character there.
   CHECK(instance.SetInput("weight", 0.0f));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(2.5f, s_Tolerance));
   CHECK(rtm::vector_all_near_equal3(instance.GetRootMotion().translation, rtm::vector_zero(), s_Tolerance));

   // On at the walk's pace, from there: 0.75 s more is 0.375 of the walk, to 1.0, which wraps to
   // the start. The walk's event, at 0.5, does not fire: the shared time passed it while the walk
   // was blended out.
   instance.Update(clips, 0.75f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.75f, s_Tolerance));
   CHECK(instance.GetEvents().empty());

   // Half a second more, to 0.25, then another, to 0.5: the event fires on the step that reaches it.
   instance.Update(clips, 0.5f);
   CHECK(instance.GetEvents().empty());
   instance.Update(clips, 0.5f);
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0] == pk::AnimationGraphEvent{.clip = 0, .event = 0});
}


TEST_CASE("A synchronised blend uses its clips' speeds, and keeps still with no clip to keep time", "[animation][graph][blend][sync]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   std::array<rtm::vqvf, 1> pose{};

   SECTION("Speed") {
      AnimationGraphFixture fixture;
      // The walk at speed 2 goes at a clip a second, as fast as the strafe: the pair, at 1.
      fixture.LinkToOutput(fixture.AddBlend(fixture.AddPlayClip(s_WalkId, 2.0f), fixture.AddPlayClip(s_StrafeId), 0.5f, true));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      const pk::Clip strafe = MakeStrafeClip();
      const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.25f);
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 1.0f + 0.5f * 10.0f, s_Tolerance));
   }

   SECTION("Sample Clips only, or a missing clip") {
      AnimationGraphFixture fixture;
      fixture.LinkToOutput(fixture.AddBlend(fixture.AddSampleClip(s_WalkId, 0.5f), fixture.AddPlayClip(s_StrafeId), 0.5f, true));
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      // The strafe is not loaded: nothing beneath the blend keeps time, so nothing moves.
      const std::array<const pk::Clip*, 2> clips = {&walk, nullptr};
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.5f);
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK(rtm::vector_all_near_equal3(instance.GetRootMotion().translation, rtm::vector_zero(), s_Tolerance));
      CHECK(instance.GetEvents().empty());
   }
}


TEST_CASE("Bool graph inputs compile as 1 or 0, and only where a Bool is read", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.5f);
   const pk::NodeId sync = fixture.AddBoolInput("sync", true);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {sync, std::string(pk::GraphInputNodePin)}, {blend, "isSynchronised"}));
   fixture.LinkToOutput(blend);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetInputs().size() == 1);
   CHECK(compiled->GetInputs()[0].type == pk::AnimationValueType::Bool);
   CHECK(compiled->GetInputs()[0].defaultValue == 1.0f);
   CHECK(compiled->GetNodes()[compiled->GetRoot()].sync == 0);

   pk::AnimationGraphInstance instance(*compiled);
   CHECK(instance.GetInputValues()[0] == 1.0f);
   CHECK(instance.SetInput("sync", false));
   CHECK(instance.GetInputValues()[0] == 0.0f);

   // A Float graph input linked to the Bool pin does not compile.
   fixture.graph.RemoveLinksTo({blend, "isSynchronised"});
   const pk::NodeId weight = fixture.AddInput("weight", 0.5f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {blend, "isSynchronised"}));
   diagnostics.clear();
   CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, blend));

   // A compiled graph checks that slots of graph inputs are of the type read.
   const pk::AnimationGraphNode leaf{.clip = 0, .value = 0};
   const std::vector<pk::AnimationGraphInput> inputs = {{.name = "speed"}, {.name = "sync", .type = pk::AnimationValueType::Bool}};
   const std::vector<pk::AnimationBlendSpace> blendSpaces = {MakeTwoPoseBlendSpace(0, 1)};
   CHECK_NOTHROW(pk::CompiledAnimationGraph({leaf, leaf, MakeBlendNode(0, 1)}, 2, {s_WalkId}, inputs, {}, {}, {}, blendSpaces));
   CHECK_NOTHROW(pk::CompiledAnimationGraph({leaf, leaf, MakeBlendNode(0, 2)}, 2, {s_WalkId}, inputs, {1.0f}, {}, {}, blendSpaces));
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, MakeBlendNode(0, 0)}, 2, {s_WalkId}, inputs, {}, {}, {}, blendSpaces), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, MakeBlendNode(1, 1)}, 2, {s_WalkId}, inputs, {}, {}, {}, blendSpaces), std::invalid_argument);
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, MakeBlendNode(0, 2)}, 2, {s_WalkId}, inputs, {}, {}, {}, blendSpaces), std::invalid_argument);
}


TEST_CASE("A Bool graph input turns a blend's synchronisation on and off as it plays", "[animation][graph][blend][sync]") {
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.5f);
   const pk::NodeId sync = fixture.AddBoolInput("sync", false);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {sync, std::string(pk::GraphInputNodePin)}, {blend, "isSynchronised"}));
   fixture.LinkToOutput(blend);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // Off: each clip keeps its own time. Half a second is 0.25 of the walk (x = 1) and 0.5 of the
   // strafe (whose joint stays at x = 10).
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 1.0f + 0.5f * 10.0f, s_Tolerance));

   // On: the group starts from the leader's time. At half and half, b (the strafe) leads, at 0.5,
   // and the walk is put there too (x = 2), as scrubbing would, without moving the character.
   CHECK(instance.SetInput("sync", true));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 2.0f + 0.5f * 10.0f, s_Tolerance));
   CHECK(rtm::vector_all_near_equal3(instance.GetRootMotion().translation, rtm::vector_zero(), s_Tolerance));

   // Together, at 0.75 clips a second: half a second more brings both to 0.875 (the walk to x = 3.5).
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 3.5f + 0.5f * 10.0f, s_Tolerance));

   // Off again: each carries on from the shared time at its own rate. Half a second more takes
   // the walk round to 0.125 (x = 0.5).
   CHECK(instance.SetInput("sync", false));
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 0.5f + 0.5f * 10.0f, s_Tolerance));
}


TEST_CASE("A clip graph input chooses the clip of the nodes linked to it", "[animation][graph]") {
   AnimationGraphFixture fixture;
   pk::GraphInput input = pk::CreateGraphInput(fixture.registry, "walk", pk::ClipPinType);
   REQUIRE(input.defaultValue.type() == typeid(pk::AssetId));
   input.defaultValue = s_WalkId;
   fixture.graph.AddInput(std::move(input));
   const pk::NodeId walk = pk::CreateNode(fixture.graph, fixture.registry, pk::GraphInputNodeType);
   std::any_cast<pk::GraphInputNode&>(fixture.graph.FindNode(walk)->properties).Input = "walk";

   // A Play Clip of the input, and two Sample Clips choosing the same clip on the node, which is
   // also the input's default: the two share a slot, but not the input's.
   const pk::NodeId play = fixture.AddPlayClip({});
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {walk, std::string(pk::GraphInputNodePin)}, {play, "clip"}));
   const pk::NodeId sampleA = fixture.AddSampleClip(s_WalkId, 0.0f);
   const pk::NodeId sampleB = fixture.AddSampleClip(s_WalkId, 0.5f);
   fixture.LinkToOutput(fixture.AddBlend(play, fixture.AddBlend(sampleA, sampleB, 0.5f), 0.0f));

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetClipInputs().size() == 1);
   CHECK(compiled->GetClipInputs()[0] == "walk");
   CHECK(compiled->FindClipInput("walk") == 0u);
   CHECK_FALSE(compiled->FindClipInput("run").has_value());
   REQUIRE(compiled->GetClips().size() == 2);
   CHECK(compiled->GetClips()[0] == s_WalkId);
   CHECK(compiled->GetClips()[1] == s_WalkId);
   for (const pk::AnimationGraphNode& node : compiled->GetNodes()) {
      if (node.kind == pk::AnimationNodeKind::PlayClip) {
         CHECK(node.clip == 0);
      } else if (node.kind == pk::AnimationNodeKind::SampleClip) {
         CHECK(node.clip == 1);
      }
   }

   // An instance starts with the defaults, and a clip input can be given another clip.
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(instance.GetClips()[0] == s_WalkId);
   CHECK(instance.SetClipInput("walk", s_StrafeId));
   CHECK_FALSE(instance.SetClipInput("run", s_StrafeId));
   CHECK(instance.GetClipInputValues().size() == 1);
   CHECK(instance.GetClips()[0] == s_StrafeId);
   CHECK(instance.GetClips()[1] == s_WalkId);
}


TEST_CASE("A clip given to a clip input is what its Play Clip plays, from the same normalized time", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.graph.AddInput(pk::CreateGraphInput(fixture.registry, "clip", pk::ClipPinType));
   const pk::NodeId clipInput = pk::CreateNode(fixture.graph, fixture.registry, pk::GraphInputNodeType);
   std::any_cast<pk::GraphInputNode&>(fixture.graph.FindNode(clipInput)->properties).Input = "clip";
   const pk::NodeId play = fixture.AddPlayClip({});
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {clipInput, std::string(pk::GraphInputNodePin)}, {play, "clip"}));
   fixture.LinkToOutput(play);

   // A clip input with no default compiles: the graph shows the rest pose until it is given one.
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetClips().size() == 1);
   CHECK(compiled->GetClips()[0].IsNull());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   const std::array<const pk::Clip*, 1> none = {nullptr};
   instance.Update(none, 0.5f);
   instance.EvaluatePose(none, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.0f, s_Tolerance));

   // Given the walk, half a second is a quarter of the way through it.
   instance.SetClipInput("clip", s_WalkId);
   const std::array<const pk::Clip*, 1> walking = {&walk};
   instance.Update(walking, 0.5f);
   instance.EvaluatePose(walking, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));

   // Given the strafe, it carries on from a quarter, at the strafe's rate: a quarter of a second
   // more is half way through it.
   instance.SetClipInput("clip", s_StrafeId);
   const std::array<const pk::Clip*, 1> strafing = {&strafe};
   instance.Update(strafing, 0.25f);
   instance.EvaluatePose(strafing, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(10.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.25f, s_Tolerance));
}


TEST_CASE("A Play Clip with no clip chosen and none linked does not compile", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::NodeId play = fixture.AddPlayClip({});
   fixture.LinkToOutput(play);
   std::vector<pk::Diagnostic> diagnostics;
   CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, play));
}


TEST_CASE("A clip input cannot be linked to a pin of another type", "[animation][graph]") {
   AnimationGraphFixture fixture;
   fixture.graph.AddInput(pk::CreateGraphInput(fixture.registry, "clip", pk::ClipPinType));
   const pk::NodeId clipInput = pk::CreateNode(fixture.graph, fixture.registry, pk::GraphInputNodeType);
   std::any_cast<pk::GraphInputNode&>(fixture.graph.FindNode(clipInput)->properties).Input = "clip";
   const pk::NodeId play = fixture.AddPlayClip(s_WalkId);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {clipInput, std::string(pk::GraphInputNodePin)}, {play, "speed"}));
   fixture.LinkToOutput(play);
   std::vector<pk::Diagnostic> diagnostics;
   CHECK_FALSE(fixture.Compile(diagnostics).has_value());
}


TEST_CASE("A compiled animation graph checks its clip inputs", "[animation][graph]") {
   const pk::AnimationGraphNode node{.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 0};
   CHECK_NOTHROW(pk::CompiledAnimationGraph({node}, 0, {s_WalkId}, {}, {1.0f}, {"walk"}));
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({node}, 0, {s_WalkId}, {}, {1.0f}, {"walk", "run"}), std::invalid_argument);
}


TEST_CASE("Layered Blends and Additives compile their base, then what goes over it, sharing masks", "[animation][graph][layer]") {
   AnimationGraphFixture fixture;
   // An additive pose made of a blend, with a further Additive inside it, over a layered body.
   const pk::NodeId layered = fixture.AddLayeredBlend(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId), 1.0f, s_MaskId);
   const pk::NodeId inner = fixture.AddAdditive(fixture.AddSampleClip(s_ArmsId, 0.0f), fixture.AddSampleClip(s_ArmsId, 1.0f), 1.0f);
   const pk::NodeId additive = fixture.AddBlend(inner, fixture.AddSampleClip(s_ArmsId, 0.5f), 0.5f);
   fixture.LinkToOutput(fixture.AddAdditive(layered, additive, 0.5f, s_MaskId));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   // Both nodes chose the same mask, which has one slot.
   REQUIRE(compiled->GetMasks().size() == 1);
   CHECK(compiled->GetMasks()[0] == s_MaskId);

   const std::span<const pk::AnimationGraphNode> nodes = compiled->GetNodes();
   REQUIRE(nodes.size() == 9);
   const pk::AnimationGraphNode& root = nodes[compiled->GetRoot()];
   CHECK(root.kind == pk::AnimationNodeKind::Additive);
   CHECK(root.mask == 0);
   CHECK_FALSE(root.isAdditive);
   const pk::AnimationGraphNode& layer = nodes[root.inputs[0]];
   CHECK(layer.kind == pk::AnimationNodeKind::LayeredBlend);
   CHECK(layer.mask == 0);
   CHECK_FALSE(nodes[layer.inputs[0]].isAdditive);
   CHECK_FALSE(nodes[layer.inputs[1]].isAdditive);
   // Everything that makes the additive pose is additive, the inner Additive's base included.
   const pk::AnimationGraphNode& blend = nodes[root.inputs[1]];
   CHECK(blend.isAdditive);
   CHECK(nodes[GetBlendInputs(*compiled, blend)[1]].isAdditive);
   const pk::AnimationGraphNode& innerAdditive = nodes[GetBlendInputs(*compiled, blend)[0]];
   CHECK(innerAdditive.kind == pk::AnimationNodeKind::Additive);
   CHECK(innerAdditive.mask == pk::NoBoneMask);
   CHECK(nodes[innerAdditive.inputs[0]].isAdditive);
   CHECK(nodes[innerAdditive.inputs[1]].isAdditive);
   // The layered body is evaluated into the output pose, needing one buffer for its layer;
   // the additive blend into a buffer, its inner Additive (which may be either sample blended in)
   // into a second, and the Additive's own additive input into a third.
   CHECK(compiled->GetPoseBufferCount() == 3);
}


TEST_CASE("A Layered Blend lays its layer over its base through its mask, with the base's root motion", "[animation][graph][layer]") {
   AnimationGraphFixture fixture;
   const pk::NodeId layered = fixture.AddLayeredBlend(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId), 0.0f, s_MaskId);
   const pk::NodeId weight = fixture.AddInput("weight", 1.0f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {layered, "weight"}));
   fixture.LinkToOutput(layered);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = MakeArmsClip();
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   // The arm only.
   const std::array armMask = {0.0f, 1.0f};
   std::array<std::span<const float>, 1> masks = {armMask};
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // The body's root a quarter through, at x = 1, and the arms' arm. The arms' sideways root
   // motion is not used: the character moves as the body says.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose, masks);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(20.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.0f, s_Tolerance));

   // The weight scales the mask's.
   CHECK(instance.SetInput("weight", 0.5f));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose, masks);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(10.5f, s_Tolerance));

   // A mask that cannot be used (not loaded) leaves the layer out.
   masks[0] = {};
   instance.EvaluatePose(clips, skeleton, pose, masks);
   CHECK_THAT(GetX(pose[1]), WithinAbs(1.0f, s_Tolerance));

   // One of the wrong size, or the wrong number of masks, is refused.
   const std::array tooShort = {1.0f};
   masks[0] = tooShort;
   CHECK_THROWS_AS(instance.EvaluatePose(clips, skeleton, pose, masks), std::invalid_argument);
   CHECK_THROWS_AS(instance.EvaluatePose(clips, skeleton, pose), std::invalid_argument);
}


TEST_CASE("A graph reports the warp windows of the clips that move the character, not of layers over them", "[animation][graph][layer][warping]") {
   AnimationGraphFixture fixture;
   const pk::NodeId layered = fixture.AddLayeredBlend(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId), 1.0f);
   fixture.LinkToOutput(layered);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   // Two clips of the one-joint skeleton, each moving forwards with a warp window over its
   // second half.
   const auto makeWarpedClip = [](const char* name) {
      std::vector<pk::ClipJoint> joints(1);
      return pk::Clip(2.0f, 3, std::move(joints), {}, {}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(0.0f, 0.0f, 1.0f), Translation(0.0f, 0.0f, 2.0f)}, {}, false, {pk::ClipWarpWindow{.name = name, .startTime = 1.0f, .endTime = 2.0f}});
   };
   const pk::Clip body = makeWarpedClip("Body");
   const pk::Clip arms = makeWarpedClip("Arms");
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   REQUIRE(compiled->GetClips()[0] == s_BodyId);
   pk::AnimationGraphInstance instance(*compiled);

   // Before the windows, nothing.
   instance.Update(clips, 0.5f);
   CHECK(instance.GetWarps().empty());

   // In them, only the base's: the layer's root motion is not the character's.
   instance.Update(clips, 1.0f);
   REQUIRE(instance.GetWarps().size() == 1);
   const pk::AnimationGraphWarp& warp = instance.GetWarps()[0];
   CHECK(warp.clip == 0);
   CHECK(warp.window == 0);
   CHECK_THAT(warp.span.startTime, WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(warp.span.endTime, WithinAbs(0.75f, s_Tolerance));
}


TEST_CASE("A mirrored Play Clip plays its pose, root motion and warp windows left for right", "[animation][graph][mirror]") {
   AnimationGraphFixture fixture;
   const pk::NodeId play = fixture.AddPlayClip(s_StrafeId);
   const pk::NodeId mirror = fixture.AddBoolInput("mirror", false);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {mirror, std::string(pk::GraphInputNodePin)}, {play, "isMirrored"}));
   fixture.LinkToOutput(play);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetNodes()[0].mirror == *compiled->FindInput("mirror"));

   // A one-second strafe to the right (+x), its joint at x = 10, with a warp window over its
   // second half.
   std::vector<pk::ClipJoint> joints(1);
   joints[0].translation = {.first = 0, .count = 1};
   const pk::Clip clip(1.0f, 2, std::move(joints), {}, {rtm::vector_set(10.0f, 1.0f, 0.0f)}, {}, {Translation(0.0f, 0.0f, 0.0f), Translation(1.0f, 0.0f, 0.0f)}, {}, false, {pk::ClipWarpWindow{.name = "Land", .startTime = 0.5f, .endTime = 1.0f}});
   const std::array<const pk::Clip*, 1> clips = {&clip};
   const pk::Skeleton skeleton = MakeSkeleton();
   std::array<rtm::vqvf, 1> pose{};

   const bool isMirrored = GENERATE(false, true);
   const float side = isMirrored ? -1.0f : 1.0f;
   pk::AnimationGraphInstance instance(*compiled);
   instance.SetInput("mirror", isMirrored);
   instance.Update(clips, 0.75f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(10.0f * side, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(pose[0].translation), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.75f * side, s_Tolerance));
   REQUIRE(instance.GetWarps().size() == 1);
   CHECK(instance.GetWarps()[0].isMirrored == isMirrored);
}


TEST_CASE("A mirrored Sample Clip shows its pose left for right", "[animation][graph][mirror]") {
   AnimationGraphFixture fixture;
   const pk::NodeId sample = fixture.AddSampleClip(s_WalkId, 0.5f);
   const pk::NodeId mirror = fixture.AddBoolInput("mirror", false);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {mirror, std::string(pk::GraphInputNodePin)}, {sample, "isMirrored"}));
   fixture.LinkToOutput(sample);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetNodes()[0].mirror == *compiled->FindInput("mirror"));

   // Halfway through MakeClip, its joint is at x = 2.
   const pk::Clip clip = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&clip};
   const pk::Skeleton skeleton = MakeSkeleton();
   std::array<rtm::vqvf, 1> pose{};

   const bool isMirrored = GENERATE(false, true);
   pk::AnimationGraphInstance instance(*compiled);
   instance.SetInput("mirror", isMirrored);
   instance.Update(clips, 0.1f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(isMirrored ? -2.0f : 2.0f, s_Tolerance));
}


TEST_CASE("A Play Clip that is never mirrored takes no value slot for it", "[animation][graph][mirror]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddPlayClip(s_WalkId));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetNodes()[0].mirror == pk::NoAnimationValue);
}


TEST_CASE("A Layered Blend with no mask blends every joint, and plays its layer only when it shows", "[animation][graph][layer]") {
   AnimationGraphFixture fixture;
   const pk::NodeId layered = fixture.AddLayeredBlend(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_WalkId), 0.0f);
   const pk::NodeId weight = fixture.AddInput("weight", 0.0f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {weight, std::string(pk::GraphInputNodePin)}, {layered, "weight"}));
   fixture.LinkToOutput(layered);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetMasks().empty());

   // Both clip slots are given the body clip, so that the layer's own time shows in the pose.
   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const std::array<const pk::Clip*, 2> clips = {&body, &body};
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // At no weight, the layer is not played: it keeps its time at its start.
   instance.Update(clips, 1.0f);
   CHECK(instance.SetInput("weight", 1.0f));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   // Every joint is the layer's, which is still at its start.
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.0f, s_Tolerance));
   // Shown, it plays on from there: a quarter through, at x = 1.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
}


TEST_CASE("An Additive adds its additive pose to its base, at its weight and through its mask", "[animation][graph][additive]") {
   AnimationGraphFixture fixture;
   // The body halfway (root at x = 2, arm at x = 1), and the arms' difference from rest (root
   // +10 along x, arm +19).
   const pk::NodeId additive = fixture.AddAdditive(fixture.AddSampleClip(s_BodyId, 0.5f), fixture.AddSampleClip(s_ArmsId, 0.0f), 0.5f);
   fixture.LinkToOutput(additive);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = pk::MakeAdditiveClip(MakeArmsClip(), skeleton.GetRestPose());
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   SECTION("Half the difference is added") {
      const std::array<const pk::Clip*, 2> clips = {&body, &arms};
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK_THAT(GetX(pose[0]), WithinAbs(7.0f, s_Tolerance));
      CHECK_THAT(GetX(pose[1]), WithinAbs(10.5f, s_Tolerance));
   }

   SECTION("A full clip where an additive one is wanted adds nothing") {
      const pk::Clip notAdditive = MakeArmsClip();
      const std::array<const pk::Clip*, 2> clips = {&body, &notAdditive};
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK_THAT(GetX(pose[0]), WithinAbs(2.0f, s_Tolerance));
      CHECK_THAT(GetX(pose[1]), WithinAbs(1.0f, s_Tolerance));
   }

   SECTION("An additive clip where a full one is wanted gives the rest pose") {
      const std::array<const pk::Clip*, 2> clips = {&arms, &arms};
      instance.EvaluatePose(clips, skeleton, pose);
      CHECK_THAT(GetX(pose[0]), WithinAbs(5.0f, s_Tolerance));
      CHECK_THAT(GetX(pose[1]), WithinAbs(10.5f, s_Tolerance));
   }
}


TEST_CASE("An Additive through a mask adds only to the joints the mask covers", "[animation][graph][additive]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddAdditive(fixture.AddSampleClip(s_BodyId, 0.5f), fixture.AddSampleClip(s_ArmsId, 0.0f), 1.0f, s_MaskId));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = pk::MakeAdditiveClip(MakeArmsClip(), skeleton.GetRestPose());
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   const std::array armMask = {0.0f, 1.0f};
   const std::array<std::span<const float>, 1> masks = {armMask};
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);
   instance.EvaluatePose(clips, skeleton, pose, masks);
   CHECK_THAT(GetX(pose[0]), WithinAbs(2.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(20.0f, s_Tolerance));
}


TEST_CASE("A synchronised blend shares its time with a Layered Blend's base, not its layer", "[animation][graph][layer][sync]") {
   AnimationGraphFixture fixture;
   // The same walk as base and, at twice the speed, as the layer, which covers every joint. In
   // the sync group, the layer would be at the base's time; on its own, it is twice as far on.
   const pk::NodeId layered = fixture.AddLayeredBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_WalkId, 2.0f, false), 1.0f);
   fixture.LinkToOutput(fixture.AddBlend(layered, fixture.AddPlayClip(s_WalkId), 0.0f, true));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   // The layer's clip does not loop, but is not in the group, so the group still loops.
   CHECK(compiled->GetNodes()[compiled->GetRoot()].isLooping);

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&walk};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   // The layer halfway (x = 2), not a quarter through with the group (x = 1).
   CHECK_THAT(GetX(pose[0]), WithinAbs(2.0f, s_Tolerance));
   // The root motion is the base's, a quarter through.
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
}


TEST_CASE("Compiled animation graphs check their masks", "[animation][graph][layer]") {
   const pk::AnimationGraphNode leaf{.clip = 0, .value = 0};
   const auto layer = [](const uint32_t mask) {
      return pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::LayeredBlend, .value = 0, .inputs = {0, 1}, .mask = mask};
   };
   CHECK_NOTHROW(pk::CompiledAnimationGraph({leaf, leaf, layer(pk::NoBoneMask)}, 2, {s_WalkId}, {}, {1.0f}));
   CHECK_NOTHROW(pk::CompiledAnimationGraph({leaf, leaf, layer(0)}, 2, {s_WalkId}, {}, {1.0f}, {}, {s_MaskId}));
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, leaf, layer(1)}, 2, {s_WalkId}, {}, {1.0f}, {}, {s_MaskId}), std::invalid_argument);
   // Its inputs are checked as any node's are.
   CHECK_THROWS_AS(pk::CompiledAnimationGraph({leaf, pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::Additive, .value = 0, .inputs = {0, 0}}}, 1, {s_WalkId}, {}, {1.0f}), std::invalid_argument);
}


TEST_CASE("A One Shot compiles its base, then its action, with its trigger, blend durations and mask", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   const pk::NodeId trigger = fixture.AddTriggerInput("fire");
   const pk::NodeId oneShot = fixture.AddOneShot(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId, 1.0f, false), trigger, {.Weight = 0.75f, .BlendInDuration = 0.2f, .BlendOutDuration = 0.3f, .Mask = s_MaskId});
   fixture.LinkToOutput(oneShot);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const std::span<const pk::AnimationGraphNode> nodes = compiled->GetNodes();
   REQUIRE(nodes.size() == 3);
   const pk::AnimationGraphNode& root = nodes[compiled->GetRoot()];
   CHECK(root.kind == pk::AnimationNodeKind::OneShot);
   CHECK(compiled->GetClips()[nodes[root.inputs[0]].clip] == s_BodyId);
   CHECK(compiled->GetClips()[nodes[root.inputs[1]].clip] == s_ArmsId);
   CHECK_FALSE(nodes[root.inputs[1]].isAdditive);
   CHECK(compiled->GetValueCount() > root.value);
   CHECK(compiled->GetConstants()[root.value - compiled->GetInputs().size()] == 0.75f);
   REQUIRE(compiled->GetMasks().size() == 1);
   CHECK(root.mask == 0);
   REQUIRE(compiled->GetOneShots().size() == 1);
   const pk::AnimationOneShot& settings = compiled->GetOneShots()[root.oneShot];
   CHECK(settings.trigger == *compiled->FindInput("fire"));
   CHECK(settings.blendInDuration == 0.2f);
   CHECK(settings.blendOutDuration == 0.3f);
   CHECK_FALSE(settings.isAdditive);
   // The action is evaluated into a buffer of its own, as a layer is.
   CHECK(compiled->GetPoseBufferCount() == 1);
}


TEST_CASE("An additive One Shot's action is compiled as an additive pose", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddOneShot(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId, 1.0f, false), fixture.AddTriggerInput("flinch"), {.IsAdditive = true}));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
   CHECK(compiled->GetOneShots()[root.oneShot].isAdditive);
   CHECK_FALSE(compiled->GetNodes()[root.inputs[0]].isAdditive);
   CHECK(compiled->GetNodes()[root.inputs[1]].isAdditive);
}


TEST_CASE("A One Shot with no trigger linked, or a negative blend duration, does not compile", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   const pk::NodeId base = fixture.AddPlayClip(s_BodyId);
   const pk::NodeId action = fixture.AddPlayClip(s_ArmsId, 1.0f, false);

   SECTION("No trigger") {
      const pk::NodeId oneShot = fixture.AddOneShot(base, action, pk::NodeId::Invalid);
      fixture.LinkToOutput(oneShot);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, oneShot));
   }

   SECTION("A Bool where the trigger goes") {
      const pk::NodeId oneShot = fixture.AddOneShot(base, action, pk::NodeId::Invalid);
      const pk::NodeId isFiring = fixture.AddBoolInput("isFiring", false);
      // The editor refuses the link; a file may still hold it.
      fixture.graph.AddLink({.from = {isFiring, std::string(pk::GraphInputNodePin)}, .to = {oneShot, "trigger"}});
      fixture.LinkToOutput(oneShot);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   }

   SECTION("A negative blend duration") {
      const pk::NodeId oneShot = fixture.AddOneShot(base, action, fixture.AddTriggerInput("fire"), {.BlendOutDuration = -1.0f});
      fixture.LinkToOutput(oneShot);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, oneShot));
   }
}


TEST_CASE("A One Shot plays its action over its base once when triggered, fading it in and out", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   // The body walks on underneath (root from x = 0 to x = 4 over 2 s, root motion along z); the
   // arms clip (1 s, root at x = 10, arm at x = 20, sideways root motion) is the action, fading in
   // and out over a quarter of a second each.
   const pk::NodeId oneShot = fixture.AddOneShot(fixture.AddPlayClip(s_BodyId), fixture.AddPlayClip(s_ArmsId, 1.0f, false), fixture.AddTriggerInput("fire"), {.BlendInDuration = 0.25f, .BlendOutDuration = 0.25f});
   fixture.LinkToOutput(oneShot);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = MakeArmsClip();
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);
   const auto getActionWeight = [&] {
      return *instance.InspectNodes()[compiled->GetRoot()].blendWeight;
   };
   const auto getActionShare = [&] {
      return instance.InspectNodes()[compiled->GetNodes()[compiled->GetRoot()].inputs[1]].weight;
   };

   // Untriggered, it is its base alone, and the action is not in use.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(1.0f, s_Tolerance));
   CHECK(getActionWeight() == 0.0f);
   CHECK(getActionShare() == 0.0f);

   // Triggered, the action starts. An eighth of a second in, it is halfway through its blend in:
   // the body's root at x = 1.25 halfway to the arms' x = 10, and the arm halfway from 1 to 20.
   CHECK(instance.SetInput("fire", true));
   instance.Update(clips, 0.125f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(getActionWeight(), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(GetX(pose[0]), WithinAbs(5.625f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(10.5f, s_Tolerance));
   // The trigger was turned off by the update.
   CHECK(instance.GetInputValues()[*compiled->FindInput("fire")] == 0.0f);

   // Fired again while playing, the trigger is ignored: the shot plays on, at full weight. The root
   // motion is the body's alone, along z, never the arms' sideways motion.
   CHECK(instance.SetInput("fire", true));
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(getActionWeight(), WithinAbs(1.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[0]), WithinAbs(10.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(20.0f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.0f, s_Tolerance));

   // With an eighth of a second to go, it is halfway through its blend out.
   instance.Update(clips, 0.25f);
   CHECK_THAT(getActionWeight(), WithinAbs(0.5f, s_Tolerance));

   // The update that reaches the action's end finishes the shot: the body alone again, which has
   // played on throughout, 1.625 s in.
   instance.Update(clips, 0.25f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK(getActionWeight() == 0.0f);
   CHECK(getActionShare() == 0.0f);
   CHECK_THAT(GetX(pose[0]), WithinAbs(3.25f, s_Tolerance));

   // Triggered again, the action starts over from its beginning.
   CHECK(instance.SetInput("fire", true));
   instance.Update(clips, 0.125f);
   CHECK_THAT(getActionWeight(), WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(instance.InspectNodes()[compiled->GetNodes()[compiled->GetRoot()].inputs[1]].time.value_or(-1.0f), WithinAbs(0.125f, s_Tolerance));
}


TEST_CASE("A One Shot reports its action's events, and plays a looping action once", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   // The walk (2 s, with a Step event at 1 s) as a looping action over a still base.
   fixture.LinkToOutput(fixture.AddOneShot(fixture.AddSampleClip(s_BodyId, 0.0f), fixture.AddPlayClip(s_WalkId), fixture.AddTriggerInput("fire"), {.BlendInDuration = 0.0f, .BlendOutDuration = 0.0f}));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Clip walk = MakeClip();
   // The base's clip is left out: it shows the rest pose, and has no events.
   std::vector<const pk::Clip*> clips(compiled->GetClips().size(), nullptr);
   for (std::size_t i = 0; i < clips.size(); ++i) {
      if (compiled->GetClips()[i] == s_WalkId) {
         clips[i] = &walk;
      }
   }
   pk::AnimationGraphInstance instance(*compiled);

   CHECK(instance.SetInput("fire", true));
   instance.Update(clips, 1.5f);
   REQUIRE(instance.GetEvents().size() == 1);
   CHECK(instance.GetEvents()[0].kind == pk::AnimationGraphEventKind::Clip);
   CHECK(instance.GetEvents()[0].event == 0);
   CHECK(*instance.InspectNodes()[compiled->GetRoot()].blendWeight == 1.0f);

   // Two seconds more would take the looping walk round, past its Step again, but the shot stops
   // at the end of the cycle it started.
   instance.Update(clips, 2.0f);
   CHECK(instance.GetEvents().empty());
   CHECK(*instance.InspectNodes()[compiled->GetRoot()].blendWeight == 0.0f);
   instance.Update(clips, 2.0f);
   CHECK(instance.GetEvents().empty());
}


TEST_CASE("An additive One Shot adds its action to its base", "[animation][graph][oneshot][additive]") {
   AnimationGraphFixture fixture;
   // The body halfway (root at x = 2, arm at x = 1), and the arms' difference from rest (root
   // +10 along x, arm +19), with no blending in or out.
   fixture.LinkToOutput(fixture.AddOneShot(fixture.AddSampleClip(s_BodyId, 0.5f), fixture.AddPlayClip(s_ArmsId, 1.0f, false), fixture.AddTriggerInput("flinch"), {.BlendInDuration = 0.0f, .BlendOutDuration = 0.0f, .IsAdditive = true}));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = pk::MakeAdditiveClip(MakeArmsClip(), skeleton.GetRestPose());
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   std::array<rtm::vqvf, 2> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   CHECK(instance.SetInput("flinch", true));
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(12.0f, s_Tolerance));
   CHECK_THAT(GetX(pose[1]), WithinAbs(20.0f, s_Tolerance));
}


TEST_CASE("A One Shot whose action has no clip to keep time stops as soon as it starts", "[animation][graph][oneshot]") {
   AnimationGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddOneShot(fixture.AddPlayClip(s_BodyId), fixture.AddSampleClip(s_ArmsId, 0.5f), fixture.AddTriggerInput("fire")));
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Clip body = MakeBodyClip();
   const pk::Clip arms = MakeArmsClip();
   const std::array<const pk::Clip*, 2> clips = {&body, &arms};
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(instance.SetInput("fire", true));
   instance.Update(clips, 0.1f);
   CHECK(*instance.InspectNodes()[compiled->GetRoot()].blendWeight == 0.0f);
}


TEST_CASE("Compiled animation graphs check their One Shots", "[animation][graph][oneshot]") {
   const pk::AnimationGraphNode leaf{.clip = 0, .value = 1};
   const auto oneShotNode = [](const uint32_t oneShot) {
      return pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::OneShot, .value = 1, .inputs = {0, 1}, .oneShot = oneShot};
   };
   // Value 0 is a trigger graph input, value 1 a Float one.
   const std::vector<pk::AnimationGraphInput> inputs = {{.name = "fire", .type = pk::AnimationValueType::Trigger}, {.name = "speed", .defaultValue = 1.0f}};
   const pk::AnimationOneShot valid{.trigger = 0, .blendInDuration = 0.1f, .blendOutDuration = 0.2f};
   const auto make = [&](std::vector<pk::AnimationGraphNode> nodes, std::vector<pk::AnimationOneShot> oneShots) {
      const uint32_t root = static_cast<uint32_t>(nodes.size() - 1);
      return pk::CompiledAnimationGraph(std::move(nodes), root, {s_WalkId}, inputs, {}, {}, {}, {}, {}, {}, {}, {}, {}, std::move(oneShots));
   };
   CHECK_NOTHROW(make({leaf, leaf, oneShotNode(0)}, {valid}));
   CHECK(make({leaf, leaf, oneShotNode(0)}, {valid}).GetPoseBufferCount() == 1);
   // Settings that are not one.
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(1)}, {valid}), std::invalid_argument);
   // A trigger that is a Float input, or not an input at all.
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(0)}, {{.trigger = 1}}), std::invalid_argument);
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(0)}, {{.trigger = 2}}), std::invalid_argument);
   // A blend duration that is negative, or not finite.
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(0)}, {{.trigger = 0, .blendInDuration = -0.1f}}), std::invalid_argument);
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(0)}, {{.trigger = 0, .blendOutDuration = std::numeric_limits<float>::infinity()}}), std::invalid_argument);
   // Settings shared by two nodes.
   CHECK_THROWS_AS(make({leaf, leaf, oneShotNode(0), leaf, pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::OneShot, .value = 1, .inputs = {2, 3}, .oneShot = 0}}, {valid}), std::invalid_argument);
   // Its inputs are checked as any node's are.
   CHECK_THROWS_AS(make({leaf, pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::OneShot, .value = 1, .inputs = {0, 0}}}, {valid}), std::invalid_argument);
}


TEST_CASE("An instance says how much each node shows, and its time and weight, for tools", "[animation][graph][debug]") {
   // Out of a Layered Blend at weight 0: a blend of a Play Clip and a Sample Clip at the graph
   // input's weight, under a Sample Clip that does not show.
   const pk::CompiledAnimationGraph graph(
      {
         {.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 1, .state = 0},
         {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 3},
         MakeBlendNode(0, 2, 1),
         {.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 3},
         {.kind = pk::AnimationNodeKind::LayeredBlend, .value = 2, .inputs = {2, 3}},
      },
      4,
      {s_WalkId},
      {{.name = "Weight", .defaultValue = 0.25f}},
      {1.0f, 0.0f, 0.5f},
      {},
      {},
      {MakeTwoPoseBlendSpace(0, 1)}
   );
   pk::AnimationGraphInstance instance(graph);
   const pk::Clip walk = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&walk};
   instance.Update(clips, 0.5f);

   std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   REQUIRE(states.size() == 5);
   CHECK(states[4].weight == 1.0f);
   CHECK(states[4].blendWeight == 0.0f);
   CHECK_FALSE(states[4].time.has_value());
   // The layer, at no weight, is not in use; the base shows fully.
   CHECK(states[3].weight == 0.0f);
   CHECK(states[3].time == 0.5f);
   CHECK(states[2].weight == 1.0f);
   CHECK(states[2].point == std::array{0.25f, 0.0f});
   CHECK_FALSE(states[2].blendWeight.has_value());
   CHECK_FALSE(states[2].isSynchronised);
   CHECK_FALSE(states[2].time.has_value());
   CHECK_THAT(states[0].weight, WithinAbs(0.75f, s_Tolerance));
   // Half a second into a two-second clip.
   REQUIRE(states[0].time.has_value());
   CHECK_THAT(*states[0].time, WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(states[1].weight, WithinAbs(0.25f, s_Tolerance));

   // A point beyond the last sample gives it all the weight, so the blend's first sample is no
   // longer in use, but keeps its time. The point is shown as it is, not clamped.
   REQUIRE(instance.SetInput("Weight", 2.0f));
   states = instance.InspectNodes();
   CHECK(states[2].point == std::array{2.0f, 0.0f});
   CHECK(states[0].weight == 0.0f);
   CHECK_THAT(*states[0].time, WithinAbs(0.25f, s_Tolerance));
   CHECK(states[1].weight == 1.0f);

   // An empty graph has no nodes to inspect.
   CHECK(pk::AnimationGraphInstance(pk::CompiledAnimationGraph()).InspectNodes().empty());
}


TEST_CASE("An instance gives a synchronised blend's shared time, for tools", "[animation][graph][debug][sync]") {
   const pk::CompiledAnimationGraph graph(
      {
         {.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 2, .state = 0},
         {.kind = pk::AnimationNodeKind::PlayClip, .clip = 0, .value = 2, .state = 1},
         MakeBlendNode(1, 0, 2),
      },
      2,
      {s_WalkId},
      {{.name = "Sync", .type = pk::AnimationValueType::Bool, .defaultValue = 1.0f}},
      {0.5f, 1.0f},
      {},
      {},
      {MakeTwoPoseBlendSpace(0, 1)}
   );
   pk::AnimationGraphInstance instance(graph);
   const pk::Clip walk = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&walk};
   instance.Update(clips, 0.5f);

   std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   CHECK(states[2].isSynchronised);
   REQUIRE(states[2].time.has_value());
   CHECK_THAT(*states[2].time, WithinAbs(0.25f, s_Tolerance));

   REQUIRE(instance.SetInput("Sync", false));
   states = instance.InspectNodes();
   CHECK_FALSE(states[2].isSynchronised);
   CHECK_FALSE(states[2].time.has_value());
}


TEST_CASE("A Blend Space 1D compiles its samples, sorted by position", "[animation][graph][blendspace]") {
   AnimationGraphFixture fixture;
   const pk::NodeId walk = fixture.AddPlayClip(s_WalkId);
   const pk::NodeId strafe = fixture.AddPlayClip(s_StrafeId);
   const pk::NodeId wave = fixture.AddSampleClip(s_WaveId, 0.5f);
   const pk::NodeId blendSpace = fixture.AddBlendSpace1D({{walk, 2.0f}, {strafe, -1.0f}, {wave, 0.5f}}, 0.0f, true);
   fixture.LinkToOutput(blendSpace);

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(diagnostics.empty());

   const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
   CHECK(root.kind == pk::AnimationNodeKind::BlendSpace);
   CHECK(root.source == std::vector{blendSpace});
   CHECK(root.isLooping);
   REQUIRE(compiled->GetBlendSpaces().size() == 1);
   const pk::AnimationBlendSpace& space = compiled->GetBlendSpaces()[root.blendSpace];
   CHECK_FALSE(space.IsTwoDimensional());
   CHECK(space.positions == std::vector{-1.0f, 0.5f, 2.0f});
   REQUIRE(space.inputs.size() == 3);
   CHECK(compiled->GetNodes()[space.inputs[0]].source == std::vector{strafe});
   CHECK(compiled->GetNodes()[space.inputs[1]].source == std::vector{wave});
   CHECK(compiled->GetNodes()[space.inputs[2]].source == std::vector{walk});
   CHECK(compiled->GetPoseBufferCount() == 1);
}


TEST_CASE("A blend space records which samples are left out of synchronisation", "[animation][graph][blendspace][sync]") {
   AnimationGraphFixture fixture;

   SECTION("One dimension: by index once sorted") {
      const pk::NodeId once = fixture.AddPlayClip(s_WalkId, 1.0f, false);
      const pk::NodeId blendSpace = fixture.AddBlendSpace1D({{once, 2.0f}, {fixture.AddPlayClip(s_StrafeId), -1.0f}, {fixture.AddPlayClip(s_WalkId), 0.5f}}, 0.0f, true);
      fixture.UnsynchroniseSample(blendSpace, 0);
      fixture.LinkToOutput(blendSpace);
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
      const pk::AnimationBlendSpace& space = compiled->GetBlendSpaces()[root.blendSpace];
      CHECK(space.unsynchronised == std::vector<uint32_t>{2});
      CHECK(compiled->GetNodes()[space.inputs[2]].source == std::vector{once});
      CHECK_FALSE(space.IsSynchronised(2));
      CHECK(space.IsSynchronised(0));
      // The clip that plays once is not in the group, so the group still loops.
      CHECK(root.isLooping);
   }

   SECTION("Two dimensions: as authored") {
      const pk::NodeId blendSpace = fixture.AddBlendSpace2D({{fixture.AddPlayClip(s_WalkId), {1.0f, 0.0f}}, {fixture.AddPlayClip(s_WaveId), {0.0f, 0.0f}}, {fixture.AddPlayClip(s_StrafeId), {0.0f, 1.0f}}}, 0.0f, 0.0f, true);
      fixture.UnsynchroniseSample(blendSpace, 1);
      fixture.LinkToOutput(blendSpace);
      std::vector<pk::Diagnostic> diagnostics;
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      CHECK(compiled->GetBlendSpaces()[0].unsynchronised == std::vector<uint32_t>{1});
   }
}


TEST_CASE("Compiled animation graphs check their blend spaces' unsynchronised samples", "[animation][graph][blendspace][sync]") {
   const auto makeGraph = [](std::vector<uint32_t> unsynchronised) {
      pk::AnimationBlendSpace blendSpace = MakeTwoPoseBlendSpace(0, 1);
      blendSpace.unsynchronised = std::move(unsynchronised);
      return pk::CompiledAnimationGraph({{.clip = 0, .value = 0}, {.clip = 0, .value = 0}, MakeBlendNode(0, 0)}, 2, {s_WalkId}, {}, {1.0f}, {}, {}, {std::move(blendSpace)});
   };
   CHECK_NOTHROW(makeGraph({}));
   CHECK_NOTHROW(makeGraph({0, 1}));
   CHECK_THROWS_AS(makeGraph({2}), std::invalid_argument);
   CHECK_THROWS_AS(makeGraph({1, 0}), std::invalid_argument);
   CHECK_THROWS_AS(makeGraph({1, 1}), std::invalid_argument);
}


TEST_CASE("A sample left out of synchronisation keeps its own time, and does not set the group's pace", "[animation][graph][blendspace][sync]") {
   // An "idle" (the two-second walk) at 0 left out, and the one-second strafe at 1, half and
   // half. With both synchronised, both would go at 0.75 clips a second.
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.5f, true);
   fixture.UnsynchroniseSample(blend, 0);
   fixture.LinkToOutput(blend);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   const uint32_t root = compiled->GetRoot();
   const uint32_t idle = GetBlendInputs(*compiled, compiled->GetNodes()[root])[0];

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // The strafe alone sets the pace, a clip a second, so half a second takes the group to 0.5. The
   // idle goes at its own 0.5 clips a second, to 0.25, where its joint is at x = 1 (at the
   // group's time it would be at 2).
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 1.0f + 0.5f * 10.0f, s_Tolerance));
   const std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   REQUIRE(states[root].time.has_value());
   CHECK_THAT(*states[root].time, WithinAbs(0.5f, s_Tolerance));
   REQUIRE(states[idle].time.has_value());
   CHECK_THAT(*states[idle].time, WithinAbs(0.25f, s_Tolerance));
   // Its root motion is still mixed: half a second of each, 0.5 forwards and 0.5 sideways.
   CHECK_THAT(rtm::vector_length3(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
}


TEST_CASE("A sample left out of synchronisation never leads", "[animation][graph][blendspace][sync]") {
   // The idle (the walk) at 0 outweighs the strafe at 1, but is left out, so when synchronisation
   // is turned on the group starts from the strafe's time.
   AnimationGraphFixture fixture;
   const pk::NodeId blend = fixture.AddBlend(fixture.AddPlayClip(s_WalkId), fixture.AddPlayClip(s_StrafeId), 0.25f);
   fixture.UnsynchroniseSample(blend, 0);
   const pk::NodeId sync = fixture.AddBoolInput("sync", false);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {sync, std::string(pk::GraphInputNodePin)}, {blend, "isSynchronised"}));
   fixture.LinkToOutput(blend);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   const uint32_t root = compiled->GetRoot();
   const uint32_t idle = GetBlendInputs(*compiled, compiled->GetNodes()[root])[0];

   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   pk::AnimationGraphInstance instance(*compiled);

   // Unsynchronised, half a second takes the idle to 0.25 and the strafe to 0.5.
   instance.Update(clips, 0.5f);
   REQUIRE(instance.SetInput("sync", true));
   instance.Update(clips, 0.0f);
   std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   REQUIRE(states[root].time.has_value());
   CHECK_THAT(*states[root].time, WithinAbs(0.5f, s_Tolerance));
   REQUIRE(states[idle].time.has_value());
   CHECK_THAT(*states[idle].time, WithinAbs(0.25f, s_Tolerance));

   // A quarter of a second more: the group at the strafe's pace, the idle at its own.
   instance.Update(clips, 0.25f);
   states = instance.InspectNodes();
   CHECK_THAT(*states[root].time, WithinAbs(0.75f, s_Tolerance));
   CHECK_THAT(*states[idle].time, WithinAbs(0.375f, s_Tolerance));
}


TEST_CASE("Blend spaces with no samples, samples in one place, or samples not linked do not compile", "[animation][graph][blendspace]") {
   AnimationGraphFixture fixture;

   SECTION("No samples") {
      const pk::NodeId blendSpace = fixture.AddBlendSpace1D({}, 0.0f);
      fixture.LinkToOutput(blendSpace);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, blendSpace));
   }

   SECTION("Two samples in one place") {
      const pk::NodeId blendSpace = fixture.AddBlendSpace2D({{fixture.AddPlayClip(s_WalkId), {1.0f, 2.0f}}, {fixture.AddPlayClip(s_StrafeId), {0.0f, 2.0f}}, {fixture.AddPlayClip(s_WaveId), {1.0f, 2.0f}}}, 0.0f, 0.0f);
      fixture.LinkToOutput(blendSpace);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, blendSpace));
   }

   SECTION("A sample not linked") {
      const pk::NodeId blendSpace = fixture.AddBlendSpace1D({{fixture.AddPlayClip(s_WalkId), 0.0f}}, 0.0f);
      std::any_cast<pk::BlendSpace1DNode&>(fixture.graph.FindNode(blendSpace)->properties).Samples.push_back({.X = 1.0f});
      fixture.LinkToOutput(blendSpace);
      std::vector<pk::Diagnostic> diagnostics;
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
      CHECK(HasDiagnosticAt(diagnostics, pk::DiagnosticSeverity::Error, blendSpace));
      const auto unlinked = std::ranges::find(diagnostics, std::string("samples.1"), &pk::Diagnostic::pin);
      CHECK(unlinked != diagnostics.end());
   }
}


TEST_CASE("A Blend Space 1D mixes the two samples either side of X", "[animation][graph][blendspace]") {
   AnimationGraphFixture fixture;
   const bool isSynchronised = GENERATE(false, true);
   const pk::NodeId blendSpace = fixture.AddBlendSpace1D({{fixture.AddPlayClip(s_WalkId), 0.0f}, {fixture.AddPlayClip(s_StrafeId), 2.0f}}, 0.0f, isSynchronised);
   const pk::NodeId x = fixture.AddInput("x", 1.0f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {x, std::string(pk::GraphInputNodePin)}, {blendSpace, "x"}));
   fixture.LinkToOutput(blendSpace);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const pk::Clip strafe = MakeStrafeClip();
   const std::array<const pk::Clip*, 2> clips = {&walk, &strafe};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // Halfway between the samples: the same as the tests of a blend of two poses at a half.
   instance.Update(clips, 0.5f);
   instance.EvaluatePose(clips, skeleton, pose);
   if (isSynchronised) {
      CHECK_THAT(GetX(pose[0]), WithinAbs(0.5f * 1.5f + 0.5f * 10.0f, s_Tolerance));
      CHECK_THAT(rtm::vector_length3(instance.GetRootMotion().translation), WithinAbs(0.5f * 0.75f + 0.5f * 0.375f, s_Tolerance));
   } else {
      CHECK_THAT(GetX(pose[0]), WithinAbs(5.5f, s_Tolerance));
      CHECK_THAT(rtm::vector_length3(instance.GetRootMotion().translation), WithinAbs(0.5f, s_Tolerance));
   }

   std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   REQUIRE(states.size() == 3);
   CHECK(states[2].point == std::array{1.0f, 0.0f});
   CHECK(states[2].isSynchronised == isSynchronised);
   CHECK_FALSE(states[2].blendWeight.has_value());
   CHECK_THAT(states[0].weight, WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(states[1].weight, WithinAbs(0.5f, s_Tolerance));

   // Before the first sample, only the walk plays; the strafe keeps its time.
   CHECK(instance.SetInput("x", -3.0f));
   const float strafeTime = *instance.InspectNodes()[1].time;
   instance.Update(clips, 0.25f);
   states = instance.InspectNodes();
   CHECK(states[0].weight == 1.0f);
   CHECK(states[1].weight == 0.0f);
   CHECK(*states[1].time == strafeTime);
   CHECK_THAT(rtm::vector_get_z(instance.GetRootMotion().translation), WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(rtm::vector_get_x(instance.GetRootMotion().translation), WithinAbs(0.0f, s_Tolerance));
}


TEST_CASE("A Blend Space 2D mixes the corners of the triangle around its point", "[animation][graph][blendspace]") {
   // Three poses of the walk, its joint at x = 0, 2 and 4, at the corners of a right triangle.
   AnimationGraphFixture fixture;
   const pk::NodeId blendSpace = fixture.AddBlendSpace2D({{fixture.AddSampleClip(s_WalkId, 0.0f), {0.0f, 0.0f}}, {fixture.AddSampleClip(s_WalkId, 0.5f), {1.0f, 0.0f}}, {fixture.AddSampleClip(s_WalkId, 1.0f), {0.0f, 1.0f}}}, 0.25f, 0.25f);
   const pk::NodeId y = fixture.AddInput("y", 0.25f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {y, std::string(pk::GraphInputNodePin)}, {blendSpace, "y"}));
   fixture.LinkToOutput(blendSpace);
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetBlendSpaces().size() == 1);
   CHECK(compiled->GetBlendSpaces()[0].IsTwoDimensional());
   CHECK(compiled->GetBlendSpaces()[0].triangulation.triangles.size() == 1);

   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Clip walk = MakeClip();
   const std::array<const pk::Clip*, 1> clips = {&walk};
   std::array<rtm::vqvf, 1> pose{};
   pk::AnimationGraphInstance instance(*compiled);

   // At (0.25, 0.25), half of the first corner and a quarter of each of the others.
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.25f * 2.0f + 0.25f * 4.0f, s_Tolerance));
   const std::vector<pk::AnimationNodeState> states = instance.InspectNodes();
   CHECK_THAT(states[0].weight, WithinAbs(0.5f, s_Tolerance));
   CHECK_THAT(states[1].weight, WithinAbs(0.25f, s_Tolerance));
   CHECK_THAT(states[2].weight, WithinAbs(0.25f, s_Tolerance));
   CHECK(states[3].point == std::array{0.25f, 0.25f});

   // Below the triangle, at (0.25, -1): moved up onto its bottom edge, a quarter of the way from
   // the first corner to the second.
   CHECK(instance.SetInput("y", -1.0f));
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose);
   CHECK_THAT(GetX(pose[0]), WithinAbs(0.25f * 2.0f, s_Tolerance));
}


TEST_CASE("Compiled animation graphs check their blend spaces", "[animation][graph][blendspace]") {
   const pk::AnimationGraphNode leaf{.kind = pk::AnimationNodeKind::SampleClip, .clip = 0, .value = 0};
   const pk::AnimationGraphNode blendSpace{.kind = pk::AnimationNodeKind::BlendSpace, .value = 0, .sync = 0, .blendSpace = 0};
   const auto make = [&](std::vector<pk::AnimationBlendSpace> blendSpaces, std::vector<pk::AnimationGraphNode> nodes = {}) {
      if (nodes.empty()) {
         nodes = {leaf, leaf, blendSpace};
      }
      const auto root = static_cast<uint32_t>(nodes.size() - 1);
      return pk::CompiledAnimationGraph(std::move(nodes), root, {s_WalkId}, {}, {0.0f}, {}, {}, std::move(blendSpaces));
   };
   CHECK_NOTHROW(make({{.inputs = {0, 1}, .positions = {0.0f, 1.0f}}}));
   CHECK_THROWS_AS(make({}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {}, .positions = {}}}, {leaf, blendSpace}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 1}, .positions = {1.0f, 0.0f}}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 1}, .positions = {0.0f}}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 0}, .positions = {0.0f, 1.0f}}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 2}, .positions = {0.0f, 1.0f}}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 1}, .points = {{0.0f, 0.0f}, {0.0f, 0.0f}}}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0, 1}, .points = {{0.0f, 0.0f}, {1.0f, 0.0f}}, .y = 5}}), std::invalid_argument);
   CHECK_THROWS_AS(make({{.inputs = {0}, .positions = {0.0f}}, {.inputs = {1}, .positions = {0.0f}}}, {leaf, leaf, blendSpace, pk::AnimationGraphNode{.kind = pk::AnimationNodeKind::BlendSpace, .value = 0, .sync = 0, .blendSpace = 0}}), std::invalid_argument);
}


TEST_CASE("An animation graph saves the skeleton it is authored against", "[animation][graph]") {
   AnimationGraphFixture fixture;
   const pk::GraphKindDescription* kind = fixture.registry.FindGraphKind(pk::AnimationGraphKind);
   REQUIRE(kind != nullptr);
   REQUIRE(kind->FindGraphField("skeleton") != nullptr);

   // A graph that has never had its properties set saves none, and loads with none.
   std::vector<pk::Diagnostic> diagnostics;
   const std::string plain = pk::SerializeGraph(fixture.graph, fixture.registry);
   CHECK(plain.find("\"properties\": {\n    \"skeleton\"") == std::string::npos);
   CHECK_FALSE(pk::DeserializeGraph(plain, fixture.registry, diagnostics).GetProperties().has_value());
   CHECK(diagnostics.empty());

   const pk::AssetId skeleton{.High = 7, .Low = 8};
   fixture.graph.GetProperties() = pk::AnimationGraphProperties{.Skeleton = skeleton};
   const std::string text = pk::SerializeGraph(fixture.graph, fixture.registry);
   const pk::Graph loaded = pk::DeserializeGraph(text, fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   const auto* properties = std::any_cast<pk::AnimationGraphProperties>(&loaded.GetProperties());
   REQUIRE(properties != nullptr);
   CHECK(properties->Skeleton == skeleton);
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == text);

   // The compiled graph does not need it.
   CHECK(pk::CompileAnimationGraph(loaded, fixture.registry, diagnostics).has_value() == pk::CompileAnimationGraph(fixture.graph, fixture.registry, diagnostics).has_value());
}


TEST_CASE("IK nodes' joint fields are hinted as naming joints", "[animation][graph][ik]") {
   pk::NodeRegistry registry;
   pk::RegisterAnimationNodes(registry);
   for (const auto& [type, fields] : {std::pair{pk::TwoBoneIKNodeType, std::array<std::string_view, 2>{"endJoint", "middleJoint"}}, std::pair{pk::AimIKNodeType, std::array<std::string_view, 2>{"firstJoint", "lastJoint"}}, std::pair{pk::FabrikNodeType, std::array<std::string_view, 2>{"firstJoint", "lastJoint"}}}) {
      const pk::NodeDescription* description = registry.FindNode(type);
      REQUIRE(description != nullptr);
      for (const std::string_view name : fields) {
         const auto field = std::ranges::find(description->fields, name, &pk::FieldDescription::name);
         REQUIRE(field != description->fields.end());
         CHECK(field->settings.hint == pk::FieldHint::Joint);
      }
   }
}


TEST_CASE("A Curve node gives a weight this update's value, and any other Float input the last's", "[animation][graph][curves]") {
   // A clip whose curve is its normalized time, and one without it.
   const pk::Clip walk = pk::ReplaceCurves(MakeClip(), {{.name = "Reach", .values = {0.0f, 0.5f, 1.0f}}});
   const pk::Clip strafe = MakeStrafeClip();
   const pk::Skeleton skeleton = MakeSkeleton();
   std::array<rtm::vqvf, 1> pose{};
   AnimationGraphFixture fixture;
   std::vector<pk::Diagnostic> diagnostics;
   const pk::NodeId time = fixture.AddInput("time", 0.5f);
   const pk::NodeId base = fixture.AddSampleClip(s_WalkId, 0.0f);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {time, std::string(pk::GraphInputNodePin)}, {base, "time"}));
   const pk::NodeId curve = pk::CreateNode(fixture.graph, fixture.registry, pk::CurveNodeType);
   std::any_cast<pk::CurveNode&>(fixture.graph.FindNode(curve)->properties).Name = "Reach";

   SECTION("A layer's weight and its clip's time") {
      const pk::NodeId layer = fixture.AddSampleClip(s_StrafeId, 0.0f);
      const std::array mask = {1.0f};
      const std::array<std::span<const float>, 1> masks = {mask};
      const pk::NodeId blend = fixture.AddLayeredBlend(base, layer, 1.0f, s_MaskId);
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {blend, "weight"}));
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {layer, "time"}));
      fixture.LinkToOutput(blend);
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      CHECK(diagnostics.empty());
      // The base's curve for the weight, and the whole pose's for the time.
      CHECK(compiled->GetCurveSlots().size() == 2);

      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : compiled->GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : &strafe);
      }
      const auto play = [&](pk::AnimationGraphInstance& instance) {
         instance.Update(clips, 0.0f);
         instance.EvaluatePose(clips, skeleton, pose, masks);
         const std::vector<pk::AnimationNodeState> nodes = instance.InspectNodes();
         return std::array{nodes[compiled->GetRoot()].blendWeight.value(), nodes[compiled->GetNodes()[compiled->GetRoot()].inputs[1]].time.value()};
      };
      pk::AnimationGraphInstance instance(*compiled);
      // The values are exact: the curve is sampled on its frames. No pose has been made yet, so
      // the time starts at 0.
      CHECK(play(instance) == std::array{0.5f, 0.0f});
      REQUIRE(instance.SetInput("time", 1.0f));
      CHECK(play(instance) == std::array{1.0f, 0.5f});

      // An instance of the graph compiled again carries on from the same pose.
      pk::AnimationGraphInstance next(*compiled);
      next.CarryOver(instance);
      CHECK(play(next) == std::array{1.0f, 1.0f});

      // A pose without the curve gives 0.
      clips.assign(clips.size(), &strafe);
      CHECK(play(instance)[0] == 0.0f);
   }

   SECTION("An additive's weight, from a blend beneath it") {
      const pk::Clip lean = pk::MakeAdditiveClip(strafe, std::vector<rtm::vqvf>{rtm::vqv_identity()});
      const pk::NodeId blend = fixture.AddBlend(base, fixture.AddSampleClip(s_StrafeId, 0.0f), 0.25f);
      const pk::NodeId additive = fixture.AddAdditive(blend, fixture.AddSampleClip(s_WaveId, 0.0f), 0.0f);
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {additive, "weight"}));
      fixture.LinkToOutput(additive);
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : compiled->GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : id == s_StrafeId ? &strafe
                                                                   : &lean);
      }
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.0f);
      CHECK_THAT(instance.InspectNodes()[compiled->GetRoot()].blendWeight.value(), WithinAbs(0.375f, s_Tolerance));
   }

   SECTION("A One Shot's weight") {
      const pk::NodeId shot = fixture.AddOneShot(base, fixture.AddPlayClip(s_StrafeId), fixture.AddTriggerInput("go"), {.BlendInDuration = 0.0f, .BlendOutDuration = 0.0f});
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {shot, "weight"}));
      fixture.LinkToOutput(shot);
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : compiled->GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : &strafe);
      }
      pk::AnimationGraphInstance instance(*compiled);
      REQUIRE(instance.SetInput("go", true));
      instance.Update(clips, 0.1f);
      CHECK_THAT(instance.InspectNodes()[compiled->GetRoot()].blendWeight.value(), WithinAbs(0.5f, s_Tolerance));
   }

   SECTION("It must name a curve") {
      std::any_cast<pk::CurveNode&>(fixture.graph.FindNode(curve)->properties).Name.clear();
      const pk::NodeId clip = fixture.AddPlayClip(s_WalkId);
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {clip, "speed"}));
      fixture.LinkToOutput(clip);
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   }

   SECTION("It cannot feed a Bool") {
      const pk::NodeId clip = fixture.AddPlayClip(s_WalkId);
      REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {clip, "isMirrored"}));
      fixture.LinkToOutput(clip);
      CHECK_FALSE(fixture.Compile(diagnostics).has_value());
   }
}


TEST_CASE("Curves are blended with the poses they came with", "[animation][graph][curves]") {
   const pk::Clip walk = pk::ReplaceCurves(MakeClip(), {{.name = "LeftFootPlant", .values = {0.0f, 1.0f, 0.0f}}});
   pk::Clip strafe = pk::ReplaceCurves(MakeStrafeClip(), {{.name = "Smile", .values = {0.5f}}});
   const pk::Skeleton skeleton = MakeSkeleton();
   std::array<rtm::vqvf, 1> pose{};
   AnimationGraphFixture fixture;
   std::vector<pk::Diagnostic> diagnostics;
   const auto evaluate = [&](const pk::NodeId root, const std::span<const std::span<const float>> masks = {}) {
      fixture.LinkToOutput(root);
      const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile(diagnostics);
      REQUIRE(compiled.has_value());
      std::vector<const pk::Clip*> clips;
      for (const pk::AssetId id : compiled->GetClips()) {
         clips.push_back(id == s_WalkId ? &walk : &strafe);
      }
      pk::AnimationGraphInstance instance(*compiled);
      instance.Update(clips, 0.0f);
      instance.EvaluatePose(clips, skeleton, pose, masks);
      return pk::CurveValues(instance.GetCurves().begin(), instance.GetCurves().end());
   };
   // The walk at its middle frame, where its foot is planted.
   const pk::NodeId base = fixture.AddSampleClip(s_WalkId, 0.5f);
   const pk::NodeId other = fixture.AddSampleClip(s_StrafeId, 0.0f);

   SECTION("In a blend space, by its weights") {
      const pk::CurveValues curves = evaluate(fixture.AddBlend(base, other, 0.25f));
      REQUIRE(curves.size() == 2);
      CHECK_THAT(pk::FindCurveValue(curves, "LeftFootPlant").value(), WithinAbs(0.75f, s_Tolerance));
      CHECK_THAT(pk::FindCurveValue(curves, "Smile").value(), WithinAbs(0.125f, s_Tolerance));
   }

   SECTION("In a layer over the whole body, by its weight") {
      const pk::CurveValues curves = evaluate(fixture.AddLayeredBlend(base, other, 0.5f));
      CHECK_THAT(pk::FindCurveValue(curves, "LeftFootPlant").value(), WithinAbs(0.5f, s_Tolerance));
      CHECK_THAT(pk::FindCurveValue(curves, "Smile").value(), WithinAbs(0.25f, s_Tolerance));
   }

   SECTION("In a layer over part of it, not at all") {
      const std::array mask = {1.0f};
      const std::array<std::span<const float>, 1> masks = {mask};
      const pk::CurveValues curves = evaluate(fixture.AddLayeredBlend(base, other, 1.0f, s_MaskId), masks);
      CHECK(curves == pk::CurveValues{{.name = "LeftFootPlant", .value = 1.0f}});
   }

   SECTION("In an additive pose, added") {
      strafe = pk::MakeAdditiveClip(strafe, std::vector<rtm::vqvf>{rtm::vqv_identity()});
      const pk::CurveValues curves = evaluate(fixture.AddAdditive(base, other, 1.0f));
      CHECK(curves == pk::CurveValues{{.name = "LeftFootPlant", .value = 1.0f}, {.name = "Smile", .value = 0.5f}});
   }

   SECTION("In a mirrored clip, on the other foot") {
      std::any_cast<pk::SampleClipNode&>(fixture.graph.FindNode(base)->properties).IsMirrored = true;
      CHECK(evaluate(base) == pk::CurveValues{{.name = "RightFootPlant", .value = 1.0f}});
   }
}
