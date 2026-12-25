#include "MathNodes.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphMigration.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "TemporaryDirectory.h"
#include "TestNodes.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <any>
#include <array>
#include <format>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;

namespace {

pk::NodeRegistry
CreateRegistry() {
   pk::NodeRegistry registry;
   MathGraph::RegisterMathNodes(registry);
   GraphTest::RegisterTestNodes(registry);
   return registry;
}


pk::NodeId
FindNodeOfType(const pk::Graph& graph, const std::string_view type) {
   const auto nodes = graph.GetNodes();
   const auto node = std::ranges::find(nodes, type, &pk::Node::type);
   return node != nodes.end() ? node->id : pk::NodeId::Invalid;
}


bool
HasDiagnostic(const std::vector<pk::Diagnostic>& diagnostics, const std::string_view text) {
   return std::ranges::any_of(diagnostics, [text](const pk::Diagnostic& diagnostic) {
      return diagnostic.message.find(text) != std::string::npos;
   });
}


// A graph using everything a graph file holds: graph inputs with hints, a graph input node, node
// properties, two levels of child graphs with interfaces, a cycle of links carrying properties,
// a loop body with inputs, and layout.
struct NestedGraphFixture {
   pk::NodeRegistry registry = CreateRegistry();
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
   pk::NodeId loop = pk::CreateNode(graph, registry, "test.loop");
   pk::NodeId speed = pk::CreateNode(graph, registry, pk::GraphInputNodeType);
   pk::NodeId idle = pk::NodeId::Invalid;
   pk::NodeId walk = pk::NodeId::Invalid;

   NestedGraphFixture() {
      pk::GraphInput input = pk::CreateGraphInput(registry, "speed", "Float");
      input.defaultValue = 1.5f;
      input.min = 0.0f;
      input.max = 10.0f;
      input.unit = "m/s";
      graph.AddInput(std::move(input));
      graph.AddInput(pk::CreateGraphInput(registry, "isRunning", "Bool"));

      std::any_cast<pk::GraphInputNode&>(graph.FindNode(speed)->properties).Input = "speed";
      pk::CreateLink(graph, registry, {speed, std::string(pk::GraphInputNodePin)}, {loop, "initial"});
      std::any_cast<GraphTest::LoopNode&>(graph.FindNode(loop)->properties).Iterations = 7;

      pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
      idle = pk::CreateNode(states, registry, "test.state");
      walk = pk::CreateNode(states, registry, "test.state");
      std::any_cast<GraphTest::StateNode&>(states.FindNode(walk)->properties).Speed = 2.5f;
      pk::CreateLink(states, registry, {idle, "out"}, {walk, "in"});
      pk::CreateLink(states, registry, {walk, "out"}, {idle, "in"});
      std::any_cast<GraphTest::Transition&>(states.FindLink({walk, "out"}, {idle, "in"})->properties) = {.Duration = 0.1f, .IsInterruptible = false};

      pk::Graph& blend = *states.FindNode(walk)->FindChild("blend");
      const pk::NodeId value = pk::CreateNode(blend, registry, "test.value");
      std::any_cast<GraphTest::ValueNode&>(blend.FindNode(value)->properties).Value = 0.75f;
      pk::CreateLink(blend, registry, {value, "result"}, {FindNodeOfType(blend, pk::InterfaceOutputNodeType), "result"});
      blend.GetLayout().positions[value] = {-40.0f, 12.5f};

      pk::Graph& idleBlend = *states.FindNode(idle)->FindChild("blend");
      const pk::NodeId idleValue = pk::CreateNode(idleBlend, registry, "test.value");
      pk::CreateLink(idleBlend, registry, {idleValue, "result"}, {FindNodeOfType(idleBlend, pk::InterfaceOutputNodeType), "result"});

      pk::Graph& body = *graph.FindNode(loop)->FindChild("body");
      pk::CreateLink(body, registry, {FindNodeOfType(body, pk::InterfaceInputNodeType), "carried"}, {FindNodeOfType(body, pk::InterfaceOutputNodeType), "next"});

      graph.GetLayout().positions[loop] = {320.0f, 40.0f};
      graph.GetLayout().positions[machine] = {120.0f, 40.0f};
   }
};

}


