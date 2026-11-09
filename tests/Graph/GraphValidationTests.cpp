#include "Graph/GraphTestNodes.h"
#include "MathNodes.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <any>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;

namespace {

pk::NodeRegistry CreateRegistry() {
   pk::NodeRegistry registry;
   MathGraph::RegisterMathNodes(registry);
   GraphTest::RegisterTestNodes(registry);
   return registry;
}


// The diagnostics about the node at path (and pin, if given), formatted, for checking messages.
std::vector<std::string> FindDiagnostics(const std::vector<pk::Diagnostic>& diagnostics, const std::vector<pk::NodeId>& path, const std::string_view pin = {}) {
   std::vector<std::string> found;
   for (const pk::Diagnostic& diagnostic : diagnostics) {
      if (diagnostic.path == path && (pin.empty() || diagnostic.pin == pin)) {
         found.push_back(pk::FormatDiagnostic(diagnostic));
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
   CHECK(pk::FormatDiagnostic({.path = {pk::NodeId{4}, pk::NodeId{2}}, .pin = "a", .message = "Broken"}) == "Error at node 4 > 2, pin 'a': Broken");
   CHECK(pk::FormatDiagnostic({.severity = pk::DiagnosticSeverity::Warning, .message = "Odd"}) == "Warning: Odd");
   CHECK(pk::HasErrors({{.severity = pk::DiagnosticSeverity::Warning}, {}}));
   CHECK_FALSE(pk::HasErrors({{.severity = pk::DiagnosticSeverity::Warning}}));
}


TEST_CASE("Validation reports problems with nodes", "[Graph]") {
   MathGraphFixture math;

   SECTION("Unknown node types") {
      const pk::NodeId unknown = math.graph.AddNode("math.sqrt", {});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {unknown});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("'math.sqrt' is not registered"));
   }

   SECTION("Nodes not allowed in the graph's kind") {
      const pk::NodeId state = pk::CreateNode(math.graph, math.registry, "test.state");
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {state});
      REQUIRE_FALSE(found.empty());
      CHECK_THAT(found[0], ContainsSubstring("'test.state' nodes are not allowed in graphs of kind 'math'"));
   }

   SECTION("Unknown graph kinds") {
      const pk::Graph graph("math.extended");
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, math.registry), {});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("graph kind 'math.extended' is not registered"));
   }
}


TEST_CASE("Validation reports problems with links", "[Graph]") {
   MathGraphFixture math;

   SECTION("Links to pins that do not exist") {
      math.graph.AddLink({.from = {math.two, "noSuchOutput"}, .to = {math.add, "b"}});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {math.two}, "noSuchOutput");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("which 'math.constant' nodes do not have"));
   }

   SECTION("Links that run the wrong way") {
      math.graph.AddLink({.from = {math.add, "b"}, .to = {math.multiply, "b"}});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {math.add}, "b");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("which is an input"));
   }

   SECTION("Links between pins of different types") {
      math.graph.AddParameter(pk::CreateParameter(math.registry, "isOn", "Bool"));
      const pk::NodeId parameter = pk::CreateNode(math.graph, math.registry, pk::GraphParameterNodeType);
      std::any_cast<pk::GraphParameterNode&>(math.graph.FindNode(parameter)->properties).Parameter = "isOn";
      pk::CreateLink(math.graph, math.registry, {parameter, std::string(pk::GraphParameterNodePin)}, {math.add, "b"});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {math.add}, "b");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("A 'Bool' output cannot be linked to the 'Float' input 'b'"));
   }

   SECTION("Too many links into an input") {
      pk::CreateLink(math.graph, math.registry, {math.two, "result"}, {math.add, "a"});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {math.add}, "a");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("accepts one link, but has 2"));
   }

   SECTION("Required inputs that are not linked") {
      math.graph.RemoveLinksTo({math.output, "value"});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {math.output}, "value");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("must be linked"));
   }

   SECTION("Cycles, in kinds that do not allow them") {
      // add -> multiply -> add
      pk::CreateLink(math.graph, math.registry, {math.add, "result"}, {math.multiply, "b"});
      const std::vector<pk::Diagnostic> diagnostics = pk::ValidateGraph(math.graph, math.registry);
      const auto onAdd = FindDiagnostics(diagnostics, {math.add});
      const auto onMultiply = FindDiagnostics(diagnostics, {math.multiply});
      REQUIRE(onAdd.size() == 1);
      REQUIRE(onMultiply.size() == 1);
      CHECK_THAT(onAdd[0], ContainsSubstring("The links form a cycle (2 > 3 > 2)"));
      CHECK(FindDiagnostics(diagnostics, {math.two}).empty());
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
      UNSCOPED_INFO(pk::FormatDiagnostic(diagnostic));
   }
   CHECK(diagnostics.empty());
}


TEST_CASE("Validation reports parameter problems", "[Graph]") {
   MathGraphFixture math;
   const pk::NodeId parameter = pk::CreateNode(math.graph, math.registry, pk::GraphParameterNodeType);

   SECTION("A parameter node with no parameter chosen") {
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {parameter});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("No parameter is chosen"));
   }

   SECTION("A parameter node naming a parameter that is not declared") {
      std::any_cast<pk::GraphParameterNode&>(math.graph.FindNode(parameter)->properties).Parameter = "speed";
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {parameter});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The parameter 'speed' is not declared"));
   }

   SECTION("A parameter of a type that is not registered") {
      math.graph.RemoveNode(parameter);
      math.graph.AddParameter({.name = "pose", .type = "anim.Pose"});
      const auto found = FindDiagnostics(pk::ValidateGraph(math.graph, math.registry), {});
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
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("has no 'graph.output' node"));
   }

   SECTION("A second input node") {
      const pk::NodeId second = pk::CreateNode(body, registry, pk::GraphInputNodeType);
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop, second});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("at most one 'graph.input' node"));
   }

   SECTION("Interface pins that the slot does not have") {
      body.AddLink({.from = {graphInput, "seed"}, .to = {graphOutput, "next"}});
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop, graphInput}, "seed");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("'seed', which 'graph.input' nodes do not have"));
   }

   SECTION("Interface nodes in the root graph") {
      const pk::NodeId stray = pk::CreateNode(graph, registry, pk::GraphOutputNodeType);
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {stray});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("belong only in graphs owned by another node"));
   }

   SECTION("An interface node the slot has no use for") {
      const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
      pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
      const pk::NodeId stray = pk::CreateNode(states, registry, pk::GraphInputNodeType);
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {machine, stray});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("passes no values into its graph"));
   }

   SECTION("A missing child graph") {
      loopNode.children.clear();
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The child graph 'body' is missing"));
   }

   SECTION("A child graph of the wrong kind") {
      loopNode.children[0].graph = pk::Graph(std::string(GraphTest::BlendKind));
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("is of kind 'test.blend', but must be of kind 'test.body'"));
   }

   SECTION("A child graph in a slot the node's type does not have") {
      loopNode.children.push_back({.slot = "extra", .graph = pk::Graph(std::string(GraphTest::BodyKind))});
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {loop});
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("The child graph 'extra' is not one that 'test.loop' nodes have"));
   }

   SECTION("Problems deep in a hierarchy name the whole path") {
      const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
      pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
      const pk::NodeId state = pk::CreateNode(states, registry, "test.state");
      // The state's blend graph passes nothing back.
      const auto found = FindDiagnostics(pk::ValidateGraph(graph, registry), {machine, state, pk::NodeId{1}}, "result");
      REQUIRE(found.size() == 1);
      CHECK_THAT(found[0], ContainsSubstring("Error at node 2 > 1 > 1, pin 'result'"));
   }
}
