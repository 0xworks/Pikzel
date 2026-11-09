#pragma once

#include "Pikzel/Graph/Diagnostic.h"
#include "Pikzel/Graph/Graph.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {
class NodeRegistry;
}

// The math graph compiler: turns an authored math graph into a form that evaluates with no name
// lookups, no type-erased values and no virtual calls.
//
// This is the pattern the node graph framework recommends for dataflow compilers (see
// docs/NodeGraph.md), at its smallest. The compiler walks the graph once, in topological order,
// and gives every value a slot in one array of floats: inline input values and constants,
// parameters, and the result of each node. Each runtime node records which slots it reads and
// writes, and a function pointer that does its work. Evaluating is then a loop over the nodes.
//
// The compiled graph is shared, and is not changed by evaluating it: each user of it evaluates
// through a MathGraphInstance, which holds the slots and its own parameter values.
namespace MathGraph {

class CompiledMathGraph;

// A slot in the array of values that evaluation reads and writes.
using Slot = uint32_t;

// One node of the compiled graph: the slots it reads and writes, and the function that computes
// its outputs from its inputs (an instantiation of ExecuteNode, in MathCompiler.cpp).
struct CompiledNode {
   void (*execute)(const CompiledNode& node, std::span<float> values) = nullptr;
   std::array<Slot, 2> inputs = {};
   std::array<Slot, 1> outputs = {};
};

// An authored value that became a constant: the field of a node that held it.
struct ConstantKey {
   Pikzel::NodeId node = Pikzel::NodeId::Invalid;
   std::string field;
};

class CompiledMathGraph {
public:
   // Value edits without recompiling. The editor changes an inline value or a constant by
   // writing it here, rather than recompiling the graph: only a change of structure (a link, or
   // a node added or removed) needs that. Returns false if the value is not a constant of the
   // compiled graph, such as an input that is linked.
   bool SetConstant(Pikzel::NodeId node, std::string_view field, float value);

   // The slot of the parameter with the given name, if the graph has it.
   std::optional<Slot> FindParameter(std::string_view name) const;

private:
   friend class MathGraphInstance;
   friend std::optional<CompiledMathGraph> CompileMathGraph(const Pikzel::Graph& graph, const Pikzel::NodeRegistry& registry, std::vector<Pikzel::Diagnostic>& diagnostics);

   // The values array is laid out as [constants | parameters | node outputs]. Constants are
   // copied in at the start of every evaluation, so that SetConstant takes effect at once;
   // parameters are set on each instance; outputs are computed.
   std::vector<float> m_Constants;
   std::vector<ConstantKey> m_ConstantKeys; // the authored value of each constant, by index
   std::vector<std::string> m_ParameterNames;
   std::vector<float> m_ParameterDefaults;
   Slot m_SlotCount = 0;
   // The nodes in evaluation order.
   std::vector<CompiledNode> m_Nodes;
   Slot m_Result = 0;
};

// Compiles a math graph (see MathNodes.h). Validates it first; returns nothing, with
// diagnostics saying why, if it has errors.
std::optional<CompiledMathGraph> CompileMathGraph(const Pikzel::Graph& graph, const Pikzel::NodeRegistry& registry, std::vector<Pikzel::Diagnostic>& diagnostics);

// One user of a compiled graph, with its own parameter values. The compiled graph must outlive
// it. Not safe to use from several threads at once; separate instances of the same compiled
// graph are.
class MathGraphInstance {
public:
   explicit MathGraphInstance(const CompiledMathGraph& graph);

   // Returns false if the graph has no parameter of that name.
   bool SetParameter(std::string_view name, float value);

   float Evaluate();

private:
   const CompiledMathGraph* m_Graph;
   std::vector<float> m_Values;
};

}
