#pragma once

#include <string_view>

namespace Pikzel {
class NodeRegistry;
}

// A small set of arithmetic nodes, the smallest useful client of the node graph framework.
//
// They exist to exercise and demonstrate the framework, not as an engine feature: the engine
// library ships no domain nodes. The NodeGraph example edits and evaluates graphs of them, and
// the unit tests compile the same files.
//
// The math graph kind, "math", computes one number: constants and graph inputs flow through add
// and multiply nodes into a single output node.
namespace MathGraph {

inline constexpr std::string_view Kind = "math";

// The properties of each node type. Inputs bound to fields (A and B) hold the value used while
// the input is not linked.
struct ConstantNode {
   float Value = 0.0f;
};

struct AddNode {
   float A = 0.0f;
   float B = 0.0f;
};

struct MultiplyNode {
   float A = 1.0f;
   float B = 1.0f;
};

struct OutputNode {};

// Registers the "math" graph kind and the nodes "math.constant", "math.add", "math.multiply" and
// "math.output".
void RegisterMathNodes(Pikzel::NodeRegistry& registry);

}
