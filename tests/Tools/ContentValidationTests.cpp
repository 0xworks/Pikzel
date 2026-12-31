#include "PikzelContent/Validation.h"
#include "ContentTestUtils.h"
#include "Pikzel/Animation/AnimationGraph.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "PikzelAssetPipeline/MaterialFile.h"
#include "PikzelContent/Description.h"
#include "PikzelContent/GraphContent.h"
#include "PikzelContent/MaterialContent.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_exception.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <array>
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
      return pk::GraphContentEditor(graph, nodes, context).Apply({.target = pk::ParseTarget(target), .value = std::string(value)});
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


TEST_CASE_METHOD(ValidationFixture, "A script of edits builds a graph", "[tools][content]") {
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   const pk::ValueContext context{.lookup = lookup};
   const auto edit = [&](const std::string_view script) {
      pk::GraphContentEditor editor(graph, nodes, context);
      std::string output;
      for (const pk::ScriptedEdit& scripted : pk::ParseEditScript(script)) {
         output += editor.Apply(scripted.edit);
      }
      editor.Finish();
      return output;
   };
   const auto checkRefused = [&](const std::string_view script, const std::string& reason) {
      INFO(script);
      CHECK_THROWS_MATCHES(edit(script), std::runtime_error, MessageMatches(ContainsSubstring(reason)));
   };

   edit("add inputs:Speed Float\n"
        "add inputs:Jump Bool\n"
        "add Out anim.output\n"
        "add Moves anim.stateMachine\n"
        "add Moves->Out\n"
        "add Moves/Start anim.entry\n"
        "add Moves/Idle anim.clipState\n"
        "set Moves/Idle:clip Walk.glb\n"
        "add Moves/Move anim.state\n"
        "add Moves/Start->Idle\n"
        "add Moves/Idle->Move\n"
        "set Moves/Idle->Move:duration 0.5\n"
        "set Moves/Idle->Move:conditionGroups [{\"conditions\": [{\"input\": \"Jump\"}]}]\n"
        "add Moves/Move/Slow anim.playClip\n"
        "set Moves/Move/Slow:clip Walk.glb\n"
        "add Moves/Move/Fast anim.playClip\n"
        "set Moves/Move/Fast:clip Walk.glb\n"
        "add Moves/Move/Mix anim.blendSpace1D\n"
        "add Moves/Move/Slow->Mix.samples.0\n"
        "add Moves/Move/Fast->Mix.samples.1\n"
        "set Moves/Move/Mix:samples.1.x 3\n"
        "add \"Moves/Move/Mix->Interface Output\"\n"
        "add Moves/Move/Read graph.input\n"
        "set Moves/Move/Read:input Speed\n"
        "add Moves/Move/Read->Mix.x\n");

   for (const pk::ContentProblem& problem : pk::ValidateGraphText(pk::SerializeGraph(graph, nodes), nodes, lookup, {})) {
      FAIL_CHECK(problem.where << ": " << problem.message);
   }
   const std::string outline = pk::OutlineGraph(graph, nodes, {});
   CHECK_THAT(outline, ContainsSubstring("Speed  Float") && ContainsSubstring("samples.1") && ContainsSubstring("0.5"));

   // Every node has a place, to the left of what it feeds, and none is on top of another.
   pk::ForEachGraph(graph, nodes, [&](const pk::GraphVisit& visit) {
      const auto& positions = visit.graph.GetLayout().positions;
      REQUIRE(positions.size() == visit.graph.GetNodes().size());
      const bool isStates = visit.graph.GetKind() == pk::StateMachineGraphKind;
      for (const pk::Link& link : visit.graph.GetLinks()) {
         const float from = positions.at(link.from.node)[0];
         const float to = positions.at(link.to.node)[0];
         CHECK(from < to);
      }
      CHECK(!(isStates && visit.graph.GetLinks().empty()));
      for (const auto& [node, position] : positions) {
         for (const auto& [other, otherPosition] : positions) {
            CHECK((node == other || position != otherPosition));
         }
      }
   });

   // A name given to a node without one of its own lasts only as long as the script.
   checkRefused("set Moves/Move/Slow:speed 2", "no node 'Slow'");
   checkRefused("set \"Moves/Move/Play Clip:speed\" 2", "2 nodes are named 'Play Clip'");

   checkRefused("add Moves/Idle anim.clipState", "already a node 'Moves/Idle'");
   checkRefused("add Moves/Run anim.playClip", "anim.clipState");
   checkRefused("add Moves/7 anim.clipState", "not a name");
   checkRefused("add Moves/Move/End graph.interfaceOutput", "not one of the types");
   checkRefused("add Moves/Idle->Move", "already linked");
   checkRefused("add Moves/Move->Idle Thing", "left over");
   checkRefused("add \"Extra\" anim.playClip\nadd \"Extra->Output Pose\"", "takes one link");
   checkRefused("add Extra anim.playClip\nadd Extra.speed->Moves", "no output 'speed', only: pose");
   checkRefused("add inputs:Speed Float", "already an input");
   checkRefused("add inputs:Name String", "not one of the types");
   checkRefused("remove inputs:Speed", "read in 1 place");
   checkRefused("remove \"Moves/Move/Interface Output\"", "cannot be removed");
   checkRefused("remove Moves/Move->Idle", "0 links");

   // Removing an element of a list takes its link, and moves the later ones down.
   edit("remove \"Moves/Move/Blend Space 1D:samples.0\"");
   const pk::Graph& states = graph.FindNode(static_cast<pk::NodeId>(2))->children.front().graph;
   const pk::Graph& move = states.FindNode(static_cast<pk::NodeId>(3))->children.front().graph;
   std::vector<std::string> pins;
   for (const pk::Link& link : move.GetLinks()) {
      pins.push_back(link.to.pin);
   }
   CHECK(std::ranges::count(pins, "samples.0") == 1);
   CHECK(!std::ranges::contains(pins, "samples.1"));

   CHECK_THAT(edit("remove Moves/Idle->Move:duration"), ContainsSubstring("removed"));
   CHECK_THAT(edit("remove Moves/Move"), ContainsSubstring("\"links\":1"));
   edit("remove inputs:Speed");
   CHECK(graph.FindInput("Speed") == nullptr);
   edit("remove Moves/Entry->Idle");
   CHECK(states.GetLinks().empty());
}


