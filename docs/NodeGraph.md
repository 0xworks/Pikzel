# Node Graphs

This document describes the node graph framework as built so far. The design it follows, and the phases still to come, are in [NodeGraphBrief.md](NodeGraphBrief.md).

Several engine features are naturally authored as graphs of connected nodes: animation graphs first, and later procedural content, sound and character AI. They run very differently (per character per frame, on the audio thread, offline in the asset compiler), so the framework does not run graphs. It provides what they share, which is **authoring**: the graph model, the catalogue of node types, and (in later phases) validation, saving and loading, and the editor. Each domain registers its own node types and compiles graphs into its own runtime form.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Graph`, `Node`, `Link`, `PinRef`, `NodeId` | `Graph/Graph.h` | The authored graph: nodes, links between their pins, nested graphs, parameters, editor layout. |
| `GraphParameter` | `Graph/Graph.h` | A value the graph reads but does not compute, declared on the root graph. |
| `NodeRegistry` | `Graph/NodeRegistry.h` | The registered pin types, graph kinds and node types. |
| `NodeDescription`, `PinDescription`, `ChildGraphSlot` | `Graph/NodeRegistry.h` | What a node type looks like: its properties' fields, its pins and its child graphs. |
| `PinTypeDescription`, `GraphKindDescription` | `Graph/NodeRegistry.h` | The types of value that flow along links; the kinds of graph and their rules. |
| `CreateNode`, `CreateLink`, `CreateParameter` | `Graph/NodeRegistry.h` | Add a node, link or parameter with everything the registry says it needs. |
| `GetNodePins` | `Graph/NodeRegistry.h` | A node's pins as it appears in a graph, including the interface nodes' pins. |

`Pikzel/Graph` depends only on `Core` (reflection) and the standard library. It knows nothing of the scene, the renderer, ImGui or any domain, so graphs can be built, loaded and compiled headlessly, in the asset compiler as well as the runtime.

```cpp
Pikzel::NodeRegistry registry;
MathGraph::RegisterMathNodes(registry);

Pikzel::Graph graph("math");
const auto two = Pikzel::CreateNode(graph, registry, "math.constant");
const auto multiply = Pikzel::CreateNode(graph, registry, "math.multiply");
std::any_cast<MathGraph::ConstantNode&>(graph.FindNode(two)->properties).Value = 2.0f;
Pikzel::CreateLink(graph, registry, {two, "result"}, {multiply, "a"});
```

## The graph model

A `Graph` is a **value type**: plain data that can be copied and compared by eye in a debugger. The graph editor will record undo steps by copying whole graphs, as the scene editor snapshots entities, and tests build graphs directly in code.

- **Nodes** are a registered type name and a properties struct held in a `std::any`, as components are copied in and out of scenes (see [ComponentReflection.md](ComponentReflection.md)). A node knows nothing of its pins; those come from its type's description in the registry.
- **Node ids** come from a per-graph counter, are never reused while the graph exists, and will be saved in files. A counter rather than random ids keeps files deterministic and diffs readable. Each nested graph has its own ids, so a node deep in a hierarchy is identified by the path of ids leading to it.
- **Links** join an output pin to an input pin, each named by the pin's name in its node's description, never by label or position. A link can carry properties, such as a state machine transition's duration, when its graph's kind declares a link properties struct.
- **Nested graphs** are part of the model from the start, because animation state machines need them and so does every later client. A node type declares named child graph slots, each with a graph kind, and each node holds a `ChildGraph` per slot.
- **Parameters** are declared on the root graph and read anywhere below it by built-in `graph.parameter` nodes.
- **Layout** (node positions) is saved with the graph for the editor; compilers never read it.

Methods change the data directly, with no observer or command layer. They keep the graph *structurally* sound (links join nodes that exist, ids are unique, a pair of pins is linked once), but do not check that it makes sense: linking a pin that does not exist, or pins of different types, is allowed, and validation reports it. A graph being edited, or one loaded from a file written with different node types, is often invalid for a while, and refusing every intermediate state would make editing and loading needlessly fragile.

**Why `Node` is declared after `Graph`.** Graphs own nodes and nodes own graphs. `Graph` holds `std::vector<Node>`, which the standard allows for a type that is not yet complete, so `Node` can be declared afterwards and hold its child graphs by value. Both stay plain values, with no pointers or heap-allocated indirection between them, and copying the root copies the whole hierarchy.

## Node types

A node type is a C++ struct of authored properties, registered once with a builder, exactly as components are:

```cpp
registry.RegisterNode<AddNode>("math.add", {.category = "Math", .graphKinds = {"math"}})
   .Input<&AddNode::A>("a", {.speed = 0.1f})
   .Input<&AddNode::B>("b", {.speed = 0.1f})
   .Output("result", "Float");
