#include "PikzelContent/Validation.h"
#include "ContentTestUtils.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "PikzelContent/Description.h"
#include "PikzelContent/GraphContent.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <format>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::MessageMatches;

namespace {

std::string
MakeSceneText(const std::string_view entities) {
   return std::format(R"({{"format": "Pikzel Scene", "version": 2, "entities": [{}]}})", entities);
}


struct ValidationFixture : ContentFixture {
   ValidationFixture() {
      pk::RegisterAnimationNodes(nodes);
   }

   // The problems with a scene of one entity, "A", with the components given.
   std::vector<pk::ContentProblem> Validate(const std::string_view componentsJson) {
      return pk::ValidateScene(MakeSceneText(std::format(R"({{"id": "1", "components": {{"Name": {{"value": "A"}}, {}}}}})", componentsJson)), false, components, lookup, {});
   }

   void CheckProblem(const std::string_view componentsJson, const std::string& message) {
      INFO(componentsJson);
      const std::vector<pk::ContentProblem> problems = Validate(componentsJson);
      REQUIRE(problems.size() == 1);
      CHECK(problems[0].isError);
      CHECK(problems[0].where == "'A' (1)");
      CHECK_THAT(problems[0].message, ContainsSubstring(message));
   }

   pk::NodeRegistry nodes;
};

}


TEST_CASE_METHOD(ValidationFixture, "Validation finds what loading a scene lets pass", "[tools][content]") {
   CHECK(Validate(std::format(R"("Light": {{"type": "Spot"}}, "MeshInstance": {{"mesh": "{}"}}, "Script": {{"className": "Game.Player", "fields": {{"Speed": {{"type": "float", "value": 1}}}}}})", CrateMesh)).empty());

   CheckProblem(R"("Lihgt": {})", "no component 'Lihgt'");
   CheckProblem(R"("Light": {"intesity": 5})", "no field 'Light.intesity'");
   CheckProblem(R"("Light": {"intensity": "bright"})", "must be a number");
   CheckProblem(R"("MeshInstance": {})", "'MeshInstance.mesh' is missing");
   CheckProblem(R"("MeshInstance": {"mesh": "", "materials": [{"matrial": ""}]})", "'MeshInstance.materials[0].matrial'");
   CheckProblem(R"("MeshInstance": {"mesh": "000000000000000000000000000000ff"})", "which the project does not have");
   CheckProblem(std::format(R"("MeshInstance": {{"mesh": "{}"}})", WoodMaterial), "is a material, not a mesh");
   CheckProblem(std::format(R"("MeshInstance": {{"mesh": "", "materials": [{{"material": "{}"}}]}})", CrateMesh), "'MeshInstance.materials[0].material'");
   CheckProblem(std::format(R"("Animator": {{"clipInputs": {{"Walk": "{}"}}}})", CrateMesh), "'Animator.clipInputs.Walk'");
   CheckProblem(R"("Script": {"className": "Game.Plyer"})", "no class 'Game.Plyer'");
   CheckProblem(R"("Script": {"className": "Game.Player", "fields": {"Sped": {"type": "float", "value": 1}}})", "exposes no such field");
   CheckProblem(R"("Script": {"className": "Game.Player", "fields": {"Speed": {"type": "int", "value": 1}}})", "'Script.Speed' is a float");
   CheckProblem(R"("Script": {"className": "Game.Player", "fields": {"Mode": {"type": "enum", "value": "Fly"}}})", "'Script.Mode'");

   // Each of several, rather than the first.
   CHECK(Validate(R"("Light": {"intesity": 5, "intensity": "bright", "colour": 1})").size() == 3);

   // Nothing can be said of scripts that are not built.
   scriptClasses.reset();
   CHECK(Validate(R"("Script": {"className": "Game.Plyer"})").empty());
}


TEST_CASE_METHOD(ValidationFixture, "Validation accepts settings under the names of the file's version", "[tools][content]") {
   pk::RegisterPhysicsComponents(components);
   // MakeSceneText's files are version 2, in which a Ragdoll still had switches.
   CHECK(Validate(R"("Ragdoll": {"isPowered": true, "fallDeviation": 0.3})").empty());
   CheckProblem(R"("Ragdoll": {"isPowered": true, "falDeviation": 0.3})", "no field 'Ragdoll.falDeviation'");
   const std::string current = R"({"format": "Pikzel Scene", "version": 3, "entities": [{"id": "1", "components": {"Name": {"value": "A"}, "Ragdoll": {"isPowered": true}}}]})";
   const std::vector<pk::ContentProblem> problems = pk::ValidateScene(current, false, components, lookup, {});
   REQUIRE(problems.size() == 1);
   CHECK_THAT(problems[0].message, ContainsSubstring("no field 'Ragdoll.isPowered'"));
}