TEST_CASE_METHOD(ValidationFixture, "Nodes already placed stay where they are", "[tools][content]") {
   pk::Graph graph{std::string(pk::AnimationGraphKind)};
   const pk::NodeId output = pk::CreateNode(graph, nodes, pk::OutputPoseNodeType);
   graph.GetLayout().positions[output] = {500.0f, 80.0f};
   const pk::ValueContext context{.lookup = lookup};
   pk::GraphContentEditor editor(graph, nodes, context);
   editor.Apply({.kind = pk::ContentEdit::Kind::Add, .target = pk::ParseTarget("Walk"), .value = std::string(pk::PlayClipNodeType)});
   editor.Apply({.kind = pk::ContentEdit::Kind::Add, .target = pk::ParseTarget("Walk->Output Pose"), .value = {}});
   editor.Finish();
   CHECK(graph.GetLayout().positions.at(output) == std::array{500.0f, 80.0f});
   for (const auto& [node, position] : graph.GetLayout().positions) {
      CHECK((node == output || position[0] < 500.0f));
   }
}


TEST_CASE_METHOD(ValidationFixture, "A material's fields are found and set by name", "[tools][content]") {
   pk::MaterialAsset material = pk::CreateNewMaterial();
   const auto edit = [&](const std::string_view script) {
      std::string output;
      for (const pk::ScriptedEdit& scripted : pk::ParseEditScript(script)) {
         output += pk::ApplyMaterialEdit(material, scripted.edit, lookup);
      }
      return output;
   };
   const auto checkRefused = [&](const std::string_view script, const std::string& reason) {
      INFO(script);
      const pk::MaterialAsset before = material;
      CHECK_THROWS_MATCHES(edit(script), std::runtime_error, MessageMatches(ContainsSubstring(reason)));
      CHECK(material == before);
   };

   CHECK(pk::OutlineMaterial(material) == "material\n   specular_roughness  0.5\n");
   CHECK(edit("set base_color 0.9, 0.1, 0.1") == "{\"base_color\":[0.9,0.1,0.1]}\n");
   CHECK(edit("set base_color_texture Bricks.png") == std::format("{{\"base_color_texture\":\"{}\"}}\n", Bricks));
   edit("set alpha_mode Mask\n"
        "set double_sided true\n"
        "set grid_subdivisions 8\n"
        "set coat_weight 1");
   CHECK(material.baseColor == std::array{0.9f, 0.1f, 0.1f});
   CHECK(material.baseColorTexture == Bricks);
   CHECK(material.alphaMode == pk::AlphaMode::Mask);
   CHECK(material.isDoubleSided);
   CHECK(material.grid.subdivisions == 8);
   CHECK(pk::QueryMaterial(material, pk::ParseTarget("coat_weight")) == "{\"coat_weight\":1.0}\n");

   // Back to the default, which for the roughness is not what a new material has.
   CHECK(edit("remove specular_roughness") == "{\"specular_roughness\":0.3}\n");
   edit("set base_color_texture none");
   CHECK(!material.baseColorTexture);

   checkRefused("set base_colour 1, 1, 1", "no field 'base_colour', only: base_weight");
   checkRefused("set base_color 2, 0, 0", "from 0 to 1");
   checkRefused("set base_color red", "is a Color");
   checkRefused("set base_color_texture Box", "texture");
   checkRefused("set alpha_mode Glass", "Opaque, Mask or Blend");
   checkRefused("set specular_ior 0", "above 0");
   checkRefused("add base_color", "Set 'base_color' instead");
}


