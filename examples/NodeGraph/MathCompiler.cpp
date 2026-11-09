#include "MathCompiler.h"
#include "MathNodes.h"

#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <any>
#include <array>
#include <cassert>
#include <cstddef>
#include <format>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace MathGraph {

namespace {

// The runtime form of each kind of node that computes something: typed inputs and outputs, and
// a static function from one to the other. These know nothing of graphs, pins or slots, which
// keeps the arithmetic easy to read and to test on its own.
//
// InputMembers and OutputMembers list the fields in the order of CompiledNode's inputs and
// outputs, which is how ExecuteNode moves values between the slots and the structs.
struct AddOperation {
   struct Inputs {
      float A = 0.0f;
      float B = 0.0f;
   };
   struct Outputs {
      float Result = 0.0f;
   };
   static constexpr std::array InputMembers = {&Inputs::A, &Inputs::B};
   static constexpr std::array OutputMembers = {&Outputs::Result};

   static Outputs Execute(const Inputs& inputs) {
      return {.Result = inputs.A + inputs.B};
   }
};

struct MultiplyOperation {
   struct Inputs {
      float A = 0.0f;
      float B = 0.0f;
   };
   struct Outputs {
      float Result = 0.0f;
   };
   static constexpr std::array InputMembers = {&Inputs::A, &Inputs::B};
   static constexpr std::array OutputMembers = {&Outputs::Result};

   static Outputs Execute(const Inputs& inputs) {
      return {.Result = inputs.A * inputs.B};
   }
};


// Instantiated once per operation, and stored in each CompiledNode as a plain function pointer.
// It gathers the node's input slots into the operation's Inputs, runs it, and scatters its
// Outputs into the node's output slots. This is the one place where the operation's type is
// erased, as ComponentRegistry erases component types: evaluation calls the pointer without
// knowing which operation it runs, and the operation never sees a slot.
template<typename Operation>
void ExecuteNode(const CompiledNode& node, const std::span<float> values) {
   static_assert(Operation::InputMembers.size() <= std::tuple_size_v<decltype(CompiledNode::inputs)>);
   static_assert(Operation::OutputMembers.size() <= std::tuple_size_v<decltype(CompiledNode::outputs)>);

   typename Operation::Inputs inputs;
   for (std::size_t i = 0; i < Operation::InputMembers.size(); ++i) {
      inputs.*Operation::InputMembers[i] = values[node.inputs[i]];
   }
   const typename Operation::Outputs outputs = Operation::Execute(inputs);
   for (std::size_t i = 0; i < Operation::OutputMembers.size(); ++i) {
      values[node.outputs[i]] = outputs.*Operation::OutputMembers[i];
   }
}


// While compiling, values are numbered within their own range: the slots' final numbers depend
// on how many constants and parameters there are, which is only known at the end.
struct ValueRef {
   enum class Range {
      Constant,
      Parameter,
      Output,
   };
   Range range = Range::Constant;
   uint32_t index = 0;
};

struct PendingNode {
   void (*execute)(const CompiledNode& node, std::span<float> values) = nullptr;
   std::array<ValueRef, 2> inputs = {};
   ValueRef output;
};

}


bool CompiledMathGraph::SetConstant(const Pikzel::NodeId node, const std::string_view field, const float value) {
   for (std::size_t i = 0; i < m_ConstantKeys.size(); ++i) {
      if (m_ConstantKeys[i].node == node && m_ConstantKeys[i].field == field) {
         m_Constants[i] = value;
         return true;
      }
   }
   return false;
}


std::optional<Slot> CompiledMathGraph::FindParameter(const std::string_view name) const {
   const auto parameter = std::ranges::find(m_ParameterNames, name);
   if (parameter == m_ParameterNames.end()) {
      return std::nullopt;
   }
   return static_cast<Slot>(m_Constants.size() + static_cast<std::size_t>(parameter - m_ParameterNames.begin()));
}


