#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationGraphInstance.h"
#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Curves.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Graph/Graph.h"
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
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const pk::AssetId s_ClipId{.High = 1, .Low = 1};

// Where the hand is at rest, and a target within reach of the shoulder, in model space.
const rtm::vector4f s_RestHand = rtm::vector_set(1.2f, 1.0f, 0.0f);
const rtm::vector4f s_Target = rtm::vector_set(0.3f, 2.2f, 0.5f);


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// A root, and an arm hanging from it with its shoulder at (0, 1, 0), bent at the elbow, both
// bones 1 long. handName names the last joint, to make skeletons the IK node's chain is not on.
pk::Skeleton
MakeArmSkeleton(const std::string& handName = "Hand") {
   return pk::Skeleton({"Root", "Shoulder", "Elbow", handName}, {pk::NoParent, 0, 1, 2}, {Translation(0.0f, 1.0f, 0.0f), Translation(0.0f, 0.0f, 0.0f), Translation(0.6f, 0.8f, 0.0f), Translation(0.6f, -0.8f, 0.0f)});
}


// The targets an evaluation is given: one target input at s_Target, with the rotation given.
std::vector<std::optional<rtm::vqvf>>
MakeTargets(const rtm::quatf& rotation = rtm::quat_identity()) {
   return {rtm::vqv_set(rotation, s_Target, rtm::vector_set(1.0f))};
}


struct IKGraphFixture {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   pk::NodeId output = pk::NodeId::Invalid;

   IKGraphFixture() {
      pk::RegisterAnimationNodes(registry);
      output = pk::CreateNode(graph, registry, pk::OutputPoseNodeType);
   }

   // A Sample Clip, which, given no clip, poses the skeleton at rest.
   pk::NodeId AddRestPose() {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::SampleClipNodeType);
      std::any_cast<pk::SampleClipNode&>(graph.FindNode(node)->properties) = {.Clip = s_ClipId, .Time = 0.0f};
      return node;
   }

   // A graph input of the type, declared if it is not yet, and a node reading it.
   pk::NodeId AddInputNode(const std::string& name, const std::string_view type) {
      if (graph.FindInput(name) == nullptr) {
         graph.AddInput(pk::CreateGraphInput(registry, name, type));
      }
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
      std::any_cast<pk::GraphInputNode&>(graph.FindNode(node)->properties).Input = name;
      return node;
   }

   // A Target Transform reading the target input of the name.
   pk::NodeId AddTargetTransform(const std::string& name) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::TargetTransformNodeType);
      REQUIRE(pk::CreateLink(graph, registry, {AddInputNode(name, pk::TargetPinType), std::string(pk::GraphInputNodePin)}, {node, "target"}));
      return node;
   }

   // A Two-Bone IK of the hand over input, reaching for the position of the target input "hand"
   // if isTargeted, or else for the point written on the node.
   pk::NodeId AddTwoBoneIK(const pk::NodeId input, const float weight, const bool isTargeted = true) {
      const pk::NodeId node = pk::CreateNode(graph, registry, pk::TwoBoneIKNodeType);
      std::any_cast<pk::TwoBoneIKNode&>(graph.FindNode(node)->properties) = {.EndJoint = "Hand", .Weight = weight};
      REQUIRE(pk::CreateLink(graph, registry, {input, "pose"}, {node, "input"}));
      if (isTargeted) {
         REQUIRE(pk::CreateLink(graph, registry, {AddTargetTransform("hand"), "position"}, {node, "target"}));
      }
      return node;
   }

   void LinkToOutput(const pk::NodeId node) {
      REQUIRE(pk::CreateLink(graph, registry, {node, "pose"}, {output, "pose"}));
   }

   std::optional<pk::CompiledAnimationGraph> Compile() const {
      std::vector<pk::Diagnostic> diagnostics;
      return pk::CompileAnimationGraph(graph, registry, diagnostics);
   }
};