TEST_CASE_METHOD(ValidationFixture, "Validation finds every mistake in a material", "[tools][content]") {
   const auto validate = [&](const std::string_view fields) {
      return pk::ValidateMaterialText(std::format(R"({{"format": "Pikzel Material", "version": 2{}}})", fields), lookup);
   };
   CHECK(validate("").empty());
   CHECK(validate(std::format(R"(, "base_color": [1, 0, 0], "base_color_texture": "{}")", Bricks)).empty());
   CHECK(pk::ValidateMaterialText(pk::WriteMaterialSource(pk::CreateNewMaterial()), lookup).empty());

   const std::vector<pk::ContentProblem> problems = validate(std::format(R"(, "base_colour": [1, 0, 0], "base_weight": 2, "coat_weight": "lots", "base_color_texture": "{}", "fuzz_color_texture": "000000000000000000000000000000ff")", CrateMesh));
   REQUIRE(problems.size() == 5);
   CHECK_THAT(problems[0].message, ContainsSubstring("no field 'base_colour'"));
   CHECK_THAT(problems[1].message, ContainsSubstring("'base_weight' has 2"));
   CHECK_THAT(problems[2].message, ContainsSubstring("is a mesh, not a texture"));
   CHECK_THAT(problems[3].message, ContainsSubstring("'coat_weight' must be a number"));
   CHECK_THAT(problems[4].message, ContainsSubstring("which the project does not have"));

   for (const std::string_view text : {"", "[]", "{", "{}", R"({"format": "Pikzel Material", "version": 1})"}) {
      INFO(text);
      CHECK(pk::ValidateMaterialText(text, lookup).size() == 1);
   }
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
   const std::string material = pk::Describe("material", components, nodes, nullptr).value_or("");
   CHECK_THAT(material, ContainsSubstring(R"({"name":"base_weight","type":"Float","default":1.0,"min":0.0,"max":1.0})"));
   CHECK_THAT(material, ContainsSubstring(R"({"name":"specular_ior","type":"Float","default":1.5,"above":0.0})"));
   CHECK_THAT(material, ContainsSubstring(R"("values":["Opaque","Mask","Blend"])"));
   CHECK_THAT(pk::Describe("Game.Player", components, nodes, &lookup).value_or(""), ContainsSubstring(R"("values":["Walk","Run"])"));
   CHECK_THAT(pk::ListDescribed(components, nodes, &lookup), ContainsSubstring("   Light\n") && ContainsSubstring("   Game.Player\n"));
}
