#include "MathNodes.h"

#include "Pikzel/Graph/NodeRegistry.h"

namespace MathGraph {

void RegisterMathNodes(Pikzel::NodeRegistry& registry) {
   registry.RegisterGraphKind(Kind);

   const Pikzel::NodeSettings settings = {.category = "Math", .graphKinds = {Kind}};

   // A constant's value is a property rather than a bound input: there is nothing to link to it.
   registry.RegisterNode<ConstantNode>("math.constant", settings)
      .Field<&ConstantNode::Value>("value", {.speed = 0.1f})
      .Output("result", "Float");

   registry.RegisterNode<AddNode>("math.add", settings)
      .Input<&AddNode::A>("a", {.speed = 0.1f})
      .Input<&AddNode::B>("b", {.speed = 0.1f})
      .Output("result", "Float");

   registry.RegisterNode<MultiplyNode>("math.multiply", settings)
      .Input<&MultiplyNode::A>("a", {.speed = 0.1f})
      .Input<&MultiplyNode::B>("b", {.speed = 0.1f})
      .Output("result", "Float");

   // The graph's result. It has no value of its own, so its input must be linked.
   registry.RegisterNode<OutputNode>("math.output", settings)
      .Input("value", "Float", {.isRequired = true});
}

}
