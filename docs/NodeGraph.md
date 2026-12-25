# Node Graphs

Several engine features are naturally authored as graphs of connected nodes: animation graphs first, and later procedural content, sound and character AI. They run very differently (per character per frame, on the audio thread, offline in the asset compiler), so the framework does not run graphs. It provides what they share, which is **authoring**: the graph model, the catalogue of node types, validation, the questions every compiler asks of a graph, saving and loading, and the editor. Each domain registers its own node types and compiles graphs into its own runtime form.

## Pieces

| Type / function | Header | Responsibility |
|---|---|---|
| `Graph`, `Node`, `Link`, `PinRef`, `NodeId` | `Graph/Graph.h` | The authored graph: nodes, links between their pins, nested graphs, graph inputs, graph properties, editor layout. |
| `GraphInput` | `Graph/Graph.h` | A value the graph reads but does not compute, set from outside it, declared on the root graph. |
| `NodeRegistry` | `Graph/NodeRegistry.h` | The registered pin types, graph kinds and node types. |
| `NodeDescription`, `PinDescription`, `ChildGraphSlot` | `Graph/NodeRegistry.h` | What a node type looks like: its properties' fields, its pins and its child graphs. |
| `PinTypeDescription`, `GraphKindDescription` | `Graph/NodeRegistry.h` | The types of value that flow along links; the kinds of graph and their rules. |
| `CreateNode`, `CreateLink`, `CreateGraphInput` | `Graph/NodeRegistry.h` | Add a node, link or graph input with everything the registry says it needs. |
| `GetNodePins` | `Graph/NodeRegistry.h` | A node's pins as it appears in a graph, including the interface nodes' pins. |
| `Diagnostic`, `FormatDiagnostic` | `Graph/Diagnostic.h` | A problem found in a graph, as data, from validation or a compiler. |
| `ValidateGraph` | `Graph/GraphValidation.h` | Checks a graph, and every graph nested in it, against the registry. |
| `SaveGraph`, `LoadGraph`, `SerializeGraph`, `DeserializeGraph` | `Graph/GraphSerializer.h` | Graph files: the authored graph as JSON, with unknown nodes kept as saved. |
| `GraphMigrations`, `NodeMigrationContext` | `Graph/GraphMigration.h` | Upgrades nodes saved by older versions of their types as they are loaded. |
| `SortTopologically`, `FindCycle`, `ResolveInput`, `ResolvePinType`, `ForEachGraph` | `Graph/GraphAlgorithms.h` | What compilers ask of a graph: evaluation order, cycles, where inputs get their values, pin types, nested graphs. |
| `CheckNewLink` | `Graph/GraphValidation.h` | Whether a link may be made, by the rules validation applies, for the editor to accept or refuse it. |
| `GraphEditor`, `GraphEditResult` | `PikzelImGui/GraphEditor.h` | The graph editor widget, built on imgui-node-editor, and what each frame changed. |
| `GraphHistory` | `PikzelImGui/GraphHistory.h` | Undo and redo for one graph document, as snapshots of the graph. |
| `CompileMathGraph`, `MathGraphInstance` | `examples/NodeGraph/MathCompiler.h` | The math nodes' compiler and runtime, the reference for dataflow compilers. |
| `CompileAnimationGraph`, `AnimationGraphInstance` | `Animation/AnimationGraph.h` | The first engine domain: animation graphs (see [Animation.md](Animation.md#animation-graphs)). |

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

A `Graph` is a **value type**: plain data that can be copied and compared by eye in a debugger. The graph editor records undo steps by copying whole graphs, as the scene editor snapshots entities, and tests build graphs directly in code.

- **Nodes** are a registered type name and a properties struct held in a `std::any`, as components are copied in and out of scenes (see [ComponentReflection.md](ComponentReflection.md)). A node knows nothing of its pins; those come from its type's description in the registry.
- **Node ids** come from a per-graph counter, are never reused while the graph exists, and are saved in files. A counter rather than random ids keeps files deterministic and diffs readable. Each nested graph has its own ids, so a node deep in a hierarchy is identified by the path of ids leading to it.
- **Links** join an output pin to an input pin, each named by the pin's name in its node's description, never by label or position. A link can carry properties, such as a state machine transition's duration, when its graph's kind declares a link properties struct.
- **Graph properties** belong to a root graph as a whole, when its kind declares a struct of them (`RegisterGraphProperties<T>`): an animation graph's is the skeleton it is authored against. They are kept as a `std::any`, like node and link properties, and are empty until something sets them, which stands for the kind's defaults: a graph made in code needs no registry to be complete. The editor shows them while nothing is selected. Child graphs have none, since what they would say belongs to the whole graph.
- **Nested graphs** are part of the model from the start, because animation state machines need them and so does every later client. A node type declares named child graph slots, each with a graph kind, and each node holds a `ChildGraph` per slot.
- **Graph inputs** are declared on the root graph and read anywhere below it by built-in `graph.input` nodes.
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

A field's description needs the address of the struct it belongs to, but a `std::any` gives that only to code that names the type. So `RegisterNode<T>` also records an `access` function, instantiated for `T`, and `NodeDescription::GetProperties(node.properties)` returns the struct's address for the fields' `Get` functions. Graph kinds do the same for link properties (`GetLinkProperties`) and graph properties (`GetGraphProperties`).

Because properties are ordinary described fields (`Core/Reflection.h`), everything that already works with fields works with them: serialization through `Core/FieldSerialization.h`, editing through `DrawField` in `PikzelImGui/FieldWidgets.h`, and `FieldSettings` limits, units and hints.

A `NodeDescription` has no evaluate function. How a node runs belongs to its domain's compiler: an animation graph wants inputs resolved to indices and typed data, a sound graph must not allocate on the audio thread, and a shader graph produces source code rather than values. A single evaluation interface would fit none of them well.

A node type can name a String field as its **title field** (`NodeSettings::titleField`), whose value the editor shows as the node's title in place of the type's label, when it is not empty: a state machine's states are told apart by their names, not by all being called State. The field is edited in the title itself, by double-clicking it, pressing F2 with the node selected, or choosing *Rename* from the node's menu, and is not repeated in the node's body; a node left with nothing below its title, such as a state, is drawn as its title bar alone.

Enum fields cannot yet be bound to inputs (it is a compile error). Every enum would map to the same pin type, `Enum`, so any enum output could be linked to any enum input; enums need a pin type each, which will be added when a node needs one.

### Pin lists

Most nodes have a fixed set of pins, but some need as many inputs as the author wants: a blend space blends as many poses as it has samples. A **pin list** is an input for each element of a `List` field of the node's properties (a `std::vector` of a described struct; see [ComponentReflection.md](ComponentReflection.md#a-closed-set-of-field-types)):

```cpp
registry.RegisterNode<BlendSpace1DNode>("anim.blendSpace1D", {...})
   .InputList<&BlendSpace1DNode::Samples>("samples", PosePinType, {MakeField<&BlendSpace1DSample::X>("x")}, {.label = "Sample", .isRequired = true})
```

The node's description has one `PinDescription` for the whole list, marked with its `listField`, and each element's pin is named for the list and the element's index, `samples.0`, `samples.1` (`MakeListPinName`), which is what links save. `FindNodePin` finds a pin by the name a link uses, an element's pin included if the node's list has that element, and validation, `CheckNewLink` and the editor all find pins through it, so a link to `samples.5` on a node with three samples is reported as a link to a pin the node does not have. A pin list's `isRequired` and `allowsManyLinks` apply to each element's pin. Each element's own fields (a sample's position) belong to it, and the editor draws them beside its pin.

**Why pins are named by index.** Naming each element's pin by an id kept in the element would leave links untouched when an element before it is removed. But the pins could then not be found from the list alone, every element would carry an id the author never sees, and a file would need the ids kept consistent. Naming by index keeps elements plain values, at the cost of renaming pins when an element is removed: `RemoveListElement` removes the element, removes the links into its pin, and renames the links into the pins after it down by one, so each link follows its element. It is a framework function rather than editor code, so that anything that edits graphs (the editor, a script, a test) keeps the links right. Adding an element at the end renames nothing.

A list is still one field, so serialization, undo (a snapshot of the graph) and the properties panel need nothing of their own. The generic field widgets edit each element's fields but add and remove none, since what a list stands for (here, pins with links) is known only to its owner; the graph editor draws the buttons that change the length, and calls `RemoveListElement`.

## Pin types and graph kinds

**Pin types** are the types of value that flow along links: `Float`, and later `anim.Pose` or `pcg.PointSet`. Unlike `FieldType`, which is a deliberately closed set because every tool needs a case for each, pin types are an open set: each domain registers its own, and only that domain knows what its values are. A pin type may map to a `FieldType`; one that does can hold a value written on the node, and one that does not (a pose) can only be linked. Every registry has a pin type for each `FieldType` that holds a single value, named as it is (`GetFieldTypeName`); `FloatMap`, `GuidMap`, `Vector3Map`, `QuaternionMap` and `List`, collections, are not. A domain can register more pin types with a `FieldType` (`PinTypeSettings`), to keep apart values that are held alike: `anim.Clip` is a `Guid`, as is every asset reference, but a link that carries a clip must not reach a pin that wants a mesh. Such a pin type can carry a `FieldHint` too, so that tools present its values as they would a field's: `anim.Clip`'s is `Asset`, so a clip graph input's default is chosen as an asset. Any pin type can also be given a color, as linear RGB; one without is given one worked out from its name. The pin types for `FieldType`s have the colors of the matching Blueprint pin types in Unreal (a Float bright green, a Vector3 gold, a Guid or path struct blue), so that graphs read as people coming from Unreal expect, except a Bool, whose maroon is too dark to read on the editor's background, and is pink. The animation graph's pose is yellow, and its clip (an asset loaded when needed, a soft object reference in Unreal) light cyan. Colors are a hint for tools, as labels are, kept in the registry so that every host draws a type alike. So is `isDrawnBetweenNodes`, for a pin type whose links join nodes rather than particular rows of them: `anim.Transition`, whose links are a state machine's transitions. An input bound to a field can be given a pin type of the domain's own (`Input<&PlayClipNode::Clip>("clip", ClipPinType)`), which must already be registered with the field's `FieldType`; the builder asserts it.

**Graph kinds** say which rules a graph follows. Node types list the kinds they may appear in. A kind says whether its links may form cycles (a dataflow graph may not, a state machine may) and, optionally, the struct its links carry:

```cpp
registry.RegisterGraphKind<Transition>("test.states", {.allowsCycles = true})
   .Field<&Transition::Duration>("duration", {.min = 0.0f, .unit = "s"});
```

Link properties may include a list (`ListField`, a `std::vector` of a described struct, as for a pin list), which the editor edits with buttons to add and remove elements: a transition's condition groups are a list of `{conditions}`, each a list of `{input, test, value}`. Lists may nest like this; the editor draws each element under a row of its own with a button to remove it, and a list in an element a level further in. A String field with `FieldHint::GraphInput` names one of the graph's inputs, and the editor offers the root graph's inputs to choose from, wherever the field is, since graph inputs belong to the whole graph rather than to the child graph being edited. A String field with `FieldHint::Joint` names a joint; when the host gives the editor a skeleton's joints (`GraphEditor::SetJoints`), it is chosen from a searchable list of them, shown as the skeleton's tree, from a dropdown in the properties or a popup opened from the node (drawn once the node editor is suspended, as imgui-node-editor cannot show popups inside nodes), and a name the skeleton lacks is shown in the warning color. Without joints it is typed in.

A kind may also list the pin types its graphs may have graph inputs of (`inputTypes`), when its nodes or its compiler can use only some: an animation graph's are Float, Bool and `anim.Clip`, since those are what its nodes take and its compiled graph can hold. With no list, any pin type that has a value may be a graph input's. The editor offers only the types allowed, and validation reports a graph input of any other, as a hand-edited file might have.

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

Inside the child graph, the interface appears as the pins of two built-in nodes. The values passed in are **outputs** of the `graph.interfaceInput` node, since inside the graph they are sources, and the values passed back are **inputs** of the `graph.interfaceOutput` node. These are not graph inputs (below): a graph's inputs come from outside the whole graph, set by whoever runs it, while an interface carries values between a node and the graph nested in it. The slot stores its interface pins with those directions, so `GetNodePins` can return the slot's pins for the interface nodes, and a node's description's pins for everything else, without building anything. `CreateNode` gives each new child graph the interface nodes its slot needs.

The framework defines the interface and validation checks it. What crossing it means (run once, run once per iteration, run while a state is active) is the domain compiler's decision. Interfaces chosen per node by the author, such as a user-defined subgraph with its own inputs, need dynamic pins, and will come later.

## Graph inputs

Every planned client needs values supplied from outside at run time (a character's speed, a material's tint), so graph inputs are part of the shared model rather than reinvented per domain. Other engines call them parameters, variables or blackboard values; *input* says which way the value flows, and matches how they appear in a graph, as the sources its nodes read. A `GraphInput` has a name, a registered pin type, a default value (a value of the pin type's `FieldType`, or none for pin types without one), and editing hints. The hints are owned strings and numbers, unlike `FieldSettings`' views, because they come from the graph file rather than from code. `CreateGraphInput` makes one with the right kind of default value.

A `graph.input` node reads a graph input by name, in the root graph or any graph nested in it. Its one output's type is that of the graph input, so its `PinDescription::type` is empty: it is the one pin whose type is not fixed by its node's description, and validation and the editor handle it as a special case rather than through a general mechanism for pins of changing type.

## The registry

`NodeRegistry` is an ordinary object that the program creates and fills, as `ComponentRegistry` is: no global, no registration by static initialisers. Each domain provides a function that registers its pin types, graph kinds and nodes (`MathGraph::RegisterMathNodes`). After registration the registry is only read, which is safe from any number of threads. Descriptions are kept in `std::deque`s so that registering more never moves the ones already handed out, and lookups are linear, since they happen when loading, validating and compiling, not every frame.

## Validation

`ValidateGraph(graph, registry)` checks a graph, and every graph nested in it, against the registry, and returns a list of `Diagnostic`s. It reports:

- node types and graph kinds that are not registered, and nodes not allowed in their graph's kind
- graph inputs whose type is not registered or not allowed by the graph's kind, and graph input nodes that read no graph input, or one that is not declared
- links to pins that do not exist, links that run from an input or to an output, and links between pins of different types
- more than one link into an input that accepts one, and required inputs that are not linked
- cycles, in graph kinds that do not allow them, on every node of the cycle
- child graphs that do not match their node's slots: missing, unexpected or of the wrong kind; interface nodes in a root graph, more than one of either, one the slot has no use for, or no output node when the slot takes values back

A diagnostic names its node by the **path** of node ids from the root graph down (`{4, 2}` is node 2 of the graph owned by node 4), since ids are only unique within one graph, and optionally a pin. Diagnostics are data, not log messages or exceptions: the editor marks the nodes they concern, tools print them with `FormatDiagnostic`, which names the nodes on the path by their titles (`GetNodeTitle`), as ids mean nothing to the author, and all of a graph's problems are reported at once rather than one per attempt. Compilers report their own problems in the same form.

Validation is separate from the model's methods for the reason given above: a graph is often invalid while it is being edited, and the editor needs to show what is wrong, not prevent the author from getting there.

## Compiling

Each domain compiles graphs into its own runtime form. `Graph/GraphAlgorithms.h` provides what they all need, as plain functions rather than a framework:

- **`SortTopologically`** orders nodes so that each comes after the nodes linked into it, using Kahn's algorithm: repeatedly take a node whose incoming links all come from nodes already taken. Nodes that do not depend on each other keep their order in the graph, so compiling the same graph always gives the same result.
- **`FindCycle`** returns the nodes of one cycle, in link order, by depth-first search: a link back to a node on the current search path closes a cycle. The path is kept on an explicit stack, so a long chain of nodes cannot overflow the call stack.
- **`ResolveInput`** says where an input gets its value: a link, the field it is bound to, or nowhere.
- **`ResolvePinType`** gives a pin's type, following a graph input node to its graph input's declaration.
- **`ForEachGraph`** visits a graph and every graph nested in it, with the path to each and the slot it fills.

### The math compiler: a pattern for dataflow compilers

`examples/NodeGraph/MathCompiler.cpp` compiles math graphs. It is small, but it follows the pattern that dataflow compilers (procedural content, possibly animation) are expected to follow, so that evaluation does no name lookups, handles no type-erased values and makes no virtual call per input.

Each runtime operation is a struct with typed `Inputs` and `Outputs` and a static `Execute` function from one to the other. It knows nothing about graphs:

```cpp
struct MultiplyOperation {
   struct Inputs { float A = 0.0f; float B = 0.0f; };
   struct Outputs { float Result = 0.0f; };
   static constexpr std::array InputMembers = {&Inputs::A, &Inputs::B};
   static constexpr std::array OutputMembers = {&Outputs::Result};
   static Outputs Execute(const Inputs& inputs) { return {.Result = inputs.A * inputs.B}; }
};
```

The compiler walks the graph once, in topological order, and gives every value a **slot** in one array of floats. It binds each input of each node to a slot: the output slot of the node linked into it, or a new constant slot holding the value of the field the input is bound to. Constant and graph input nodes become no runtime node at all; they only name a slot. Each remaining node is recorded as its slots plus a pointer to `ExecuteNode<MultiplyOperation>`, a function template instantiated once per operation, which copies the input slots into an `Inputs`, calls `Execute`, and copies the `Outputs` back. That instantiated pointer is the one place the operation's type is erased, as `ComponentRegistry` erases component types. Evaluation is then a loop over the compiled nodes, calling their pointers.

**Value storage.** Math has one value type, so one array. A domain with several value types starts with one array per type, which keeps every access typed. Packing every value into one byte buffer at computed offsets is faster, but needs casts from raw bytes, and is worth it only if profiling says so. Large values (poses, point sets) would be held by reference or handle rather than copied into `Inputs`, and memory needed only during one evaluation would come from a per-evaluator `std::pmr::monotonic_buffer_resource`; math needs neither.

**Value edits without recompiling.** The slots are laid out as `[constants | graph inputs | node outputs]`. Constants (inline input values, constant nodes) live in the compiled graph and are copied into the slots at the start of each evaluation, so `CompiledMathGraph::SetConstant(node, field, value)` changes the next result at once. The `NodeGraph` example uses this when a value is dragged, recompiling only when the structure changes (a link, or a node added or removed). Compiling records which node and field each constant came from, so that the editor can find it.

**State belongs to the instance.** A `MathGraphInstance` holds the slots and its own values of the graph's inputs. Evaluating does not change the compiled graph, so one compiled graph serves any number of instances, on any number of threads, each with its own inputs. Domains whose nodes keep state between evaluations (playback times, the active state of a state machine) keep it in the instance in the same way, laid out by their compiler, rather than in the nodes.

## Saving and loading

`SaveGraph` and `LoadGraph` (`Graph/GraphSerializer.h`) write and read graph files (`.pkgraph`), which are JSON, like scene files, so that graphs diff and merge under version control:

```json
{
   "format": "Pikzel Graph",
   "version": 3,
   "kind": "test.outer",
   "properties": {"skeleton": "..."},
   "inputs": [
      {"name": "speed", "type": "Float", "default": 1.5, "min": 0, "max": 10, "unit": "m/s"}
   ],
   "nodes": [
      {"id": 1, "type": "test.machine", "version": 1,
       "children": {"states": {"kind": "test.states", "nodes": [...], "links": [...]}}},
      {"id": 2, "type": "test.loop", "version": 1, "properties": {"iterations": 7}, "children": {...}},
      {"id": 3, "type": "graph.input", "version": 1, "properties": {"input": "speed"}}
   ],
   "links": [
      {"from": [3, "value"], "to": [2, "initial"]}
   ],
   "layout": {"1": [120, 40], "2": [320, 40]}
}
```

(Shown compacted; the files are indented.) The file is the **authored graph**, nothing more. Loading does not flatten child graphs, generate nodes or insert adapters, so what the editor shows is what is in the file, and compilers do any such rewriting in their own copy.

**Everything is saved by name**: node types, pins, properties, enum values and graph kinds. Nothing depends on the order node types were registered in, so registering domains in a different order, or adding a domain, never changes how an existing graph loads or saves. Node ids are saved as numbers, because they are the graph's own identifiers rather than an index into anything; a loaded graph's counter resumes after the highest id, so new nodes never reuse one. Editor state (selection, imgui-node-editor's ids) is never saved, and layout has a section of its own, written in node order so the file depends only on the graph, that compilers never read.

Properties, link properties, graph properties and graph inputs' defaults are all described fields, and are written by the same code as scene components (`Core/FieldSerialization.h`): a Float is saved the same way whether it is a light's intensity or a blend weight. A graph input's default value has no struct of its own, so `MakeGraphInputField` describes it as a field whose object is the `std::any`, and the same code reads and writes it. Optional values are left out when absent, as in scene files, and an empty properties object is not written.

### What this program does not know

Graphs outlive the programs that made them. A graph may be opened by a tool that has not registered every domain, or by an older build than the one that saved it. Losing data in either case would be far worse than failing to compile, so loading separates problems into two groups:

- **Problems the graph can be loaded despite** become warnings in the same `Diagnostic` form as validation. A node whose type is not registered, or that was saved by a *newer* version of its type, is kept as it was saved: `Node::unknownData` holds its JSON text, and saving writes it back unchanged, with its children and the links to it. Validation reports such nodes as errors, so the graph does not compile, but opening and saving it loses nothing. Properties a type no longer has, layout for nodes that are not there and duplicate links are skipped with a warning.
- **Problems that make the file unreadable** throw `std::runtime_error` with the position of the problem: not JSON, not a graph file, a newer file format, a node without an id, two nodes with one id, a link to a node that is not there, a value of the wrong type. Loading builds a separate graph and returns it only if all of it was read, so nothing is half-loaded.

Unknown nodes are held as JSON text rather than a JSON value so that `Graph.h` stays free of JSON types, as the rest of the engine's public headers are.

### Migrations

A node type has a version (`NodeSettings::version`), saved with every node. When a type's saved form changes, its version is incremented and a migration registered that rewrites the old form into the new:

```cpp
Pikzel::GraphMigrations migrations;
migrations.Add("test.gain", 1, [](Pikzel::NodeMigrationContext& context) {
   context.RenameProperty("gain", "amount");
   context.RenamePin("in", "input");
});
const auto graph = Pikzel::LoadGraph(path, registry, diagnostics, &migrations);
```

Migrations run as nodes are loaded, before their properties are read, one version at a time (a node saved at version 1 of a type now at version 3 goes through the migrations from 1 and from 2), and the loader renames the pins of the node's links as each migration says, in the same order. A migration's renames are all from the names before it, so it can swap two. The loaded graph is then entirely in the current form, and saving it writes the current versions. The alternative, keeping old forms alive in loaded graphs through compatibility nodes or versioned descriptions, would make every compiler and the editor handle every old form forever; migrating once at the boundary confines old forms to the migrations.

The file as a whole has a version too, for changes to its own structure rather than to a node type's. Those are migrated in the same spirit, on the JSON before it is read (`MigrateDocument` in `GraphSerializer.cpp`), so the reader only knows the current form. Version 2 renamed parameters graph inputs: the root's `"parameters"` became `"inputs"`, the `graph.parameter` node became `graph.input`, with its property renamed to match, and the child graph interface nodes, which had been `graph.input` and `graph.output`, became `graph.interfaceInput` and `graph.interfaceOutput`. Version 3 made a link's `"conditions"`, a state machine transition's list of conditions that must all hold, its `"conditionGroups"`, a list of groups any of which may hold (see [Animation.md](Animation.md#state-machines)): the old list becomes the only group. As that renaming shows, a version 1 file cannot be read by name alone, which is why the file's version is checked before anything in it is.

Migrations work on the saved JSON, the only place an old form still exists, because the old properties struct is gone. That makes `GraphMigration.h` the one public header that includes `FieldSerialization.h`, and code that registers migrations links `nlohmann_json` itself. A node saved at an older version with no migration registered is read as it is, with a warning, which works when the change was only an addition.

## The math nodes

`examples/NodeGraph/MathNodes.h` registers a tiny domain: a `math` graph kind with constant, add, multiply and output nodes, and `MathCompiler.h` compiles and evaluates it. They live with the `NodeGraph` example rather than in the engine, which ships no domain nodes, and the unit tests compile the same files. A nested test domain (`examples/NodeGraph/TestNodes.h`), used by the tests, the example and the editor, is shaped like an animation graph: a state machine whose transitions carry properties and whose states each own a blend graph, two levels deep.

## The editor

`GraphEditor` (`PikzelImGui/GraphEditor.h`) is a widget that shows one graph as nodes and links and edits it. It is the only code in the engine that uses [imgui-node-editor](https://github.com/thedmd/imgui-node-editor), and it is a widget rather than a panel: it edits a graph it does not own, and the host program owns the document (the graph, its file and its undo history), supplies the registry and decides where the widget goes. Two programs host it: the `NodeGraph` example puts it in a plain window, and `PikzelEd`'s graph panel puts it in a dockable panel with a tab per open file.

```cpp
GraphEditResult result = editor.Draw("Graph", graph, registry, diagnostics);
result |= editor.DrawInputs(graph, registry);
result |= editor.DrawProperties(graph, registry);
if (!result.finishedEdit.empty()) {
   history.Record(result.finishedEdit, graph);
}
```

**Showing a running graph.** `Draw` optionally takes a `NodeDebugState` per node, which the host fills from whatever runs the graph: a weight from 0 to 1 (a node at 0 is faded, and links are drawn thicker and brighter the more the node they leave contributes; a node given no weight, such as a value input, takes the weights of the nodes it feeds, each of its links weighed by the node it goes to and the node by the most used of them, so that a value feeding only unused nodes fades with them), a progress bar, and a line of live values. The editor gives them no meaning of its own, so the widget stays free of any one kind of graph; the editor's graph panel fills them from a character's animation graph as it plays (see [Animation.md](Animation.md#debugging)). Nodes are named by path, as diagnostics are, so a host can describe nodes inside child graphs too, as the graph panel does for an animation graph's state machines and states.

Selecting a link shows its properties, if its graph's kind has any, under a title naming the two nodes it joins (by their titles, so a transition reads "Link Walk to Run").

### Translating to and from imgui-node-editor

imgui-node-editor draws nodes, pins and links, and handles panning, zooming, selection and dragging, but it knows them only by number. The editor's work is translating between those numbers and the graph model:

- **Ids.** A node's imgui-node-editor id is its `NodeId`. A pin's is made from its node's id and its index among the node's pins (`node << 16 | (index + 1)`), so it can be turned back into a `PinRef` without a lookup table. Links have no id in the model, so the editor numbers them as it first sees them, keyed by their two ends. None of these ids are saved.
- **One context per graph.** Each graph shown (the root, and each child graph opened) has its own imgui-node-editor context, so each keeps its own pan, zoom and selection. Contexts are created with no settings file (`SettingsName = nullptr`): node positions belong to the graph's layout, not to an editor settings file, and nothing else imgui-node-editor would save is worth keeping.
- **Positions.** The graph's layout stores each node's top-left corner in logical pixels; the editor multiplies by the UI scale when placing nodes and divides when reading them back, so a graph laid out on one display looks the same on another. Nodes are placed only when they first appear or the graph's layout changes (by undo, say), not every frame, which would fight imgui-node-editor's own dragging. A finished drag, reported by imgui-node-editor's `QueryEdit`, writes the new positions into the layout as one undoable edit.
- **Creating links.** While a link is dragged, `CheckNewLink` (`Graph/GraphValidation.h`) decides whether it may be made, applying the same rules validation does: direction, pin types (including a graph input node's output, typed by its graph input), a single link into an input, and cycles where the graph's kind forbids them. A refused link shows the reason beside the cursor. A link into an input that already has one replaces it, and says so before the mouse is released.
- **Deleting.** imgui-node-editor reports deleted nodes and links, and the editor removes them from the graph, nodes first, since deleting a node deletes its links too.

**Drawing nodes.** Each node's title sits on a colored bar. A node type can be registered with a color (`NodeSettings::color`), normally that of the pin type it is about, so that a Play Clip's bar is the clip's cyan and an Output Pose's the pose's yellow, each darkened so that the white title reads on it (a registered color keeps its brightness relative to others, so the blend nodes' duller yellow gives a darker bar than the Output Pose's). Otherwise nodes of one category share a color, worked out from a hash of the category's name as pin colors are from their type's, so a domain's categories get colors without registering any; the built-in input and output nodes, and nodes of unknown type, have fixed colors from `Theme.h`. imgui-node-editor has no title bars of its own, so the bar is drawn after `EndNode`, when the node's size is known, onto the node's background draw list (`GetNodeBackgroundDrawList`), which sits under the node's contents and border. Each pin's icon has an arrowhead pointing right, the way values flow from outputs to inputs. A graph input node labels its one output with the name of the graph input it reads, rather than spending a row on the name and another on a pin called "Value".

**Links between nodes.** Links of a pin type drawn between nodes (`PinTypeDescription::isDrawnBetweenNodes`), such as transitions, are drawn as straight arrows from the edge of one node to the edge of the other, as state machines are drawn in most tools, rather than as curves out of one pin row and into another: in a state machine every link leaves the same "Out" row and enters the same "In" row, so curves tangle. Nodes one above the other are joined by a vertical arrow, and nodes side by side by a horizontal one, through the middle of the span they share; others along the line between their centres. Two links running opposite ways between the same nodes are moved apart sideways, and a link from a node to itself loops out of its right edge. imgui-node-editor draws a link from the pivot of one pin to the pivot of another, and a pivot need not lie on its pin, so each such link gets two pins of its own with no area, one on each node, whose pivots are the arrow's ends, worked out each frame from where the nodes were drawn last frame (`PlaceArrows`); `LinkStrength` 0 makes the curve straight and `PinArrowSize` adds the head. The links stay ordinary imgui-node-editor links, hovered, selected, deleted and given context menus like any other. The pins themselves get no rows: an output has a handle before the node's title to drag new links out of, and while one is being dragged each node's input of the type covers the whole node, so the link can be dropped anywhere on it. The cost is that, while a node is dragged, the far ends of its arrows trail it by a frame.

Dragging a link into empty space, or right-clicking the background, opens the **node palette**: the node types the registry allows in this graph's kind, searchable by name, and when a link was being dragged, only those with a pin it can connect to. The new node is placed where the palette was opened and linked to the dragged pin.

**Inline values.** An unlinked input bound to a property field shows an editor for the value inside the node, for the field types that fit (numbers, booleans, strings); others are edited in the properties. **Properties** shows what is selected: the selected node's fields through the same `DrawField` widgets the scene properties panel uses, the selected link's properties, or the selected graph input. One thing is selected at a time, a graph input or what is selected on the canvas: choosing one clears the other.

**Graph inputs** have a list of their own (`DrawInputs`), since they belong to the root graph rather than to any graph shown on the canvas. It shows each input's name in its pin type's color (selected with a muted grey rather than the accent, which would clash with them), with buttons to add and remove inputs. The input selected there is edited in the properties, which both hosts draw below the list: its name (renaming updates everything that names it, the graph input nodes that read it and transitions' conditions alike: `RenameInputReferences` finds every field described with `FieldHint::GraphInput`, so the editor needs to know nothing of animation), its type, its default value and, for numbers, its limits and unit. Changing an input's type resets its default value and keeps the links from the nodes reading it, which validation reports where they no longer fit, so the change can be undone or the input changed back without losing them. Dragging an input from the list onto the canvas creates a graph input node reading it where it is dropped. The canvas is not an ImGui item, so its rectangle is made a drop target with `BeginDragDropTargetCustom`; the payload names the editor rather than the input, so that an input dragged onto another document's canvas does nothing.

**Child graphs.** Clicking *[open]* in a node's title, or double-clicking the node anywhere but its title, opens its first child graph, and its context menu opens any of them; breadcrumbs above the canvas lead back up. The editor remembers the path of node ids and slot names it followed, not pointers into the graph, so undo replacing the graph does no harm: if a node on the path is gone, the editor goes back up to the deepest graph still there.

**Diagnostics** from validation and the domain compiler are matched to nodes by their paths, so only those for the graph shown are drawn on its nodes (a border in the error or warning color, with the messages in its tooltip), and problems inside a node's child graphs are shown on the node too, so they can be found from the top. Problems with the graph as a whole are listed above the canvas. Nodes of unknown types (section "What this program does not know") are drawn with the pins their links use, so a graph from a newer program can be viewed and the rest of it edited.

### Undo, and what changed

Each document keeps a `GraphHistory` (`PikzelImGui/GraphHistory.h`): a list of snapshots of the whole graph, one per step, starting with the graph as opened. Undoing moves back a snapshot and hands the host a copy. This is the scene editor's approach (`UndoHistory`), and for the same reasons: an edit is recorded by copying the data after it, with no command class per kind of edit, so every edit is undoable by construction. Hand-authored graphs are small; if one proves too large, snapshotting only what changed is a later optimisation. The history also remembers which step was last saved, so a host knows whether its document has unsaved changes, even after undoing back to the saved state.

`Draw` and `DrawProperties` report what they changed as a `GraphEditResult`:

- `change` is how much changed: nothing, only `Layout` (positions, which no compiler reads), `Values`, or `Structure` (nodes, links or graph inputs added or removed).
- `node` and `field` name the one value changed, when that is all that changed.
- `finishedEdit` names the edit for the undo history ("Add Multiply"), and is set only on the frame an edit finishes. A value being dragged changes the graph every frame, but becomes one undo step when the mouse is released.

This is what lets a host with a compiled graph avoid recompiling while a value is dragged. The `NodeGraph` example compiles its math graph and shows the result; when a single constant changes, it calls `CompiledMathGraph::SetConstant`, and it recompiles only for structural changes. The result updates live, every frame of the drag.

### The hosts

`examples/NodeGraph` registers the math and test nodes, opens a graph file named on the command line (or `NodeGraph.pkgraph`), and shows the graph, its inputs, its properties, and the result of compiling and evaluating it with any problems found. *File* creates a new math graph or a nested test graph and saves; *Edit* undoes and redoes.

In `PikzelEd`, the graph panel (`PikzelEd/Panels/GraphPanel.h`) opens graph files from the asset browser, where `.pkgraph` files are sources like any other (double-click one to open it). Each document has its own tab, undo history and `GraphEditor`, and is checked as it changes: an animation graph by compiling it, so that the compiler's problems show on the nodes too. *New* creates an animation graph, and closing a tab with unsaved changes asks first. Saving a graph compiles it as an asset, and characters playing it pick up the change. If its file was changed outside the editor since, a graph with no unsaved changes is loaded again as an undo step, and saving one that has some asks which to keep (see [Editor.md](Editor.md#scene-files)). The editor registers only the engine's animation nodes; the math and test nodes stay with the example and the tests. `DrawProperties` takes the asset database, so that a node's asset property (a Play Clip's clip) shows the asset's name and takes an asset dragged onto it. It also takes the host's `NodeActions`, drawn below a selected node's properties, for buttons that need what only the host knows: the graph panel's places a blend space's samples at its clips' speeds, which needs the clip and skeleton assets (see [Animation.md](Animation.md#blend-spaces)). The editor widget itself stays free of any domain's node types.