// Evaluates the graph once, its one clip missing, and returns the hand's model space transform.
rtm::vqvf
EvaluateHandTransform(pk::AnimationGraphInstance& instance, const pk::Skeleton& skeleton, const pk::AnimationIKInputs& ik) {
   const std::array<const pk::Clip*, 1> clips = {nullptr};
   std::array<rtm::vqvf, 4> pose{};
   std::array<rtm::vqvf, 4> model{};
   instance.Update(clips, 0.0f);
   instance.EvaluatePose(clips, skeleton, pose, {}, ik);
   pk::LocalToModel(skeleton, pose, model);
   return model[3];
}


rtm::vector4f
EvaluateHand(pk::AnimationGraphInstance& instance, const pk::Skeleton& skeleton, const pk::AnimationIKInputs& ik) {
   return EvaluateHandTransform(instance, skeleton, ik).translation;
}

}


TEST_CASE("IK nodes compile to an IK node with its joints, solver settings and value slots", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   fixture.LinkToOutput(fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f));
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());

   const pk::AnimationGraphNode& root = compiled->GetNodes()[compiled->GetRoot()];
   CHECK(root.kind == pk::AnimationNodeKind::IK);
   REQUIRE(compiled->GetIKs().size() == 1);
   const pk::AnimationIK& ik = compiled->GetIKs()[root.ik];
   CHECK(ik.solver == pk::IKSolverKind::TwoBone);
   CHECK(ik.joints == std::vector<std::string>{"Hand"});
   REQUIRE(compiled->GetTargetInputs().size() == 1);
   CHECK(compiled->GetTargetInputs()[0] == "hand");
   CHECK(compiled->FindTargetInput("hand") == 0u);
   // The position is the Target Transform's output; the rotation and pole are not linked.
   REQUIRE(compiled->GetTargetTransforms().size() == 1);
   const pk::AnimationTargetTransform& transform = compiled->GetTargetTransforms()[0];
   CHECK(transform.target == 0);
   CHECK(ik.position == pk::AnimationIKValue{.slot = transform.position, .target = 0});
   CHECK(ik.rotation.slot == pk::NoValueSlot);
   CHECK(ik.pole.slot == pk::NoValueSlot);
   // The outputs are slots among the constants: three for the position, four for the rotation.
   CHECK(transform.position >= compiled->GetInputs().size());
   CHECK(transform.rotation + 4 <= compiled->GetValueCount());
}


TEST_CASE("Aim IK with no first joint turns the last joint alone", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId aim = pk::CreateNode(fixture.graph, fixture.registry, pk::AimIKNodeType);
   std::any_cast<pk::AimIKNode&>(fixture.graph.FindNode(aim)->properties) = {.Target = s_Target, .LastJoint = "Hand", .MaxAngle = 2.0f};
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddRestPose(), "pose"}, {aim, "input"}));
   fixture.LinkToOutput(aim);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetIKs().size() == 1);
   const pk::AnimationIK& ik = compiled->GetIKs()[0];
   CHECK(ik.solver == pk::IKSolverKind::Aim);
   CHECK(ik.joints == std::vector<std::string>{"Hand", "Hand"});
   CHECK(ik.maxAngle == 2.0f);

   // The hand stays where the arm holds it, and turns its Z to the target.
   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   pk::AnimationGraphInstance instance(*compiled);
   const rtm::vqvf hand = EvaluateHandTransform(instance, skeleton, {.chains = chains});
   CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::Solved);
   CHECK(rtm::vector_distance3(hand.translation, s_RestHand) < 1e-5f);
   const rtm::vector4f look = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), hand.rotation);
   CHECK(rtm::vector_distance3(look, rtm::vector_normalize3(rtm::vector_sub(s_Target, s_RestHand))) < 1e-4f);
}


TEST_CASE("An IK node with no target linked reaches for the point written on it", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   std::any_cast<pk::TwoBoneIKNode&>(fixture.graph.FindNode(ik)->properties).Target = s_Target;
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetTargetTransforms().empty());
   CHECK(compiled->GetIKs()[0].position.target == pk::NoTarget);

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains}), s_Target) < 1e-3f);
   CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::Solved);
}


