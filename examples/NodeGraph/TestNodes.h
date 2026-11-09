#pragma once

#include "Pikzel/Graph/NodeRegistry.h"

#include <cstdint>
#include <string_view>

// Node types that exercise nested graphs, beside the math nodes (MathNodes.h). The graph tests
// use them, and so do the NodeGraph example and the editor, to build and edit nested graphs
// before any domain (animation, in the next phase) provides real ones. They have no compiler:
// graphs of them can be validated, edited and saved, but not run.
//
// They model the shape of an animation graph without any animation: a "test.machine" node owns
// a state machine graph ("test.states") whose links are transitions carrying properties, and
// each "test.state" node in it owns a blend graph ("test.blend") that passes one value back
// through its interface. That is two levels of nesting, with link properties at the first.
//
// A "test.loop" node owns a body graph ("test.body") with inputs as well as an output, like a
// procedural loop: the iteration index and the value carried from the previous iteration in,
// the next value out.
namespace GraphTest {

inline constexpr std::string_view OuterKind = "test.outer";
inline constexpr std::string_view StatesKind = "test.states";
inline constexpr std::string_view BlendKind = "test.blend";
inline constexpr std::string_view BodyKind = "test.body";

struct Transition {
   float Duration = 0.25f;
   bool IsInterruptible = true;
};

struct MachineNode {};

struct StateNode {
   float Speed = 1.0f;
};

struct LoopNode {
   uint32_t Iterations = 4;
};

struct ValueNode {
   float Value = 0.0f;
};


inline void RegisterTestNodes(Pikzel::NodeRegistry& registry) {
   registry.RegisterPinType("test.Flow");

   registry.RegisterGraphKind(OuterKind);
   registry.RegisterGraphKind<Transition>(StatesKind, {.allowsCycles = true})
      .Field<&Transition::Duration>("duration", {.min = 0.0f, .unit = "s"})
      .Field<&Transition::IsInterruptible>("isInterruptible");
   registry.RegisterGraphKind(BlendKind);
   registry.RegisterGraphKind(BodyKind);

   registry.RegisterNode<MachineNode>("test.machine", {.graphKinds = {OuterKind}})
      .ChildGraph("states", StatesKind)
      .Output("result", "Float");

   registry.RegisterNode<StateNode>("test.state", {.graphKinds = {StatesKind}})
      .Field<&StateNode::Speed>("speed")
      .Input("in", "test.Flow", {.allowsManyLinks = true})
      .Output("out", "test.Flow")
      .ChildGraph("blend", BlendKind)
      .ChildGraphOutput("result", "Float", {.isRequired = true});

   registry.RegisterNode<LoopNode>("test.loop", {.graphKinds = {OuterKind}})
      .Field<&LoopNode::Iterations>("iterations")
      .Input("initial", "Float")
      .Output("result", "Float")
      .ChildGraph("body", BodyKind)
      .ChildGraphInput("index", "Uint32")
      .ChildGraphInput("carried", "Float")
      .ChildGraphOutput("next", "Float");

   registry.RegisterNode<ValueNode>("test.value", {.graphKinds = {OuterKind, BlendKind, BodyKind}})
      .Input<&ValueNode::Value>("value")
      .Output("result", "Float");
}

}
