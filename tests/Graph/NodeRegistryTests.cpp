#include "MathNodes.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "TestNodes.h"

#include <catch2/catch_test_macros.hpp>

#include <any>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace pk = Pikzel;

namespace {

pk::NodeRegistry CreateRegistry() {
   pk::NodeRegistry registry;
   MathGraph::RegisterMathNodes(registry);
   GraphTest::RegisterTestNodes(registry);
   return registry;
}


const pk::Graph& GetChild(const pk::Graph& graph, const pk::NodeId node, const std::string_view slot) {
   const pk::Node* owner = graph.FindNode(node);
   REQUIRE(owner != nullptr);
   const pk::Graph* child = owner->FindChild(slot);
   REQUIRE(child != nullptr);
   return *child;
}


pk::Graph& GetChild(pk::Graph& graph, const pk::NodeId node, const std::string_view slot) {
   return const_cast<pk::Graph&>(GetChild(std::as_const(graph), node, slot));
}


// The id of the only node of the given type in graph.
pk::NodeId FindOnly(const pk::Graph& graph, const std::string_view type) {
   pk::NodeId found = pk::NodeId::Invalid;
   for (const pk::Node& node : graph.GetNodes()) {
      if (node.type == type) {
         REQUIRE(found == pk::NodeId::Invalid);
         found = node.id;
      }
   }
   REQUIRE(found != pk::NodeId::Invalid);
   return found;
}

}


TEST_CASE("Every registry has pin types for FieldTypes and the built-in nodes", "[Graph]") {
   const pk::NodeRegistry registry;

   const pk::PinTypeDescription* floatType = registry.FindPinType("Float");
   REQUIRE(floatType != nullptr);
   CHECK(floatType->fieldType == pk::FieldType::Float);
   CHECK(registry.FindPinType("AssetId") != nullptr);
   CHECK(registry.FindPinType("anim.Pose") == nullptr);

   const pk::NodeDescription* parameter = registry.FindNode(pk::GraphParameterNodeType);
   REQUIRE(parameter != nullptr);
   CHECK(parameter->IsAllowedIn("anything"));
   REQUIRE(parameter->FindPin(pk::GraphParameterNodePin) != nullptr);
   // Its type comes from the parameter it reads.
   CHECK(parameter->FindPin(pk::GraphParameterNodePin)->type.empty());
   CHECK(parameter->FindField("parameter") != nullptr);

   CHECK(registry.FindNode(pk::GraphInputNodeType) != nullptr);
   CHECK(registry.FindNode(pk::GraphOutputNodeType) != nullptr);
}


TEST_CASE("Node descriptions come from the builder", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();

   const pk::NodeDescription* add = registry.FindNode("math.add");
   REQUIRE(add != nullptr);
   CHECK(add->label == "Add");
   CHECK(add->category == "Math");
   CHECK(add->IsAllowedIn(MathGraph::Kind));
   CHECK_FALSE(add->IsAllowedIn(GraphTest::OuterKind));
   CHECK(registry.FindNode("math.nothing") == nullptr);

   SECTION("A bound input takes its pin type from its field") {
      const pk::PinDescription* a = add->FindPin("a");
      REQUIRE(a != nullptr);
      CHECK(a->direction == pk::PinDirection::Input);
      CHECK(a->type == "Float");
      REQUIRE(a->field.has_value());
      CHECK(add->fields[*a->field].name == "a");
   }

   SECTION("Outputs and unbound inputs have no field") {
      const pk::PinDescription* result = add->FindPin("result");
      REQUIRE(result != nullptr);
      CHECK(result->direction == pk::PinDirection::Output);
      CHECK_FALSE(result->field.has_value());

      const pk::PinDescription* value = registry.FindNode("math.output")->FindPin("value");
      REQUIRE(value != nullptr);
      CHECK(value->isRequired);
      CHECK_FALSE(value->field.has_value());
   }

   SECTION("Properties that are not inputs are fields without pins") {
      const pk::NodeDescription* constant = registry.FindNode("math.constant");
      CHECK(constant->FindField("value") != nullptr);
      CHECK(constant->FindPin("value") == nullptr);
   }

   SECTION("Properties are created with their defaults") {
      const std::any properties = registry.FindNode("math.multiply")->create();
      CHECK(std::any_cast<MathGraph::MultiplyNode>(properties).A == 1.0f);
   }

   SECTION("Child graph slots declare their interface") {
      const pk::ChildGraphSlot* body = registry.FindNode("test.loop")->FindChildGraph("body");
      REQUIRE(body != nullptr);
      CHECK(body->kind == GraphTest::BodyKind);
      REQUIRE(body->inputs.size() == 2);
      CHECK(body->inputs[0].name == "index");
      CHECK(body->inputs[0].type == "Uint32");
      REQUIRE(body->outputs.size() == 1);
      CHECK(body->outputs[0].name == "next");
   }

   SECTION("Graph kinds with link properties describe them") {
      const pk::GraphKindDescription* states = registry.FindGraphKind(GraphTest::StatesKind);
      REQUIRE(states != nullptr);
      CHECK(states->allowsCycles);
      CHECK(states->FindLinkField("duration") != nullptr);
      CHECK(states->createLinkProperties != nullptr);
      CHECK(registry.FindGraphKind(MathGraph::Kind)->createLinkProperties == nullptr);
   }
}


