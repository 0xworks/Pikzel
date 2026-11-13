#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "TestNodes.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <any>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

struct ListElement {
   float Weight = 1.0f;
};

// A node with a pin list: a Float input for each of its elements, each with a weight.
struct ListNode {
   std::vector<ListElement> Items = {{0.0f}, {1.0f}};
};


struct PinListFixture {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(GraphTest::OuterKind)};
   pk::NodeId list = pk::NodeId::Invalid;

   PinListFixture() {
      GraphTest::RegisterTestNodes(registry);
      registry.RegisterNode<ListNode>("test.list", {.graphKinds = {GraphTest::OuterKind}})
         .InputList<&ListNode::Items>("items", "Float", {pk::MakeField<&ListElement::Weight>("weight")}, {.label = "Item", .isRequired = true})
         .Output("result", "Float");
      list = pk::CreateNode(graph, registry, "test.list");
   }

   ListNode& GetList() {
      return std::any_cast<ListNode&>(graph.FindNode(list)->properties);
   }

   pk::NodeId AddValue() {
      return pk::CreateNode(graph, registry, "test.value");
   }

   std::vector<pk::Diagnostic> GetListDiagnostics() const {
      std::vector<pk::Diagnostic> diagnostics = pk::ValidateGraph(graph, registry);
      std::erase_if(diagnostics, [&](const pk::Diagnostic& diagnostic) {
         return diagnostic.path != std::vector{list};
      });
      return diagnostics;
   }
};

}


TEST_CASE("A pin list has a pin for each element of its list", "[Graph]") {
   PinListFixture fixture;
   const pk::NodeDescription& description = *fixture.registry.FindNode("test.list");
   const std::any& properties = fixture.graph.FindNode(fixture.list)->properties;

   const pk::PinDescription* items = description.FindPin("items");
   REQUIRE(items != nullptr);
   REQUIRE(items->listField.has_value());
   CHECK(description.fields[*items->listField].type == pk::FieldType::List);
   CHECK(pk::GetListPinCount(description, *items, properties) == 2);

   CHECK(pk::FindNodePin(description, nullptr, properties, "items.0") == items);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items.1") == items);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items.2") == nullptr);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items") == nullptr);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items.01") == nullptr);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items.") == nullptr);
   CHECK(pk::FindNodePin(description, nullptr, properties, "items.x") == nullptr);
   CHECK(pk::FindNodePin(description, nullptr, properties, "result") == description.FindPin("result"));
}


TEST_CASE("Each pin of a pin list is validated as an input of its own", "[Graph]") {
   PinListFixture fixture;

   // Both items are required, and neither is linked.
   std::vector<pk::Diagnostic> diagnostics = fixture.GetListDiagnostics();
   REQUIRE(diagnostics.size() == 2);
   CHECK(diagnostics[0].pin == "items.0");
   CHECK(diagnostics[1].pin == "items.1");

   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddValue(), "result"}, {fixture.list, "items.0"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {fixture.AddValue(), "result"}, {fixture.list, "items.1"}));
   CHECK(fixture.GetListDiagnostics().empty());

   // An element the list does not have cannot be linked, and a link to one is reported.
   const pk::NodeId value = fixture.AddValue();
   CHECK(pk::CheckNewLink(fixture.graph, fixture.graph, nullptr, fixture.registry, {value, "result"}, {fixture.list, "items.2"}).has_value());
   REQUIRE(fixture.graph.AddLink({.from = {value, "result"}, .to = {fixture.list, "items.2"}}));
   diagnostics = fixture.GetListDiagnostics();
   REQUIRE(diagnostics.size() == 1);
   CHECK(diagnostics[0].pin == "items.2");

   // Adding an element gives the link a pin to end at.
   fixture.GetList().Items.push_back({});
   CHECK(fixture.GetListDiagnostics().empty());
}


TEST_CASE("Removing an element of a pin list moves the links of the elements after it", "[Graph]") {
   PinListFixture fixture;
   fixture.GetList().Items = {{0.0f}, {1.0f}, {2.0f}};
   const pk::NodeId a = fixture.AddValue();
   const pk::NodeId b = fixture.AddValue();
   const pk::NodeId c = fixture.AddValue();
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {a, "result"}, {fixture.list, "items.0"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {b, "result"}, {fixture.list, "items.1"}));
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {c, "result"}, {fixture.list, "items.2"}));

   REQUIRE(pk::RemoveListElement(fixture.graph, fixture.registry, fixture.list, "items", 1));
   REQUIRE(fixture.GetList().Items.size() == 2);
   CHECK(fixture.GetList().Items[0].Weight == 0.0f);
   CHECK(fixture.GetList().Items[1].Weight == 2.0f);
   CHECK(fixture.graph.GetLinks().size() == 2);
   CHECK(fixture.graph.FindLink({a, "result"}, {fixture.list, "items.0"}) != nullptr);
   CHECK(fixture.graph.FindLink({c, "result"}, {fixture.list, "items.1"}) != nullptr);
   CHECK(fixture.GetListDiagnostics().empty());

   CHECK_FALSE(pk::RemoveListElement(fixture.graph, fixture.registry, fixture.list, "items", 2));
   CHECK_FALSE(pk::RemoveListElement(fixture.graph, fixture.registry, fixture.list, "nothing", 0));
}


TEST_CASE("A pin list's elements and links survive a round trip", "[Graph]") {
   PinListFixture fixture;
   fixture.GetList().Items = {{0.25f}, {0.5f}, {0.75f}};
   const pk::NodeId value = fixture.AddValue();
   REQUIRE(pk::CreateLink(fixture.graph, fixture.registry, {value, "result"}, {fixture.list, "items.2"}));

   const std::string text = pk::SerializeGraph(fixture.graph, fixture.registry);
   std::vector<pk::Diagnostic> diagnostics;
   const pk::Graph loaded = pk::DeserializeGraph(text, fixture.registry, diagnostics);
   CHECK(diagnostics.empty());
   const auto& items = std::any_cast<const ListNode&>(loaded.FindNode(fixture.list)->properties).Items;
   REQUIRE(items.size() == 3);
   CHECK(items[0].Weight == 0.25f);
   CHECK(items[2].Weight == 0.75f);
   CHECK(loaded.FindLink({value, "result"}, {fixture.list, "items.2"}) != nullptr);
   CHECK(pk::SerializeGraph(loaded, fixture.registry) == text);
}
