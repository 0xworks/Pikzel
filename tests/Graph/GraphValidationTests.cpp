#include "MathNodes.h"
#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "TestNodes.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <any>
#include <format>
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


// Validates graph, and returns the diagnostics about the node at path (and pin, if given),
// formatted, for checking messages.
std::vector<std::string>
FindDiagnostics(const pk::Graph& graph, const pk::NodeRegistry& registry, const std::vector<pk::NodeId>& path, const std::string_view pin = {}) {
   std::vector<std::string> found;
   for (const pk::Diagnostic& diagnostic : pk::ValidateGraph(graph, registry)) {
      if (diagnostic.path == path && (pin.empty() || diagnostic.pin == pin)) {
         found.push_back(pk::FormatDiagnostic(diagnostic, graph, registry));
      }
   }
   return found;
}


// (2 x 3) + 4, valid.
struct MathGraphFixture {
   pk::NodeRegistry registry = CreateRegistry();
   pk::Graph graph{std::string(MathGraph::Kind)};
   pk::NodeId two = pk::CreateNode(graph, registry, "math.constant");
   pk::NodeId multiply = pk::CreateNode(graph, registry, "math.multiply");
   pk::NodeId add = pk::CreateNode(graph, registry, "math.add");
   pk::NodeId output = pk::CreateNode(graph, registry, "math.output");

   MathGraphFixture() {
      pk::CreateLink(graph, registry, {two, "result"}, {multiply, "a"});
      pk::CreateLink(graph, registry, {multiply, "result"}, {add, "a"});
      pk::CreateLink(graph, registry, {add, "result"}, {output, "value"});
   }
};

}


TEST_CASE("A valid graph has no diagnostics", "[Graph]") {
   const MathGraphFixture math;
   CHECK(pk::ValidateGraph(math.graph, math.registry).empty());
}


TEST_CASE("Diagnostics are formatted with the node and pin they concern", "[Graph]") {
   const MathGraphFixture math;
   const std::string addTitle = pk::GetNodeTitle(math.registry, *math.graph.FindNode(math.add));
   CHECK(pk::FormatDiagnostic({.path = {math.add}, .pin = "a", .message = "Broken"}, math.graph, math.registry) == std::format("Error at '{}', pin 'a': Broken", addTitle));
   CHECK(pk::FormatDiagnostic({.path = {pk::NodeId{99}}, .message = "Gone"}, math.graph, math.registry) == "Error at a missing node: Gone");
   CHECK(pk::FormatDiagnostic({.severity = pk::DiagnosticSeverity::Warning, .message = "Odd"}, math.graph, math.registry) == "Warning: Odd");
   CHECK(pk::HasErrors({{.severity = pk::DiagnosticSeverity::Warning}, {}}));
   CHECK_FALSE(pk::HasErrors({{.severity = pk::DiagnosticSeverity::Warning}}));
}


TEST_CASE("Validation reports problems with nodes", "[Graph]") {
   MathGraphFixture math;

   SECTION("Unknown node types") {
      const pk::NodeId unknown = math.graph.AddNode("math.sqrt", {});
      const auto found = FindDiagnostics(math.graph, math.registry, {unknown});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("'math.sqrt' is not registered"));
   }

   SECTION("Nodes not allowed in the graph's kind") {
      const pk::NodeId state = pk::CreateNode(math.graph, math.registry, "test.state");
      const auto found = FindDiagnostics(math.graph, math.registry, {state});
      REQUIRE_FALSE(found.empty());
      CHECK_THAT(found[0], ContainsSubstring("'test.state' nodes are not allowed in graphs of kind 'math'"));
   }

   SECTION("Unknown graph kinds") {
      const pk::Graph graph("math.extended");
      const auto found = FindDiagnostics(graph, math.registry, {});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("graph kind 'math.extended' is not registered"));
   }
}