TEST_CASE("An IK node reaches for a Vector3 graph input, at its default or as set", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   const pk::NodeId point = fixture.AddInputNode("point", pk::GetFieldTypeName(pk::FieldType::Vector3));
   fixture.graph.FindInput("point")->defaultValue = rtm::vector4f(s_Target);
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {point, std::string(pk::GraphInputNodePin)}, {ik, "target"}));
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetVectorInputs().size() == 1);
   const pk::AnimationVectorInput& input = compiled->GetVectorInputs()[0];
   CHECK(input.name == "point");
   CHECK(input.type == pk::AnimationVectorType::Vector3);
   CHECK(input.slot == compiled->GetInputs().size());
   CHECK(compiled->GetIKs()[0].position.slot == input.slot);

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains}), s_Target) < 1e-3f);

   const rtm::vector4f other = rtm::vector_set(1.0f, 2.0f, -0.5f);
   CHECK(instance.SetVector3Input("point", other));
   CHECK_FALSE(instance.SetQuaternionInput("point", rtm::quat_identity()));
   CHECK_FALSE(instance.SetVector3Input("missing", other));
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains}), other) < 1e-3f);
}


TEST_CASE("Two-Bone IK turns the hand to a linked target rotation", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   const pk::NodeId target = fixture.AddTargetTransform("hand");
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {target, "position"}, {ik, "target"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {target, "rotation"}, {ik, "targetRotation"}));
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   const pk::AnimationTargetTransform& transform = compiled->GetTargetTransforms()[0];
   CHECK(compiled->GetIKs()[0].rotation == pk::AnimationIKValue{.slot = transform.rotation, .target = 0});

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   const rtm::quatf grip = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(1.0f, 2.0f, 3.0f)), 1.1f);
   pk::AnimationGraphInstance instance(*compiled);
   const rtm::vqvf hand = EvaluateHandTransform(instance, skeleton, {.chains = chains, .targets = MakeTargets(grip)});
   CHECK(rtm::vector_distance3(hand.translation, s_Target) < 1e-3f);
   CHECK(std::abs(rtm::quat_dot(hand.rotation, grip)) > 0.9999f);
}


TEST_CASE("Two-Bone IK turns the hand to its target rotation by the rotation weight, which a graph input can set", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   const pk::NodeId target = fixture.AddTargetTransform("hand");
   const pk::NodeId palm = fixture.AddInputNode("palm", pk::GetFieldTypeName(pk::FieldType::Float));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {target, "position"}, {ik, "target"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {target, "rotation"}, {ik, "targetRotation"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {palm, std::string(pk::GraphInputNodePin)}, {ik, "rotationWeight"}));
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   const auto input = std::ranges::find(compiled->GetInputs(), "palm", &pk::AnimationGraphInput::name);
   REQUIRE(input != compiled->GetInputs().end());
   CHECK(compiled->GetIKs()[0].targetRotationWeight == static_cast<uint32_t>(input - compiled->GetInputs().begin()));

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   const rtm::quatf grip = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(1.0f, 2.0f, 3.0f)), 1.1f);
   const std::vector<std::optional<rtm::vqvf>> targets = MakeTargets(grip);
   pk::AnimationGraphInstance instance(*compiled);

   // At 0 the hand is placed by position alone, keeping its turn relative to the forearm.
   CHECK(instance.SetInput("palm", 0.0f));
   const rtm::vqvf placed = EvaluateHandTransform(instance, skeleton, {.chains = chains, .targets = targets});
   CHECK(rtm::vector_distance3(placed.translation, s_Target) < 1e-3f);
   CHECK(std::abs(rtm::quat_dot(placed.rotation, grip)) < 0.999f);

   // At 1 it takes the target's rotation too; the position is the same either way.
   CHECK(instance.SetInput("palm", 1.0f));
   const rtm::vqvf turned = EvaluateHandTransform(instance, skeleton, {.chains = chains, .targets = targets});
   CHECK(rtm::vector_distance3(turned.translation, s_Target) < 1e-3f);
   CHECK(std::abs(rtm::quat_dot(turned.rotation, grip)) > 0.9999f);
}