std::optional<CompiledMathGraph> CompileMathGraph(const Pikzel::Graph& graph, const Pikzel::NodeRegistry& registry, std::vector<Pikzel::Diagnostic>& diagnostics) {
   const std::vector<Pikzel::Diagnostic> validation = Pikzel::ValidateGraph(graph, registry);
   diagnostics.insert(diagnostics.end(), validation.begin(), validation.end());
   if (Pikzel::HasErrors(validation)) {
      return std::nullopt;
   }
   const auto error = [&diagnostics](std::vector<Pikzel::NodeId> path, std::string message) {
      diagnostics.push_back({.severity = Pikzel::DiagnosticSeverity::Error, .path = std::move(path), .message = std::move(message)});
   };
   if (graph.GetKind() != Kind) {
      error({}, std::format("Only '{}' graphs can be compiled as math graphs, not '{}'", Kind, graph.GetKind()));
      return std::nullopt;
   }
   // Validation has reported any cycle, as math graphs do not allow them.
   const std::optional<std::vector<Pikzel::NodeId>> order = Pikzel::SortTopologically(graph);
   assert(order.has_value());

   CompiledMathGraph compiled;

   // Every Float parameter gets a slot. Others cannot reach a Float input without a type error,
   // which validation would have reported.
   for (const Pikzel::GraphParameter& parameter : graph.GetParameters()) {
      if (parameter.type == "Float") {
         compiled.m_ParameterNames.push_back(parameter.name);
         const float* defaultValue = std::any_cast<float>(&parameter.defaultValue);
         compiled.m_ParameterDefaults.push_back(defaultValue != nullptr ? *defaultValue : 0.0f);
      }
   }

   // The value each node outputs. Every math node has at most one output.
   std::unordered_map<Pikzel::NodeId, ValueRef> nodeOutputs;
   std::vector<PendingNode> pending;
   uint32_t outputCount = 0;
   std::optional<ValueRef> result;

   const auto addOutput = [&outputCount] {
      return ValueRef{.range = ValueRef::Range::Output, .index = outputCount++};
   };
   const auto addConstant = [&compiled](const Pikzel::NodeId node, const std::string_view field, const float value) {
      compiled.m_ConstantKeys.push_back({.node = node, .field = std::string(field)});
      compiled.m_Constants.push_back(value);
      return ValueRef{.range = ValueRef::Range::Constant, .index = static_cast<uint32_t>(compiled.m_Constants.size() - 1)};
   };

   // Where an input's value comes from: the output of the node linked into it, or a constant
   // holding the value of the field it is bound to. Inputs are resolved here, once, so that
   // evaluation only ever sees slots.
   const auto resolveInput = [&](const Pikzel::Node& node, const Pikzel::NodeDescription& description, const std::string_view pinName) {
      const Pikzel::PinDescription& pin = *description.FindPin(pinName);
      const Pikzel::InputSource source = Pikzel::ResolveInput(graph, node.id, description, pin);
      if (source.IsLinked()) {
         // Nodes are visited in topological order, so the upstream node has been compiled.
         return nodeOutputs.at(source.link->from.node);
      }
      // Validation guarantees that an unlinked input here is bound to a field: the only unbound
      // input of the math nodes, the output node's, is required.
      assert(source.IsInline());
      const float value = source.field->Get<float>(description.GetProperties(node.properties));
      return addConstant(node.id, source.field->name, value);
   };

   for (const Pikzel::NodeId id : *order) {
      const Pikzel::Node& node = *graph.FindNode(id);
      const Pikzel::NodeDescription& description = *registry.FindNode(node.type);

      if (node.type == "math.constant") {
         // A constant is not a runtime node: nodes it is linked into read its slot directly.
         const auto& constant = std::any_cast<const ConstantNode&>(node.properties);
         nodeOutputs[id] = addConstant(id, "value", constant.Value);
      } else if (node.type == Pikzel::GraphParameterNodeType) {
         // Nor is a parameter node: it names a parameter's slot.
         const auto& parameter = std::any_cast<const Pikzel::GraphParameterNode&>(node.properties);
         const auto name = std::ranges::find(compiled.m_ParameterNames, parameter.Parameter);
         if (name != compiled.m_ParameterNames.end()) {
            nodeOutputs[id] = ValueRef{.range = ValueRef::Range::Parameter, .index = static_cast<uint32_t>(name - compiled.m_ParameterNames.begin())};
         }
      } else if (node.type == "math.add" || node.type == "math.multiply") {
         PendingNode compiledNode{
            .execute = node.type == "math.add" ? &ExecuteNode<AddOperation> : &ExecuteNode<MultiplyOperation>,
            .inputs = {resolveInput(node, description, "a"), resolveInput(node, description, "b")},
            .output = addOutput(),
         };
         nodeOutputs[id] = compiledNode.output;
         pending.push_back(compiledNode);
      } else if (node.type == "math.output") {
         if (result) {
            error({id}, "A math graph has one output node");
            return std::nullopt;
         }
         result = resolveInput(node, description, "value");
      } else {
         error({id}, std::format("The math compiler does not know '{}' nodes", node.type));
         return std::nullopt;
      }
   }

   if (!result) {
      error({}, "A math graph needs an output node");
      return std::nullopt;
   }

   // Now that the number of constants and parameters is known, turn the value references into
   // slots in the layout [constants | parameters | node outputs].
   const auto parameterBase = static_cast<Slot>(compiled.m_Constants.size());
   const auto outputBase = static_cast<Slot>(parameterBase + compiled.m_ParameterNames.size());
   const auto toSlot = [&](const ValueRef& value) -> Slot {
      switch (value.range) {
         case ValueRef::Range::Constant:
            return value.index;
         case ValueRef::Range::Parameter:
            return parameterBase + value.index;
         case ValueRef::Range::Output:
            return outputBase + value.index;
      }
      return 0;
   };
   for (const PendingNode& node : pending) {
      compiled.m_Nodes.push_back({
         .execute = node.execute,
         .inputs = {toSlot(node.inputs[0]), toSlot(node.inputs[1])},
         .outputs = {toSlot(node.output)},
      });
   }
   compiled.m_Result = toSlot(*result);
   compiled.m_SlotCount = outputBase + outputCount;
   return compiled;
}


MathGraphInstance::MathGraphInstance(const CompiledMathGraph& graph)
: m_Graph(&graph)
, m_Values(graph.m_SlotCount, 0.0f) {
   std::ranges::copy(graph.m_ParameterDefaults, m_Values.begin() + static_cast<std::ptrdiff_t>(graph.m_Constants.size()));
}


bool MathGraphInstance::SetParameter(const std::string_view name, const float value) {
   const std::optional<Slot> slot = m_Graph->FindParameter(name);
   if (!slot) {
      return false;
   }
   m_Values[*slot] = value;
   return true;
}


float MathGraphInstance::Evaluate() {
   std::ranges::copy(m_Graph->m_Constants, m_Values.begin());
   for (const CompiledNode& node : m_Graph->m_Nodes) {
      node.execute(node, m_Values);
   }
   return m_Values[m_Graph->m_Result];
}

}
