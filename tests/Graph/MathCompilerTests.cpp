#include "MathCompiler.h"
#include "MathNodes.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <catch2/catch_test_macros.hpp>

#include <any>
#include <optional>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

// (2 x 3) + 4: a constant node, an inline value on multiply's b, and one on add's b.
struct MathGraphFixture {
   pk::NodeRegistry registry;
   pk::Graph graph{std::string(MathGraph::Kind)};
   pk::NodeId two = pk::NodeId::Invalid;
   pk::NodeId multiply = pk::NodeId::Invalid;
   pk::NodeId add = pk::NodeId::Invalid;
   pk::NodeId output = pk::NodeId::Invalid;

   MathGraphFixture() {
      MathGraph::RegisterMathNodes(registry);
      two = pk::CreateNode(graph, registry, "math.constant");
      multiply = pk::CreateNode(graph, registry, "math.multiply");
      add = pk::CreateNode(graph, registry, "math.add");
      output = pk::CreateNode(graph, registry, "math.output");
      std::any_cast<MathGraph::ConstantNode&>(graph.FindNode(two)->properties).Value = 2.0f;
      std::any_cast<MathGraph::MultiplyNode&>(graph.FindNode(multiply)->properties).B = 3.0f;
      std::any_cast<MathGraph::AddNode&>(graph.FindNode(add)->properties).B = 4.0f;
      pk::CreateLink(graph, registry, {two, "result"}, {multiply, "a"});
      pk::CreateLink(graph, registry, {multiply, "result"}, {add, "a"});
      pk::CreateLink(graph, registry, {add, "result"}, {output, "value"});
   }
};

}


TEST_CASE("The math graph evaluates (2 x 3) + 4 to 10", "[Graph]") {
   const MathGraphFixture math;
   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<MathGraph::CompiledMathGraph> compiled = MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics);
   REQUIRE(compiled.has_value());
   CHECK(diagnostics.empty());

   MathGraph::MathGraphInstance instance(*compiled);
   CHECK(instance.Evaluate() == 10.0f);
   // Evaluating again gives the same result: nothing in the compiled graph changed.
   CHECK(instance.Evaluate() == 10.0f);
}


TEST_CASE("Values change without recompiling", "[Graph]") {
   MathGraphFixture math;
   std::vector<pk::Diagnostic> diagnostics;
   std::optional<MathGraph::CompiledMathGraph> compiled = MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics);
   REQUIRE(compiled.has_value());
   MathGraph::MathGraphInstance instance(*compiled);

   SECTION("An inline input value") {
      // (2 x 5) + 4
      CHECK(compiled->SetConstant(math.multiply, "b", 5.0f));
      CHECK(instance.Evaluate() == 14.0f);
   }

   SECTION("A constant node's value") {
      // (7 x 3) + 4
      CHECK(compiled->SetConstant(math.two, "value", 7.0f));
      CHECK(instance.Evaluate() == 25.0f);
   }

   SECTION("A linked input is not a constant") {
      CHECK_FALSE(compiled->SetConstant(math.add, "a", 100.0f));
      CHECK(instance.Evaluate() == 10.0f);
   }
}


TEST_CASE("Parameters are set per instance", "[Graph]") {
   MathGraphFixture math;
   // (2 x scale) + 4, with scale defaulting to 3.
   math.graph.AddParameter({.name = "scale", .type = "Float", .defaultValue = 3.0f});
   const pk::NodeId scale = pk::CreateNode(math.graph, math.registry, pk::GraphParameterNodeType);
   std::any_cast<pk::GraphParameterNode&>(math.graph.FindNode(scale)->properties).Parameter = "scale";
   pk::CreateLink(math.graph, math.registry, {scale, std::string(pk::GraphParameterNodePin)}, {math.multiply, "b"});

   std::vector<pk::Diagnostic> diagnostics;
   const std::optional<MathGraph::CompiledMathGraph> compiled = MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics);
   REQUIRE(compiled.has_value());

   MathGraph::MathGraphInstance first(*compiled);
   MathGraph::MathGraphInstance second(*compiled);
   CHECK(first.Evaluate() == 10.0f);

   CHECK(first.SetParameter("scale", 10.0f));
   CHECK_FALSE(first.SetParameter("noSuchParameter", 1.0f));
   CHECK(first.Evaluate() == 24.0f);
   // One compiled graph, shared: the other instance keeps its own value.
   CHECK(second.Evaluate() == 10.0f);
}


TEST_CASE("Graphs that are not valid do not compile", "[Graph]") {
   MathGraphFixture math;
   std::vector<pk::Diagnostic> diagnostics;

   SECTION("A validation error") {
      math.graph.RemoveLinksTo({math.output, "value"});
      CHECK_FALSE(MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics).has_value());
      CHECK_FALSE(diagnostics.empty());
   }

   SECTION("No output node") {
      math.graph.RemoveNode(math.output);
      CHECK_FALSE(MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics).has_value());
      REQUIRE(diagnostics.size() == 1);
      CHECK(diagnostics[0].message == "A math graph needs an output node");
   }

   SECTION("Two output nodes") {
      const pk::NodeId second = pk::CreateNode(math.graph, math.registry, "math.output");
      pk::CreateLink(math.graph, math.registry, {math.two, "result"}, {second, "value"});
      CHECK_FALSE(MathGraph::CompileMathGraph(math.graph, math.registry, diagnostics).has_value());
      REQUIRE(diagnostics.size() == 1);
      CHECK(diagnostics[0].message == "A math graph has one output node");
   }
}