TEST_CASE("An IK node solves after the pose beneath it, by its weight", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f);
   fixture.LinkToOutput(ik);
   std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   const std::vector<std::optional<rtm::vqvf>> targets = MakeTargets();
   pk::AnimationGraphInstance instance(*compiled);

   const rtm::vector4f hand = EvaluateHand(instance, skeleton, {.chains = chains, .targets = targets});
   CHECK(rtm::vector_distance3(hand, s_Target) < 1e-3f);
   REQUIRE(instance.GetIKStates().size() == 1);
   const pk::AnimationIKState& state = instance.GetIKStates()[0];
   CHECK(state.status == pk::IKNodeStatus::Solved);
   CHECK(state.isReached);
   CHECK_THAT(state.target[1], WithinAbs(2.2f, 1e-5f));
   CHECK_FALSE(state.pole.has_value());
   // Tools see the node's state too.
   const std::vector<pk::AnimationNodeState> nodes = instance.InspectNodes();
   REQUIRE(nodes[compiled->GetRoot()].ik.has_value());
   CHECK(nodes[compiled->GetRoot()].ik->status == pk::IKNodeStatus::Solved);

   // At half weight the hand is on its way, off the straight line between rest and target, as
   // the joints' rotations are blended rather than the hand's position.
   std::any_cast<pk::TwoBoneIKNode&>(fixture.graph.FindNode(ik)->properties).Weight = 0.5f;
   compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   pk::AnimationGraphInstance halfway(*compiled);
   const rtm::vector4f half = EvaluateHand(halfway, skeleton, {.chains = chains, .targets = targets});
   CHECK(rtm::vector_distance3(half, s_Target) > 0.1f);
   CHECK(rtm::vector_distance3(half, s_RestHand) > 0.1f);
   // The state reports the solve itself, at full weight, which did reach: the weight is the
   // graph's choice, not a failure of the solver.
   CHECK(halfway.GetIKStates()[0].isReached);
}


TEST_CASE("An IK node with no target, no chain or no weight passes its pose through", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f);
   fixture.LinkToOutput(ik);
   std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   const std::vector<std::optional<rtm::vqvf>> targets = MakeTargets();

   SECTION("No entity for the target") {
      pk::AnimationGraphInstance instance(*compiled);
      const std::vector<std::optional<rtm::vqvf>> none = {std::nullopt};
      CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains, .targets = none}), s_RestHand) < 1e-5f);
      CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::NoTargetValue);
      // Nor once it had one and lost it: the last position is not reached for.
      EvaluateHand(instance, skeleton, {.chains = chains, .targets = targets});
      CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains, .targets = none}), s_RestHand) < 1e-5f);
   }
   SECTION("No chain on the skeleton") {
      const pk::Skeleton other = MakeArmSkeleton("Wrist");
      const std::vector<pk::ResolvedIKChain> unresolved = pk::ResolveIKChains(compiled->GetIKs(), other);
      pk::AnimationGraphInstance instance(*compiled);
      CHECK(rtm::vector_distance3(EvaluateHand(instance, other, {.chains = unresolved, .targets = targets}), s_RestHand) < 1e-5f);
      CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::NoChain);
   }
   SECTION("No IK inputs at all") {
      pk::AnimationGraphInstance instance(*compiled);
      CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {}), s_RestHand) < 1e-5f);
      CHECK(instance.GetIKStates()[0].status != pk::IKNodeStatus::Solved);
   }
   SECTION("A negligible weight") {
      std::any_cast<pk::TwoBoneIKNode&>(fixture.graph.FindNode(ik)->properties).Weight = 0.0f;
      compiled = fixture.Compile();
      REQUIRE(compiled.has_value());
      pk::AnimationGraphInstance instance(*compiled);
      CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains, .targets = targets}), s_RestHand) < 1e-5f);
      CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::Skipped);
   }
}