TEST_CASE("A graph survives a round trip unchanged", "[Graph]") {
   const NestedGraphFixture fixture;
   const std::string text = pk::SerializeGraph(fixture.graph, fixture.registry);

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == text);
   for (const pk::Diagnostic& diagnostic : pk::ValidateGraph(loaded, fixture.registry)) {
      FAIL_CHECK(pk::FormatDiagnostic(diagnostic, loaded, fixture.registry));
   }

   SECTION("Graph inputs keep their defaults and hints") {
      REQUIRE(loaded.GetInputs().size() == 2);
      const pk::GraphInput& speed = loaded.GetInputs()[0];
      CHECK(speed.name == "speed");
      CHECK(std::any_cast<float>(speed.defaultValue) == 1.5f);
      CHECK(speed.max == 10.0f);
      CHECK(speed.unit == "m/s");
      CHECK(std::any_cast<bool>(loaded.GetInputs()[1].defaultValue) == false);
   }

   SECTION("Child graphs keep their properties, link properties and layout") {
      const pk::Graph* states = loaded.FindNode(fixture.machine)->FindChild("states");
      REQUIRE(states != nullptr);
      CHECK(std::any_cast<const GraphTest::StateNode&>(states->FindNode(fixture.walk)->properties).Speed == 2.5f);

      const pk::Link* back = states->FindLink({fixture.walk, "out"}, {fixture.idle, "in"});
      REQUIRE(back != nullptr);
      CHECK(std::any_cast<const GraphTest::Transition&>(back->properties).Duration == 0.1f);
      CHECK_FALSE(std::any_cast<const GraphTest::Transition&>(back->properties).IsInterruptible);
      // A link written without properties would get the defaults; this one was written with them.
      const pk::Link* forward = states->FindLink({fixture.idle, "out"}, {fixture.walk, "in"});
      REQUIRE(forward != nullptr);
      CHECK(std::any_cast<const GraphTest::Transition&>(forward->properties).Duration == 0.25f);

      const pk::Graph* blend = states->FindNode(fixture.walk)->FindChild("blend");
      REQUIRE(blend != nullptr);
      CHECK(blend->GetLayout().positions.size() == 1);
   }

   SECTION("New nodes get ids after the loaded ones") {
      pk::Graph copy = loaded;
      CHECK(static_cast<uint32_t>(copy.AddNode("test.value", {})) == static_cast<uint32_t>(fixture.speed) + 1);
   }
}


TEST_CASE("A graph's file does not depend on the order node types were registered in", "[Graph]") {
   const NestedGraphFixture fixture;

   pk::NodeRegistry reordered;
   reordered.RegisterPinType("test.Unused");
   GraphTest::RegisterTestNodes(reordered);
   MathGraph::RegisterMathNodes(reordered);

   const std::string text = pk::SerializeGraph(fixture.graph, fixture.registry);
   CHECK(pk::SerializeGraph(fixture.graph, reordered) == text);

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, reordered, diagnostics);
   CHECK(diagnostics.empty());
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == text);
}


TEST_CASE("Nodes of unregistered types load with a diagnostic and save back without loss", "[Graph]") {
   const NestedGraphFixture fixture;
   const std::string text = pk::SerializeGraph(fixture.graph, fixture.registry);

   // A program that knows only the math nodes, and the built-in ones.
   pk::NodeRegistry registry;
   MathGraph::RegisterMathNodes(registry);

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, registry, diagnostics);
   REQUIRE(diagnostics.size() == 2);
   CHECK(diagnostics[0].severity == pk::DiagnosticSeverity::Warning);
   CHECK(diagnostics[0].path == std::vector{fixture.machine});
   CHECK_THAT(diagnostics[0].message, ContainsSubstring("'test.machine' is not registered"));
   CHECK(loaded.FindNode(fixture.machine)->unknownData.has_value());
   // The graph input node is built in, so it is read, and its link to the unknown loop kept.
   CHECK_FALSE(loaded.FindNode(fixture.speed)->unknownData.has_value());
   CHECK(loaded.GetLinks().size() == 1);

   CHECK(pk::SerializeGraph(loaded, registry) == text);

   const std::vector<pk::Diagnostic> errors = pk::ValidateGraph(loaded, registry);
   CHECK(pk::HasErrors(errors));
}