TEST_CASE("Validation reports problems with links", "[Graph]") {
   MathGraphFixture math;

   SECTION("Links to pins that do not exist") {
      math.graph.AddLink({.from = {math.two, "noSuchOutput"}, .to = {math.add, "b"}});
      const auto found = FindDiagnostics(math.graph, math.registry, {math.two}, "noSuchOutput");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("which 'math.constant' nodes do not have"));
   }

   SECTION("Links that run the wrong way") {
      math.graph.AddLink({.from = {math.add, "b"}, .to = {math.multiply, "b"}});
      const auto found = FindDiagnostics(math.graph, math.registry, {math.add}, "b");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("which is an input"));
   }

   SECTION("Links between pins of different types") {
      math.graph.AddInput(pk::CreateGraphInput(math.registry, "isOn", "Bool"));
      const pk::NodeId input = pk::CreateNode(math.graph, math.registry, pk::GraphInputNodeType);
      std::any_cast<pk::GraphInputNode&>(math.graph.FindNode(input)->properties).Input = "isOn";
      pk::CreateLink(math.graph, math.registry, {input, std::string(pk::GraphInputNodePin)}, {math.add, "b"});
      const auto found = FindDiagnostics(math.graph, math.registry, {math.add}, "b");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("A 'Bool' output cannot be linked to the 'Float' input 'b'"));
   }

   SECTION("Too many links into an input") {
      pk::CreateLink(math.graph, math.registry, {math.two, "result"}, {math.add, "a"});
      const auto found = FindDiagnostics(math.graph, math.registry, {math.add}, "a");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("accepts one link, but has 2"));
   }

   SECTION("Required inputs that are not linked") {
      math.graph.RemoveLinksTo({math.output, "value"});
      const auto found = FindDiagnostics(math.graph, math.registry, {math.output}, "value");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("must be linked"));
   }

   SECTION("Cycles, in kinds that do not allow them") {
      // add -> multiply -> add
      pk::CreateLink(math.graph, math.registry, {math.add, "result"}, {math.multiply, "b"});
      const auto onAdd = FindDiagnostics(math.graph, math.registry, {math.add});
      const auto onMultiply = FindDiagnostics(math.graph, math.registry, {math.multiply});
      REQUIRE(onAdd.size() == 1);
      REQUIRE(onMultiply.size() == 1);
      // Nodes are named by their titles, not their ids.
      const std::string multiplyTitle = pk::GetNodeTitle(math.registry, *math.graph.FindNode(math.multiply));
      const std::string addTitle = pk::GetNodeTitle(math.registry, *math.graph.FindNode(math.add));
      CHECK_THAT(onAdd[0], ContainsSubstring(std::format("The links form a cycle ('{0}' > '{1}' > '{0}')", multiplyTitle, addTitle)));
      CHECK(FindDiagnostics(math.graph, math.registry, {math.two}).empty());
   }
}


TEST_CASE("State machines may have cycles", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
   pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
   const pk::NodeId idle = pk::CreateNode(states, registry, "test.state");
   const pk::NodeId walk = pk::CreateNode(states, registry, "test.state");
   pk::CreateLink(states, registry, {idle, "out"}, {walk, "in"});
   pk::CreateLink(states, registry, {walk, "out"}, {idle, "in"});
   // A state's "in" allows many links.
   pk::CreateLink(states, registry, {idle, "out"}, {idle, "in"});
   // Each state's blend graph must pass its result back.
   for (const pk::NodeId state : {idle, walk}) {
      pk::Graph& blend = *states.FindNode(state)->FindChild("blend");
      const pk::NodeId value = pk::CreateNode(blend, registry, "test.value");
      pk::CreateLink(blend, registry, {value, "result"}, {blend.GetNodes()[0].id, "result"});
   }

   const std::vector<pk::Diagnostic> diagnostics = pk::ValidateGraph(graph, registry);
   for (const pk::Diagnostic& diagnostic : diagnostics) {
      UNSCOPED_INFO(pk::FormatDiagnostic(diagnostic, graph, registry));
   }
   CHECK(diagnostics.empty());
}