TEST_CASE("A pole from a target with no entity counts as unlinked", "[animation][graph][ik]") {
   IKGraphFixture fixture;
   const pk::NodeId ik = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   std::any_cast<pk::TwoBoneIKNode&>(fixture.graph.FindNode(ik)->properties).Target = s_Target;
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddTargetTransform("elbow"), "position"}, {ik, "pole"}));
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   pk::AnimationGraphInstance instance(*compiled);
   const std::vector<std::optional<rtm::vqvf>> none = {std::nullopt};
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains, .targets = none}), s_Target) < 1e-3f);
   CHECK(instance.GetIKStates()[0].status == pk::IKNodeStatus::Solved);
   CHECK_FALSE(instance.GetIKStates()[0].pole.has_value());

   const std::vector<std::optional<rtm::vqvf>> pole = {rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.5f, 1.5f, 3.0f), rtm::vector_set(1.0f))};
   EvaluateHand(instance, skeleton, {.chains = chains, .targets = pole});
   REQUIRE(instance.GetIKStates()[0].pole.has_value());
   CHECK_THAT((*instance.GetIKStates()[0].pole)[2], WithinAbs(3.0f, 1e-5f));
}


TEST_CASE("IK nodes chain one after another, each on the pose the last left", "[animation][graph][ik]") {
   // A Two-Bone IK, then a FABRIK of the same arm reaching for the same target: the second
   // starts from a hand already there, and leaves it there.
   IKGraphFixture fixture;
   const pk::NodeId twoBone = fixture.AddTwoBoneIK(fixture.AddRestPose(), 1.0f, false);
   const pk::NodeId fabrik = pk::CreateNode(fixture.graph, fixture.registry, pk::FabrikNodeType);
   std::any_cast<pk::FabrikNode&>(fixture.graph.FindNode(fabrik)->properties) = {.FirstJoint = "Shoulder", .LastJoint = "Hand"};
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {twoBone, "pose"}, {fabrik, "input"}));
   const pk::NodeId hand = fixture.AddTargetTransform("hand");
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {hand, "position"}, {twoBone, "target"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {hand, "position"}, {fabrik, "target"}));
   fixture.LinkToOutput(fabrik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetIKs().size() == 2);
   // One target input, and one Target Transform, shared.
   CHECK(compiled->GetTargetInputs().size() == 1);
   CHECK(compiled->GetTargetTransforms().size() == 1);
   CHECK(compiled->GetIKs()[0].position == compiled->GetIKs()[1].position);

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains, .targets = MakeTargets()}), s_Target) < 2e-3f);
   for (const pk::AnimationIKState& state : instance.GetIKStates()) {
      CHECK(state.status == pk::IKNodeStatus::Solved);
   }
}