TEST_CASE("Version 1 files, from before parameters were called graph inputs, are migrated", "[Graph]") {
   const NestedGraphFixture fixture;
   const std::string current = pk::SerializeGraph(fixture.graph, fixture.registry);

   // The fixture's graph as version 1 wrote it: its graph inputs as "parameters", read by
   // "graph.parameter" nodes, and the child graphs' interface nodes as "graph.input" and
   // "graph.output".
   std::string old = current;
   const auto replaceAll = [&old](const std::string_view from, const std::string_view to) {
      for (std::size_t at = old.find(from); at != std::string::npos; at = old.find(from, at + to.size())) {
         old.replace(at, from.size(), to);
      }
   };
   replaceAll(R"("version": 3)", R"("version": 1)");
   replaceAll(R"("graph.input")", R"("graph.parameter")");
   replaceAll(R"("graph.interfaceInput")", R"("graph.input")");
   replaceAll(R"("graph.interfaceOutput")", R"("graph.output")");
   replaceAll(R"("input": "speed")", R"("parameter": "speed")");
   replaceAll(R"("inputs": [)", R"("parameters": [)");
   REQUIRE(old != current);

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(old, fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == current);
}


TEST_CASE("Nodes saved by a newer version of their type are kept as saved", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   const std::string text = R"({
   "format": "Pikzel Graph",
   "version": 3,
   "kind": "test.outer",
   "nodes": [
      {
         "id": 1,
         "type": "test.value",
         "version": 5,
         "properties": {
            "value": 2,
            "curve": "smooth"
         }
      }
   ],
   "links": []
}
)";

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, registry, diagnostics);
   REQUIRE(diagnostics.size() == 1);
   CHECK_THAT(diagnostics[0].message, ContainsSubstring("newer than this program's"));
   CHECK(pk::SerializeGraph(loaded, registry) == text);

   const std::vector<pk::Diagnostic> errors = pk::ValidateGraph(loaded, registry);
   REQUIRE(errors.size() == 1);
   CHECK_THAT(errors[0].message, ContainsSubstring("could not be read"));
}


namespace {

struct GainNode {
   float Amount = 1.0f;
};


// Version 1 of "test.gain" called its property "gain" and its input "in"; version 2 calls them
// "amount" and "input".
pk::NodeRegistry
CreateGainRegistry(const uint32_t version) {
   pk::NodeRegistry registry = CreateRegistry();
   auto builder = registry.RegisterNode<GainNode>("test.gain", {.graphKinds = {GraphTest::OuterKind}, .version = version});
   builder.Field<&GainNode::Amount>(version == 1 ? "gain" : "amount")
      .Input(version == 1 ? "in" : "input", "Float")
      .Output("result", "Float");
   return registry;
}

}


TEST_CASE("Nodes saved by an older version of their type are migrated", "[Graph]") {
   const pk::NodeRegistry oldRegistry = CreateGainRegistry(1);
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId value = pk::CreateNode(graph, oldRegistry, "test.value");
   const pk::NodeId gain = pk::CreateNode(graph, oldRegistry, "test.gain");
   std::any_cast<GainNode&>(graph.FindNode(gain)->properties).Amount = 3.0f;
   pk::CreateLink(graph, oldRegistry, {value, "result"}, {gain, "in"});
   const std::string oldText = pk::SerializeGraph(graph, oldRegistry);

   const pk::NodeRegistry registry = CreateGainRegistry(2);

   SECTION("With a migration") {
      pk::GraphMigrations migrations;
      migrations.Add("test.gain", 1, [](pk::NodeMigrationContext& context) {
         context.RenameProperty("gain", "amount");
         context.RenamePin("in", "input");
      });

      std::vector<pk::Diagnostic> diagnostics;
      const pk::Graph loaded = pk::DeserializeGraph(oldText, registry, diagnostics, {}, &migrations);
      CHECK(diagnostics.empty());
      CHECK(std::any_cast<const GainNode&>(loaded.FindNode(gain)->properties).Amount == 3.0f);
      CHECK(loaded.FindLink({value, "result"}, {gain, "input"}) != nullptr);
      CHECK(pk::ValidateGraph(loaded, registry).empty());

      const std::string text = pk::SerializeGraph(loaded, registry);
      CHECK_THAT(text, ContainsSubstring(R"("version": 2)"));
      CHECK_THAT(text, ContainsSubstring(R"("amount": 3)"));
   }

   SECTION("Without a migration, the node is read as it is") {
      std::vector<pk::Diagnostic> diagnostics;
      const pk::Graph loaded = pk::DeserializeGraph(oldText, registry, diagnostics);
      CHECK(HasDiagnostic(diagnostics, "no migration of 'test.gain' nodes from version 1"));
      CHECK(HasDiagnostic(diagnostics, "unknown property 'gain'"));
      CHECK(std::any_cast<const GainNode&>(loaded.FindNode(gain)->properties).Amount == 1.0f);
      // The link still names the old pin, which validation reports.
      CHECK(pk::HasErrors(pk::ValidateGraph(loaded, registry)));
   }
}