TEST_CASE("Validation reports graph input problems", "[Graph]") {
   MathGraphFixture math;
   const pk::NodeId input = pk::CreateNode(math.graph, math.registry, pk::GraphInputNodeType);

   SECTION("A graph input node with no graph input chosen") {
      const auto found = FindDiagnostics(math.graph, math.registry, {input});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("No graph input is chosen"));
   }

   SECTION("A graph input node naming a graph input that is not declared") {
      std::any_cast<pk::GraphInputNode&>(math.graph.FindNode(input)->properties).Input = "speed";
      const auto found = FindDiagnostics(math.graph, math.registry, {input});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The graph input 'speed' is not declared"));
   }

   SECTION("A graph input of a type that is not registered") {
      math.graph.RemoveNode(input);
      math.graph.AddInput({.name = "pose", .type = "anim.Pose"});
      const auto found = FindDiagnostics(math.graph, math.registry, {});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("'anim.Pose', which is not registered"));
   }
}


TEST_CASE("Validation reports child graphs that do not match their slots", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId loop = pk::CreateNode(graph, registry, "test.loop");
   pk::Node& loopNode = *graph.FindNode(loop);
   pk::Graph& body = *loopNode.FindChild("body");
   const pk::NodeId graphInput = body.GetNodes()[0].id;
   const pk::NodeId graphOutput = body.GetNodes()[1].id;
   pk::CreateLink(body, registry, {graphInput, "carried"}, {graphOutput, "next"});
   REQUIRE(pk::ValidateGraph(graph, registry).empty());

   SECTION("A missing output node") {
      body.RemoveNode(graphOutput);
      const auto found = FindDiagnostics(graph, registry, {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("has no 'graph.interfaceOutput' node"));
   }

   SECTION("A second input node") {
      const pk::NodeId second = pk::CreateNode(body, registry, pk::InterfaceInputNodeType);
      const auto found = FindDiagnostics(graph, registry, {loop, second});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("at most one 'graph.interfaceInput' node"));
   }

   SECTION("Interface pins that the slot does not have") {
      body.AddLink({.from = {graphInput, "seed"}, .to = {graphOutput, "next"}});
      const auto found = FindDiagnostics(graph, registry, {loop, graphInput}, "seed");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("'seed', which 'graph.interfaceInput' nodes do not have"));
   }

   SECTION("Interface nodes in the root graph") {
      const pk::NodeId stray = pk::CreateNode(graph, registry, pk::InterfaceOutputNodeType);
      const auto found = FindDiagnostics(graph, registry, {stray});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("belong only in graphs owned by another node"));
   }

   SECTION("An interface node the slot has no use for") {
      const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
      pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
      const pk::NodeId stray = pk::CreateNode(states, registry, pk::InterfaceInputNodeType);
      const auto found = FindDiagnostics(graph, registry, {machine, stray});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("passes no values into its graph"));
   }

   SECTION("A missing child graph") {
      loopNode.children.clear();
      const auto found = FindDiagnostics(graph, registry, {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The child graph 'body' is missing"));
   }

   SECTION("A child graph of the wrong kind") {
      loopNode.children[0].graph = pk::Graph(std::string(GraphTest::BlendKind));
      const auto found = FindDiagnostics(graph, registry, {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("is of kind 'test.blend', but must be of kind 'test.body'"));
   }

   SECTION("A child graph in a slot the node's type does not have") {
      loopNode.children.push_back({.slot = "extra", .graph = pk::Graph(std::string(GraphTest::BodyKind))});
      const auto found = FindDiagnostics(graph, registry, {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The child graph 'extra' is not one that 'test.loop' nodes have"));
   }

   SECTION("Problems deep in a hierarchy name the whole path") {
      const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
      pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
      const pk::NodeId state = pk::CreateNode(states, registry, "test.state");
      // The state's blend graph passes nothing back.
      const auto found = FindDiagnostics(graph, registry, {machine, state, pk::NodeId{1}}, "result");
      REQUIRE(found.size() == 1);
      const pk::Node& stateNode = *states.FindNode(state);
      const std::string expected = std::format("Error at '{}' > '{}' > '{}', pin 'result'", pk::GetNodeTitle(registry, *graph.FindNode(machine)), pk::GetNodeTitle(registry, stateNode), pk::GetNodeTitle(registry, *stateNode.children[0].graph.FindNode(pk::NodeId{1})));
      CHECK_THAT(found[0], ContainsSubstring(expected));
   }
}