TEST_CASE("A math graph is built in code", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();

   // (2 x 3) + 4: a constant and an inline value multiplied, then added to an inline value.
   pk::Graph graph{std::string(MathGraph::Kind)};
   const pk::NodeId two = pk::CreateNode(graph, registry, "math.constant");
   const pk::NodeId multiply = pk::CreateNode(graph, registry, "math.multiply");
   const pk::NodeId add = pk::CreateNode(graph, registry, "math.add");
   const pk::NodeId output = pk::CreateNode(graph, registry, "math.output");

   std::any_cast<MathGraph::ConstantNode&>(graph.FindNode(two)->properties).Value = 2.0f;
   std::any_cast<MathGraph::MultiplyNode&>(graph.FindNode(multiply)->properties).B = 3.0f;
   std::any_cast<MathGraph::AddNode&>(graph.FindNode(add)->properties).B = 4.0f;

   CHECK(pk::CreateLink(graph, registry, {two, "result"}, {multiply, "a"}));
   CHECK(pk::CreateLink(graph, registry, {multiply, "result"}, {add, "a"}));
   CHECK(pk::CreateLink(graph, registry, {add, "result"}, {output, "value"}));

   CHECK(graph.GetNodes().size() == 4);
   CHECK(graph.GetLinks().size() == 3);
   // Math links carry nothing.
   CHECK_FALSE(graph.GetLinks()[0].properties.has_value());
   CHECK(graph.FindNode(two)->children.empty());
}