TEST_CASE("Pin renames follow each migration in turn", "[Graph]") {
   // A node saved at version 1, with a link from each of two values to its two inputs.
   const auto registerNode = [](pk::NodeRegistry& registry, const uint32_t version, const std::string_view first, const std::string_view second) {
      registry.RegisterNode<GainNode>("test.gain", {.graphKinds = {GraphTest::OuterKind}, .version = version}).Input(first, "Float").Input(second, "Float").Output("result", "Float");
   };
   pk::NodeRegistry oldRegistry = CreateRegistry();
   registerNode(oldRegistry, 1, "a", "b");
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId first = pk::CreateNode(graph, oldRegistry, "test.value");
   const pk::NodeId second = pk::CreateNode(graph, oldRegistry, "test.value");
   const pk::NodeId gain = pk::CreateNode(graph, oldRegistry, "test.gain");
   REQUIRE(pk::CreateLink(graph, oldRegistry, {first, "result"}, {gain, "a"}));
   REQUIRE(pk::CreateLink(graph, oldRegistry, {second, "result"}, {gain, "b"}));
   const std::string text = pk::SerializeGraph(graph, oldRegistry);

   // Loads the graph with a gain node whose inputs are now called these.
   pk::GraphMigrations migrations;
   const auto checkInputs = [&](const uint32_t version, const std::string_view newFirst, const std::string_view newSecond) {
      pk::NodeRegistry registry = CreateRegistry();
      registerNode(registry, version, newFirst, newSecond);
      std::vector<pk::Diagnostic> diagnostics;
      const pk::Graph loaded = pk::DeserializeGraph(text, registry, diagnostics, {}, &migrations);
      CHECK(diagnostics.empty());
      CHECK(loaded.FindLink({first, "result"}, {gain, std::string(newFirst)}) != nullptr);
      CHECK(loaded.FindLink({second, "result"}, {gain, std::string(newSecond)}) != nullptr);
   };

   SECTION("A pin renamed by two migrations has the later name") {
      migrations.Add("test.gain", 1, [](pk::NodeMigrationContext& context) {
         context.RenamePin("a", "x");
      });
      migrations.Add("test.gain", 2, [](pk::NodeMigrationContext& context) {
         context.RenamePin("x", "y");
      });
      checkInputs(3, "y", "b");
   }

   SECTION("One migration can swap two names") {
      migrations.Add("test.gain", 1, [](pk::NodeMigrationContext& context) {
         context.RenamePin("a", "b");
         context.RenamePin("b", "a");
      });
      checkInputs(2, "b", "a");
   }

   SECTION("A name a later migration gives back is the first again") {
      migrations.Add("test.gain", 1, [](pk::NodeMigrationContext& context) {
         context.RenamePin("a", "x");
      });
      migrations.Add("test.gain", 2, [](pk::NodeMigrationContext& context) {
         context.RenamePin("x", "a");
      });
      checkInputs(3, "a", "b");
   }
}


TEST_CASE("Malformed graph files are rejected or loaded with warnings", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   std::vector<pk::Diagnostic> diagnostics;

   const auto load = [&](const std::string& nodesAndLinks) {
      diagnostics.clear();
      return pk::DeserializeGraph(R"({"format": "Pikzel Graph", "version": 1, "kind": "test.outer", )" + nodesAndLinks + "}", registry, diagnostics);
   };

   CHECK_THROWS_WITH(pk::DeserializeGraph("{", registry, diagnostics), ContainsSubstring("not valid JSON"));
   CHECK_THROWS_WITH(pk::DeserializeGraph(R"({"format": "Pikzel Scene", "version": 1})", registry, diagnostics), ContainsSubstring("not a graph file"));
   CHECK_THROWS_WITH(pk::DeserializeGraph(R"({"format": "Pikzel Graph", "version": 99, "kind": "test.outer"})", registry, diagnostics), ContainsSubstring("up to version 3"));
   CHECK_THROWS_WITH(load(R"("nodes": [{"id": 1, "type": "test.value"}, {"id": 1, "type": "test.value"}])"), ContainsSubstring("node at position 2 in the file: its id is used by another node too"));
   CHECK_THROWS_WITH(load(R"("nodes": [{"type": "test.value"}])"), ContainsSubstring("node at position 1 in the file: a node needs an 'id'"));
   CHECK_THROWS_WITH(load(R"("nodes": [{"id": 1, "type": "test.value", "properties": {"value": "fast"}}])"), ContainsSubstring("node at position 1 in the file:"));
   CHECK_THROWS_WITH(load(R"("nodes": [{"id": 1, "type": "test.value"}], "links": [{"from": [2, "result"], "to": [1, "value"]}])"), ContainsSubstring("the link at position 1 in the file: it joins a node that is not in the graph"));

   load(R"("nodes": [{"id": 1, "type": "test.value", "properties": {"value": 2, "colour": "red"}}], "layout": {"1": [0, 0], "9": [1, 1]})");
   CHECK(HasDiagnostic(diagnostics, "unknown property 'colour'"));
   CHECK(HasDiagnostic(diagnostics, "layout position for a node that is not in the graph"));
}


