#include "Pikzel/Graph/Graph.h"

#include <catch2/catch_test_macros.hpp>

#include <any>
#include <array>
#include <string>

namespace pk = Pikzel;

// The graph model on its own, without a registry: node types are only names to it.


TEST_CASE("Nodes get increasing ids that are never reused", "[Graph]") {
   pk::Graph graph("test.outer");
   const pk::NodeId a = graph.AddNode("test.value", {});
   const pk::NodeId b = graph.AddNode("test.value", {});
   CHECK(a == pk::NodeId{1});
   CHECK(b == pk::NodeId{2});

   graph.RemoveNode(b);
   CHECK(graph.FindNode(b) == nullptr);
   CHECK(graph.AddNode("test.value", {}) == pk::NodeId{3});
   CHECK(graph.GetNodes().size() == 2);
}


TEST_CASE("Links join pins of nodes in the graph", "[Graph]") {
   pk::Graph graph("test.outer");
   const pk::NodeId a = graph.AddNode("test.value", {});
   const pk::NodeId b = graph.AddNode("test.value", {});

   CHECK(graph.AddLink({.from = {a, "result"}, .to = {b, "value"}}));
   CHECK(graph.FindLink({a, "result"}, {b, "value"}) != nullptr);

   SECTION("The same two pins are linked once") {
      CHECK_FALSE(graph.AddLink({.from = {a, "result"}, .to = {b, "value"}}));
      CHECK(graph.GetLinks().size() == 1);
   }

   SECTION("Links to nodes not in the graph, or to unnamed pins, are refused") {
      CHECK_FALSE(graph.AddLink({.from = {pk::NodeId{99}, "result"}, .to = {b, "value"}}));
      CHECK_FALSE(graph.AddLink({.from = {a, "result"}, .to = {pk::NodeId::Invalid, "value"}}));
      CHECK_FALSE(graph.AddLink({.from = {a, ""}, .to = {b, "other"}}));
      CHECK(graph.GetLinks().size() == 1);
   }

   SECTION("Pins are not checked: that is validation's job") {
      CHECK(graph.AddLink({.from = {a, "noSuchPin"}, .to = {b, "value"}}));
   }

   SECTION("Removing a link") {
      CHECK(graph.RemoveLink({a, "result"}, {b, "value"}));
      CHECK_FALSE(graph.RemoveLink({a, "result"}, {b, "value"}));
      CHECK(graph.GetLinks().empty());
   }

   SECTION("Removing every link into an input") {
      const pk::NodeId c = graph.AddNode("test.value", {});
      graph.AddLink({.from = {c, "result"}, .to = {b, "value"}});
      graph.AddLink({.from = {c, "result"}, .to = {a, "value"}});
      graph.RemoveLinksTo({b, "value"});
      REQUIRE(graph.GetLinks().size() == 1);
      CHECK(graph.GetLinks()[0].to == pk::PinRef{a, "value"});
   }

   SECTION("Removing a node removes its links and its layout position") {
      graph.GetLayout().positions[a] = {10.0f, 20.0f};
      graph.RemoveNode(a);
      CHECK(graph.GetLinks().empty());
      CHECK_FALSE(graph.GetLayout().positions.contains(a));
   }
}


TEST_CASE("Parameters are declared once by name", "[Graph]") {
   pk::Graph graph("test.outer");
   CHECK(graph.AddParameter({.name = "speed", .type = "Float", .defaultValue = 2.0f, .max = 10.0f, .unit = "m/s"}));
   CHECK_FALSE(graph.AddParameter({.name = "speed", .type = "Bool"}));

   const pk::GraphParameter* speed = graph.FindParameter("speed");
   REQUIRE(speed != nullptr);
   CHECK(speed->type == "Float");
   CHECK(std::any_cast<float>(speed->defaultValue) == 2.0f);
   CHECK(speed->unit == "m/s");

   CHECK(graph.RemoveParameter("speed"));
   CHECK_FALSE(graph.RemoveParameter("speed"));
   CHECK(graph.GetParameters().empty());
}


TEST_CASE("A graph is a value: copies are independent, child graphs included", "[Graph]") {
   pk::Graph graph("test.outer");
   const pk::NodeId owner = graph.AddNode("test.loop", {});
   pk::Graph body("test.body");
   const pk::NodeId inner = body.AddNode("test.value", 1.0f);
   graph.FindNode(owner)->children.push_back({.slot = "body", .graph = std::move(body)});
   graph.GetLayout().positions[owner] = {1.0f, 2.0f};

   pk::Graph copy = graph;
   copy.FindNode(owner)->FindChild("body")->FindNode(inner)->properties = 5.0f;
   copy.GetLayout().positions[owner] = {3.0f, 4.0f};
   copy.AddNode("test.value", {});

   const pk::Node* original = graph.FindNode(owner)->FindChild("body")->FindNode(inner);
   CHECK(std::any_cast<float>(original->properties) == 1.0f);
   CHECK(graph.GetLayout().positions.at(owner) == std::array{1.0f, 2.0f});
   CHECK(graph.GetNodes().size() == 1);
   CHECK(copy.GetNodes().size() == 2);
   CHECK(graph.FindNode(owner)->FindChild("noSuchSlot") == nullptr);
}