TEST_CASE("CCD and DLS IK nodes compile with their settings, and reach within the joint limits given", "[animation][graph][ik]") {
   const bool isDls = GENERATE(false, true);
   IKGraphFixture fixture;
   const pk::NodeId node = pk::CreateNode(fixture.graph, fixture.registry, isDls ? pk::DlsIKNodeType : pk::CcdIKNodeType);
   if (isDls) {
      std::any_cast<pk::DlsIKNode&>(fixture.graph.FindNode(node)->properties) = {.Target = s_Target, .FirstJoint = "Shoulder", .LastJoint = "Hand", .Iterations = 200, .Damping = 0.02f, .RotationWeight = 0.5f};
   } else {
      std::any_cast<pk::CcdIKNode&>(fixture.graph.FindNode(node)->properties) = {.Target = s_Target, .FirstJoint = "Shoulder", .LastJoint = "Hand", .Iterations = 100, .MaxStepAngle = 0.5f};
   }
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddRestPose(), "pose"}, {node, "input"}));
   fixture.LinkToOutput(node);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   REQUIRE(compiled->GetIKs().size() == 1);
   const pk::AnimationIK& ik = compiled->GetIKs()[0];
   CHECK(ik.solver == (isDls ? pk::IKSolverKind::Dls : pk::IKSolverKind::Ccd));
   CHECK(ik.joints == std::vector<std::string>{"Shoulder", "Hand"});
   CHECK(ik.isLimited);
   if (isDls) {
      CHECK(ik.damping == 0.02f);
      CHECK(ik.rotationWeight == 0.5f);
      CHECK(ik.iterations == 200);
   } else {
      CHECK(ik.maxStepAngle == 0.5f);
      CHECK(ik.iterations == 100);
   }

   const pk::Skeleton skeleton = MakeArmSkeleton();
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   REQUIRE(chains[0].joints.size() == 3);
   pk::AnimationGraphInstance instance(*compiled);
   CHECK(rtm::vector_distance3(EvaluateHand(instance, skeleton, {.chains = chains}), s_Target) < 2e-3f);

   // An elbow that cannot bend from its rest angle holds the hand 1.2 from the shoulder, short of a
   // target 1.33 away. Without limits the node reaches it as before.
   std::vector<pk::IKJointLimit> limits(skeleton.GetJointCount());
   limits[2] = {.axis = rtm::vector_set(0.0f, 0.0f, 1.0f), .lowerAngle = -0.01f, .upperAngle = 0.01f, .type = pk::IKJointLimitType::Hinge};
   const rtm::vector4f shoulder = rtm::vector_set(0.0f, 1.0f, 0.0f);
   const rtm::vector4f limited = EvaluateHand(instance, skeleton, {.chains = chains, .jointLimits = limits});
   CHECK_THAT(rtm::vector_distance3(limited, shoulder), WithinAbs(1.2f, 0.02f));
   CHECK_FALSE(instance.GetIKStates()[0].isReached);
}


TEST_CASE("An IK node's weights follow curves of its input in the same update", "[animation][graph][ik][curves]") {
   IKGraphFixture fixture;
   const pk::NodeId rest = fixture.AddRestPose();
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddInputNode("time", "Float"), std::string(pk::GraphInputNodePin)}, {rest, "time"}));
   const pk::NodeId ik = fixture.AddTwoBoneIK(rest, 0.0f);
   const pk::NodeId curve = pk::CreateNode(fixture.graph, fixture.registry, pk::CurveNodeType);
   std::any_cast<pk::CurveNode&>(fixture.graph.FindNode(curve)->properties).Name = "Reach";
   // The rotation weight shares the weight's slot.
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {ik, "weight"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {curve, "value"}, {ik, "rotationWeight"}));
   fixture.LinkToOutput(ik);
   const std::optional<pk::CompiledAnimationGraph> compiled = fixture.Compile();
   REQUIRE(compiled.has_value());
   CHECK(compiled->GetCurveSlots().size() == 1);

   const pk::Skeleton skeleton = MakeArmSkeleton();
   // A clip that holds the skeleton at rest, whose curve goes from 0 to 1.
   const pk::Clip clip(1.0f, 2, std::vector<pk::ClipJoint>(4), {}, {}, {}, {}, {}, false, {}, {{.name = "Reach", .values = {0.0f, 1.0f}}});
   const std::array<const pk::Clip*, 1> clips = {&clip};
   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(compiled->GetIKs(), skeleton);
   const std::vector<std::optional<rtm::vqvf>> targets = MakeTargets();
   std::array<rtm::vqvf, 4> pose{};
   pk::AnimationGraphInstance instance(*compiled);
   const auto play = [&](const float time) {
      REQUIRE(instance.SetInput("time", time));
      instance.Update(clips, 0.0f);
      instance.EvaluatePose(clips, skeleton, pose, {}, {.chains = chains, .targets = targets});
      return instance.GetIKStates()[0].status;
   };
   CHECK(play(0.0f) == pk::IKNodeStatus::Skipped);
   CHECK(play(1.0f) == pk::IKNodeStatus::Solved);
   CHECK_THAT(instance.InspectNodes()[compiled->GetRoot()].blendWeight.value(), WithinAbs(1.0f, 1e-4f));
   CHECK(play(0.0f) == pk::IKNodeStatus::Skipped);
}
