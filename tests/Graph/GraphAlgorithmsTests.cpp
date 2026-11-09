#include "Graph/GraphTestNodes.h"
#include "MathNodes.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <any>
#include <optional>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

// A graph of generic nodes linked as given, by index into the nodes added.
pk::Graph MakeChain(const std::size_t nodeCount, const std::vector<std::pair<std::size_t, std::size_t>>& links) {
   pk::Graph graph("test.outer");
   std::vector<pk::NodeId> ids;
   for (std::size_t i = 0; i < nodeCount; ++i) {
      ids.push_back(graph.AddNode("test.value", {}));
   }
   for (const auto& [from, to] : links) {
      graph.AddLink({.from = {ids[from], "result"}, .to = {ids[to], "value"}});
   }
   return graph;
}


std::size_t PositionOf(const std::vector<pk::NodeId>& order, const uint32_t id) {
   return static_cast<std::size_t>(std::ranges::find(order, pk::NodeId{id}) - order.begin());
}

}


TEST_CASE("Topological order puts every node after the nodes linked into it", "[Graph]") {
   SECTION("Nodes added in reverse order of evaluation") {
      // 3 -> 2 -> 1
      const pk::Graph graph = MakeChain(3, {{2, 1}, {1, 0}});
      const std::optional<std::vector<pk::NodeId>> order = pk::SortTopologically(graph);
      REQUIRE(order.has_value());
      CHECK(*order == std::vector{pk::NodeId{3}, pk::NodeId{2}, pk::NodeId{1}});
   }

   SECTION("A diamond, and a node with no links") {
      // 1 -> 2, 1 -> 3, 2 -> 4, 3 -> 4; 5 alone
      const pk::Graph graph = MakeChain(5, {{0, 1}, {0, 2}, {1, 3}, {2, 3}});
      const std::optional<std::vector<pk::NodeId>> order = pk::SortTopologically(graph);
      REQUIRE(order.has_value());
      REQUIRE(order->size() == 5);
      CHECK(PositionOf(*order, 1) < PositionOf(*order, 2));
      CHECK(PositionOf(*order, 1) < PositionOf(*order, 3));
      CHECK(PositionOf(*order, 2) < PositionOf(*order, 4));
      CHECK(PositionOf(*order, 3) < PositionOf(*order, 4));
      // Independent nodes keep the graph's order, so the result is deterministic.
      CHECK(*order == std::vector{pk::NodeId{1}, pk::NodeId{5}, pk::NodeId{2}, pk::NodeId{3}, pk::NodeId{4}});
   }

   SECTION("There is no order when the links form a cycle") {
      CHECK_FALSE(pk::SortTopologically(MakeChain(3, {{0, 1}, {1, 2}, {2, 0}})).has_value());
   }
}


TEST_CASE("Cycles are found with the nodes involved", "[Graph]") {
   CHECK(pk::FindCycle(MakeChain(3, {{0, 1}, {1, 2}})).empty());

   // 1 -> 2 -> 3 -> 4 -> 2: the cycle is 2, 3, 4, and 1 only leads into it.
   const std::vector<pk::NodeId> cycle = pk::FindCycle(MakeChain(4, {{0, 1}, {1, 2}, {2, 3}, {3, 1}}));
   CHECK(cycle == std::vector{pk::NodeId{2}, pk::NodeId{3}, pk::NodeId{4}});

   // A node linked to itself.
   CHECK(pk::FindCycle(MakeChain(2, {{1, 1}})) == std::vector{pk::NodeId{2}});
}


TEST_CASE("Inputs resolve to a link, an inline value, or nothing", "[Graph]") {
   pk::NodeRegistry registry;
   MathGraph::RegisterMathNodes(registry);

   pk::Graph graph{std::string(MathGraph::Kind)};
   const pk::NodeId constant = pk::CreateNode(graph, registry, "math.constant");
   const pk::NodeId add = pk::CreateNode(graph, registry, "math.add");
   const pk::NodeId output = pk::CreateNode(graph, registry, "math.output");
   pk::CreateLink(graph, registry, {constant, "result"}, {add, "a"});

   const pk::NodeDescription& addDescription = *registry.FindNode("math.add");
   const pk::InputSource a = pk::ResolveInput(graph, add, addDescription, *addDescription.FindPin("a"));
   CHECK(a.IsLinked());
   CHECK(a.link->from == pk::PinRef{constant, "result"});

   const pk::InputSource b = pk::ResolveInput(graph, add, addDescription, *addDescription.FindPin("b"));
   CHECK(b.IsInline());
   CHECK(b.field->name == "b");

   const pk::NodeDescription& outputDescription = *registry.FindNode("math.output");
   const pk::InputSource value = pk::ResolveInput(graph, output, outputDescription, *outputDescription.FindPin("value"));
   CHECK_FALSE(value.IsLinked());
   CHECK_FALSE(value.IsInline());

   CHECK(pk::FindLinksTo(graph, {add, "a"}).size() == 1);
   CHECK(pk::FindLinksTo(graph, {add, "b"}).empty());
}


TEST_CASE("A parameter node's pin has its parameter's type", "[Graph]") {
   const pk::NodeRegistry registry;
   pk::Graph graph("test.outer");
   graph.AddParameter(pk::CreateParameter(registry, "jump", "Bool"));
   const pk::NodeId parameter = pk::CreateNode(graph, registry, pk::GraphParameterNodeType);
   const pk::Node& node = *graph.FindNode(parameter);
   const pk::PinDescription& pin = *registry.FindNode(pk::GraphParameterNodeType)->FindPin(pk::GraphParameterNodePin);

   CHECK(pk::ResolvePinType(graph, node, pin).empty());
   std::any_cast<pk::GraphParameterNode&>(graph.FindNode(parameter)->properties).Parameter = "jump";
   CHECK(pk::ResolvePinType(graph, node, pin) == "Bool");
}


TEST_CASE("Every nested graph is visited, with its path and slot", "[Graph]") {
   pk::NodeRegistry registry;
   GraphTest::RegisterTestNodes(registry);

   pk::Graph graph{std::string(GraphTest::OuterKind)};
   const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
   pk::Graph& states = *graph.FindNode(machine)->FindChild("states");
   const pk::NodeId state = pk::CreateNode(states, registry, "test.state");

   std::vector<std::string> kinds;
   std::vector<std::vector<pk::NodeId>> paths;
   std::vector<std::string> slots;
   pk::ForEachGraph(graph, registry, [&](const pk::GraphVisit& visit) {
      kinds.push_back(visit.graph.GetKind());
      paths.emplace_back(visit.path.begin(), visit.path.end());
      slots.push_back(visit.slot != nullptr ? std::string(visit.slot->name) : std::string());
   });

   CHECK(kinds == std::vector<std::string>{"test.outer", "test.states", "test.blend"});
   CHECK(paths == std::vector<std::vector<pk::NodeId>>{{}, {machine}, {machine, state}});
   CHECK(slots == std::vector<std::string>{"", "states", "blend"});
}