```

An input can be **bound to a field** (`a` and `b` above). While the input is not linked, the field holds its value, edited on the node; once it is linked, the value comes from upstream. Its pin type is its field's `FieldType`'s. Inputs that are not bound (`Input("value", "Float")`) can only be linked, and may be marked `isRequired`. Fields that are not bound to inputs (`Field<&ConstantNode::Value>("value")`) are plain properties.

Because properties are ordinary described fields (`Core/Reflection.h`), everything that already works with fields works with them: serialization through `Core/FieldSerialization.h`, editing through `DrawField` in `PikzelImGui/FieldWidgets.h`, and `FieldSettings` limits, units and hints.

A `NodeDescription` has no evaluate function. How a node runs belongs to its domain's compiler: an animation graph wants inputs resolved to indices and typed data, a sound graph must not allocate on the audio thread, and a shader graph produces source code rather than values. A single evaluation interface would fit none of them well.

Enum fields cannot yet be bound to inputs (it is a compile error). Every enum would map to the same pin type, `Enum`, so any enum output could be linked to any enum input; enums need a pin type each, which will be added when a node needs one.

## Pin types and graph kinds

**Pin types** are the types of value that flow along links: `Float`, and later `anim.Pose` or `pcg.PointSet`. Unlike `FieldType`, which is a deliberately closed set because every tool needs a case for each, pin types are an open set: each domain registers its own, and only that domain knows what its values are. A pin type may map to a `FieldType`; one that does can hold a value written on the node, and one that does not (a pose) can only be linked. Every registry has a pin type for each `FieldType`, named as it is (`GetFieldTypeName`).

**Graph kinds** say which rules a graph follows. Node types list the kinds they may appear in. A kind says whether its links may form cycles (a dataflow graph may not, a state machine may) and, optionally, the struct its links carry:

```cpp
registry.RegisterGraphKind<Transition>("test.states", {.allowsCycles = true})
   .Field<&Transition::Duration>("duration", {.min = 0.0f, .unit = "s"});
```

A kind does not say how a graph runs. That is the compiler's business.

## Child graphs and their interfaces

A child graph slot can declare an **interface**: values the owning node passes into its child graph, and values the child graph passes back. A loop body receives the iteration index and the value carried from the last iteration, and returns the next one; a state's blend graph returns one pose.

```cpp
registry.RegisterNode<LoopNode>("test.loop")
   .ChildGraph("body", "test.body")
   .ChildGraphInput("index", "Uint32")
   .ChildGraphInput("carried", "Float")
   .ChildGraphOutput("next", "Float");
```

Inside the child graph, the interface appears as the pins of two built-in nodes. The values passed in are **outputs** of the `graph.input` node, since inside the graph they are sources, and the values passed back are **inputs** of the `graph.output` node. The slot stores its interface pins with those directions, so `GetNodePins` can return the slot's pins for the interface nodes, and a node's description's pins for everything else, without building anything. `CreateNode` gives each new child graph the interface nodes its slot needs.

The framework defines the interface and (in phase 3) checks it. What crossing it means (run once, run once per iteration, run while a state is active) is the domain compiler's decision. Interfaces chosen per node by the author, such as a user-defined subgraph with its own inputs, need dynamic pins, and will come later.

## Parameters

Every planned client needs values supplied from outside at run time, so parameters are part of the shared model rather than reinvented per domain. A `GraphParameter` has a name, a registered pin type, a default value (a value of the pin type's `FieldType`, or none for pin types without one), and editing hints. The hints are owned strings and numbers, unlike `FieldSettings`' views, because they come from the graph file rather than from code. `CreateParameter` makes one with the right kind of default value.

A `graph.parameter` node reads a parameter by name, in the root graph or any graph nested in it. Its one output's type is that of the parameter, so its `PinDescription::type` is empty: it is the one pin whose type is not fixed by its node's description, and validation and the editor handle it as a special case rather than through a general mechanism for pins of changing type.

## The registry

`NodeRegistry` is an ordinary object that the program creates and fills, as `ComponentRegistry` is: no global, no registration by static initialisers. Each domain provides a function that registers its pin types, graph kinds and nodes (`MathGraph::RegisterMathNodes`). After registration the registry is only read, which is safe from any number of threads. Descriptions are kept in `std::deque`s so that registering more never moves the ones already handed out, and lookups are linear, since they happen when loading, validating and compiling, not every frame.

## The math nodes

`examples/NodeGraph/MathNodes.h` registers a tiny domain: a `math` graph kind with constant, add, multiply and output nodes. It lives with the `NodeGraph` example rather than in the engine, which ships no domain nodes, and the unit tests compile the same files. The tests also define a nested test domain (`tests/Graph/GraphTestNodes.h`) shaped like an animation graph: a state machine whose transitions carry properties and whose states each own a blend graph, two levels deep.