TEST_CASE("Graphs save to and load from files", "[Graph]") {
   const NestedGraphFixture fixture;
   const TemporaryDirectory directory("GraphSerializer");
   const std::filesystem::path path = directory.GetPath() / ("Nested" + std::string(pk::GraphFileExtension));

   pk::SaveGraph(fixture.graph, fixture.registry, path);
   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::LoadGraph(path, fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == pk::SerializeGraph(fixture.graph, fixture.registry));

   CHECK_THROWS_WITH(pk::LoadGraph(directory.GetPath() / "Missing.pkgraph", fixture.registry, diagnostics), ContainsSubstring("Missing.pkgraph"));
}


TEST_CASE("Graph properties are skipped with a warning for kinds that have none", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   const pk::Graph graph{std::string(MathGraph::Kind)};
   std::string text = pk::SerializeGraph(graph, registry);
   const std::string kind = std::format("\"kind\": \"{}\"", MathGraph::Kind);
   const std::size_t at = text.find(kind);
   REQUIRE(at != std::string::npos);
   text.insert(at + kind.size(), ", \"properties\": {\"skeleton\": 1}");

   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, registry, diagnostics);
   CHECK(HasDiagnostic(diagnostics, "graphs have none"));
   CHECK_FALSE(loaded.GetProperties().has_value());
}


// Every field type is covered by Core/FieldSerializationTests.cpp.
TEST_CASE("A graph holding numbers JSON cannot hold still saves a file that loads", "[Graph]") {
   constexpr float infinity = std::numeric_limits<float>::infinity();
   constexpr float nan = std::numeric_limits<float>::quiet_NaN();
   constexpr float max = std::numeric_limits<float>::max();
   NestedGraphFixture fixture;
   pk::GraphInput& speed = *fixture.graph.FindInput("speed");
   speed.defaultValue = infinity;
   speed.min = -infinity;
   speed.max = infinity;
   pk::Graph& states = *fixture.graph.FindNode(fixture.machine)->FindChild("states");
   std::any_cast<GraphTest::StateNode&>(states.FindNode(fixture.walk)->properties).Speed = infinity;
   std::any_cast<GraphTest::Transition&>(states.FindLink({fixture.walk, "out"}, {fixture.idle, "in"})->properties).Duration = nan;
   fixture.graph.GetLayout().positions[fixture.loop] = {infinity, nan};

   std::vector<pk::Diagnostic> diagnostics;
   pk::Graph loaded{""};
   REQUIRE_NOTHROW(loaded = pk::DeserializeGraph(pk::SerializeGraph(fixture.graph, fixture.registry), fixture.registry, diagnostics));
   CHECK(diagnostics.empty());
   const pk::GraphInput& loadedSpeed = *loaded.FindInput("speed");
   CHECK(std::any_cast<float>(loadedSpeed.defaultValue) == max);
   CHECK(loadedSpeed.min == -max);
   CHECK(loadedSpeed.max == max);
   const pk::Graph& loadedStates = *loaded.FindNode(fixture.machine)->FindChild("states");
   CHECK(std::any_cast<const GraphTest::StateNode&>(loadedStates.FindNode(fixture.walk)->properties).Speed == max);
   CHECK(std::any_cast<const GraphTest::Transition&>(loadedStates.FindLink({fixture.walk, "out"}, {fixture.idle, "in"})->properties).Duration == 0.0f);
   CHECK(loaded.GetLayout().positions.at(fixture.loop) == std::array{max, 0.0f});
}