TEST_CASE("Nested graphs are created with their interface nodes", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   pk::Graph graph{std::string(GraphTest::OuterKind)};

   SECTION("A loop body has an input and an output node") {
      const pk::NodeId loop = pk::CreateNode(graph, registry, "test.loop");
      const pk::Graph& body = GetChild(graph, loop, "body");
      CHECK(body.GetKind() == GraphTest::BodyKind);
      REQUIRE(body.GetNodes().size() == 2);

      // Inside the body, the values passed in are outputs of graph.input, and the value passed
      // back is an input of graph.output.
      const pk::ChildGraphSlot* slot = registry.FindNode("test.loop")->FindChildGraph("body");
      const pk::NodeDescription& input = *registry.FindNode(pk::GraphInputNodeType);
      const pk::NodeDescription& output = *registry.FindNode(pk::GraphOutputNodeType);
      const std::span<const pk::PinDescription> inputPins = pk::GetNodePins(input, slot);
      const std::span<const pk::PinDescription> outputPins = pk::GetNodePins(output, slot);
      REQUIRE(inputPins.size() == 2);
      CHECK(inputPins[1].name == "carried");
      CHECK(inputPins[1].direction == pk::PinDirection::Output);
      REQUIRE(outputPins.size() == 1);
      CHECK(outputPins[0].direction == pk::PinDirection::Input);
      // In a root graph, interface nodes have no pins.
      CHECK(pk::GetNodePins(input, nullptr).empty());

      // carried + 1, passed back as next.
      pk::Graph& editableBody = GetChild(graph, loop, "body");
      const pk::NodeId graphInput = FindOnly(editableBody, pk::GraphInputNodeType);
      const pk::NodeId graphOutput = FindOnly(editableBody, pk::GraphOutputNodeType);
      const pk::NodeId add = pk::CreateNode(editableBody, registry, "test.value");
      CHECK(pk::CreateLink(editableBody, registry, {graphInput, "carried"}, {add, "value"}));
      CHECK(pk::CreateLink(editableBody, registry, {add, "result"}, {graphOutput, "next"}));
      CHECK(body.GetLinks().size() == 2);
   }

   SECTION("A state machine nests two levels, with transitions carrying properties") {
      const pk::NodeId machine = pk::CreateNode(graph, registry, "test.machine");
      pk::Graph& states = GetChild(graph, machine, "states");
      CHECK(states.GetKind() == GraphTest::StatesKind);
      // The states slot declares no interface, so the graph starts empty.
      CHECK(states.GetNodes().empty());

      const pk::NodeId idle = pk::CreateNode(states, registry, "test.state");
      const pk::NodeId walk = pk::CreateNode(states, registry, "test.state");
      CHECK(pk::CreateLink(states, registry, {idle, "out"}, {walk, "in"}));
      CHECK(pk::CreateLink(states, registry, {walk, "out"}, {idle, "in"}));

      pk::Link* transition = states.FindLink({idle, "out"}, {walk, "in"});
      REQUIRE(transition != nullptr);
      auto& properties = std::any_cast<GraphTest::Transition&>(transition->properties);
      CHECK(properties.Duration == 0.25f);
      properties.Duration = 0.5f;
      CHECK(std::any_cast<const GraphTest::Transition&>(states.FindLink({idle, "out"}, {walk, "in"})->properties).Duration == 0.5f);

      // Each state's blend graph passes one value back, so it starts with only an output node.
      pk::Graph& blend = GetChild(states, walk, "blend");
      CHECK(blend.GetKind() == GraphTest::BlendKind);
      REQUIRE(blend.GetNodes().size() == 1);
      const pk::NodeId blendOutput = FindOnly(blend, pk::GraphOutputNodeType);

      // A parameter of the root graph, read two levels down.
      graph.AddParameter(pk::CreateParameter(registry, "speed", "Float"));
      const pk::NodeId speed = pk::CreateNode(blend, registry, pk::GraphParameterNodeType);
      std::any_cast<pk::GraphParameterNode&>(blend.FindNode(speed)->properties).Parameter = "speed";
      CHECK(pk::CreateLink(blend, registry, {speed, std::string(pk::GraphParameterNodePin)}, {blendOutput, "result"}));

      // Copying the root copies everything below it.
      const pk::Graph copy = graph;
      const pk::Graph& copiedBlend = GetChild(GetChild(copy, machine, "states"), walk, "blend");
      CHECK(copiedBlend.GetLinks().size() == 1);
      CHECK(std::any_cast<const pk::GraphParameterNode&>(copiedBlend.FindNode(speed)->properties).Parameter == "speed");
   }
}


TEST_CASE("Parameters are created with their pin type's default value", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();

   const pk::GraphParameter speed = pk::CreateParameter(registry, "speed", "Float");
   CHECK(speed.type == "Float");
   CHECK(std::any_cast<float>(speed.defaultValue) == 0.0f);
   CHECK(std::any_cast<bool>(pk::CreateParameter(registry, "jump", "Bool").defaultValue) == false);
   CHECK(std::any_cast<uint32_t>(pk::CreateParameter(registry, "seed", "Uint32").defaultValue) == 0);

   // A pin type with no FieldType has no value that can be written down.
   CHECK_FALSE(pk::CreateParameter(registry, "flow", "test.Flow").defaultValue.has_value());
}


TEST_CASE("Every value pin type's parameter can be edited as a field", "[Graph]") {
   const pk::NodeRegistry registry = CreateRegistry();
   for (const pk::PinTypeDescription& type : registry.GetPinTypes()) {
      if (!type.fieldType || type.fieldType == pk::FieldType::Enum) {
         continue;
      }
      INFO(type.name);
      // The default value must be held as the field type's own C++ type, which the field's
      // access casts to: a std::any holding something that only converts to it (as RTM's
      // vector_zero() does) is not found.
      pk::GraphParameter parameter = pk::CreateParameter(registry, "value", type.name);
      const std::optional<pk::FieldDescription> field = pk::MakeParameterField(registry, parameter);
      REQUIRE(field);
      CHECK(field->access(&parameter.defaultValue) != nullptr);
   }
}