TEST_CASE_METHOD(ValidationFixture, "Validation finds broken links between entities, and files that do not load", "[tools][content]") {
   const auto validate = [&](const std::string& text, const bool isPrefab = false) {
      std::string messages;
      for (const pk::ContentProblem& problem : pk::ValidateScene(text, isPrefab, components, lookup, {})) {
         messages += problem.where + ": " + problem.message + "\n";
      }
      return messages;
   };
   CHECK_THAT(validate(MakeSceneText(R"({"id": "1", "components": {"Name": {"value": "A"}, "Animator": {"targets": {"Hand": "00000000000000ff"}}}})")), ContainsSubstring("refers to entity 00000000000000ff"));
   CHECK_THAT(validate(MakeSceneText(R"({"id": "1", "parnt": "2", "components": {}})")), ContainsSubstring("no 'parnt'"));
   CHECK_THAT(validate(MakeSceneText(R"({"id": "1", "parent": "2", "components": {}})")), ContainsSubstring("parent"));
   CHECK_THAT(validate("{"), ContainsSubstring("not valid JSON"));

   const std::string twoRoots = MakeSceneText(R"({"id": "1", "components": {}}, {"id": "2", "components": {}})");
   CHECK(validate(twoRoots).empty());
   CHECK(!validate(twoRoots, true).empty());
}


TEST_CASE_METHOD(ValidationFixture, "Graph values are found and set by the names of nodes", "[tools][content]") {
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   const pk::NodeId machine = pk::CreateNode(graph, nodes, pk::StateMachineNodeType);
   std::any_cast<pk::StateMachineNode>(&graph.FindNode(machine)->properties)->Name = "Moves";
   pk::Graph& states = graph.FindNode(machine)->children.front().graph;
   const auto addState = [&](const char* const name) {
      const pk::NodeId state = pk::CreateNode(states, nodes, pk::ClipStateNodeType);
      std::any_cast<pk::ClipStateNode>(&states.FindNode(state)->properties)->Name = name;
      return state;
   };
   const pk::NodeId idle = addState("Idle");
   const pk::NodeId walk = addState("Walk");
   REQUIRE(pk::CreateLink(states, nodes, {idle, "out"}, {walk, "in"}));
   REQUIRE(graph.AddInput(pk::CreateGraphInput(nodes, "Speed", "Float")));

   const pk::ValueContext context{.lookup = lookup};
   const auto set = [&](const std::string_view target, const std::string_view value) {
      pk::SetGraphField(graph, nodes, pk::ParseTarget(target), value, context);
      return pk::QueryGraph(graph, nodes, pk::ParseTarget(target), {});
   };
   CHECK(set("Moves/Idle->Walk:duration", "0.75") == "{\"Moves/Idle->Walk:duration\":0.75}\n");
   CHECK(set(std::format("Moves/{}:clip", walk), "Walk.glb") == std::format("{{\"Moves/{}:clip\":\"{}\"}}\n", walk, Walk));
   CHECK(set("inputs:Speed", "1.5") == "{\"inputs:Speed\":1.5}\n");
   CHECK_THAT(pk::OutlineGraph(graph, nodes, {}), ContainsSubstring("Idle") && ContainsSubstring("0.75") && ContainsSubstring("Speed  Float  1.5"));

   CHECK_THROWS_MATCHES(set("Moves/Run:clip", "Walk.glb"), std::runtime_error, MessageMatches(ContainsSubstring("no node 'Run', only: Idle")));
   CHECK_THROWS_MATCHES(set("Moves/Walk:clp", "Walk.glb"), std::runtime_error, MessageMatches(ContainsSubstring("no field 'clp', only: name")));
   CHECK_THROWS_MATCHES(set("Moves/Walk:clip", "Box"), std::runtime_error, MessageMatches(ContainsSubstring("not a clip")));
   CHECK_THROWS_AS(set("Moves/Walk->Idle:duration", "1"), std::runtime_error);
   CHECK_THROWS_AS(set("Moves/Idle/Walk:clip", "Walk.glb"), std::runtime_error);

   // A clip that has gone is reported, as is whatever the graph editor would mark.
   std::erase_if(assets, [](const pk::ContentAsset& asset) {
      return asset.id == Walk;
   });
   std::string messages;
   for (const pk::ContentProblem& problem : pk::ValidateGraphText(pk::SerializeGraph(graph, nodes), nodes, lookup, {})) {
      messages += problem.where + ": " + problem.message + "\n";
   }
   CHECK_THAT(messages, ContainsSubstring("'Moves/Walk'") && ContainsSubstring("which the project does not have"));
}


TEST_CASE_METHOD(ValidationFixture, "Everything registered can be described", "[tools][content]") {
   for (const pk::ComponentDescription& component : components.GetComponents()) {
      INFO(component.name);
      CHECK(pk::Describe(component.name, components, nodes, nullptr));
   }
   for (const pk::NodeDescription& node : nodes.GetNodes()) {
      INFO(node.type);
      CHECK(pk::Describe(node.type, components, nodes, nullptr));
   }
   for (const pk::GraphKindDescription& kind : nodes.GetGraphKinds()) {
      INFO(kind.name);
      CHECK(pk::Describe(kind.name, components, nodes, nullptr));
   }
   const std::optional<std::string> light = pk::Describe("Light", components, nodes, nullptr);
   REQUIRE(light);
   CHECK_THAT(*light, ContainsSubstring(R"({"name":"type","type":"Enum","default":"Point","values":["Directional","Point","Spot"]})"));
   CHECK(!pk::Describe("Game.Player", components, nodes, nullptr));
   CHECK_THAT(pk::Describe("Game.Player", components, nodes, &lookup).value_or(""), ContainsSubstring(R"("values":["Walk","Run"])"));
   CHECK_THAT(pk::ListDescribed(components, nodes, &lookup), ContainsSubstring("   Light\n") && ContainsSubstring("   Game.Player\n"));
}
