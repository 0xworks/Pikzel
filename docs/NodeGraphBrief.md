# Node Graph Framework: Architecture Brief

**Status:** In progress. Phase 1 (preparatory refactors) is done: field JSON code is in `Core/FieldSerialization`, and the ImGui integration and field widgets are in `PikzelImGui`.
**First client:** animation graphs.
**Later clients:** procedural content generation, sound graphs, character AI (behaviour trees and state machines), possibly shader graphs.

This brief describes a node graph framework built as a Pikzel subsystem. It replaces an earlier, engine-independent brief. The main changes are:

- The framework is part of the engine runtime and builds on `Core` (reflection, logging, asset ids, RTM), not a standalone library.
- What the clients share is **authoring**: the graph model, node registration, validation, serialization and the editor. **Execution is per domain**: each client compiles a graph into its own runtime representation. There is no generic evaluator interface.
- Node properties and inline pin values are described with the engine's existing field reflection (`Core/Reflection.h`).
- Nested graphs (with defined interfaces), links that carry data, and graph parameters are part of the first design, because animation state machines need them and every later client does too.
- Undo uses before-and-after snapshots, like the scene editor, rather than a command layer.
- The editor is built on thedmd's imgui-node-editor rather than a custom node renderer.

Read [ComponentReflection.md](ComponentReflection.md) first: much of this design reuses its patterns.

------------------------------------------------------------------------

## 1. Purpose and scope

Several engine features are naturally authored as graphs of connected nodes. They differ greatly in how they *run*:

| Client | When and where it runs | Runtime shape |
|---|---|---|
| Animation graph | Every frame, per character, on worker threads | Compiled node tree producing a pose; per-character state (clip times, current state) |
| Sound graph | On the audio thread, in real time | DSP chain that must not allocate or lock |
| Character AI | Ticked per agent, often not every frame | Behaviour tree or state machine with state retained between ticks |
| Procedural content | Offline, in the asset compiler or editor | Dataflow over large data (points, meshes), with caching |
| Shader graph | Offline | Generated Slang source |

A single evaluator serving all of these would be either nearly empty or a poor fit for each one. What they do share is substantial: a data model of nodes, pins and links, a catalogue of node types, type checking of connections, saving and loading with versioning, and an editor for building graphs by hand. The framework provides those. Each client provides its node types and a **compiler** that turns a graph into the client's own runtime data.

### Non-goals

- A universal execution model or generic evaluator.
- A complete visual scripting language.
- A replacement for Houdini or Blender Geometry Nodes.
- Robotics or simulation workflows (excluded by AGENTS.md).
- A custom node-editor widget library: imgui-node-editor provides drawing and interaction.

------------------------------------------------------------------------

## 2. Where it lives and what it depends on

```text
src/Pikzel/Graph/           Runtime: model, registry, validation, serialization, shared compile helpers
src/Pikzel/Animation/       Animation node types and the animation graph compiler (first client)
src/PikzelImGui/            Shared editor-side library: ImGui integration, field widgets, graph editor
src/PikzelEd/               The editor application: links PikzelImGui and adds graph documents and panels
examples/NodeGraph/         Standalone graph editing demo: links Pikzel and PikzelImGui, not the editor
tests/Graph/                Unit tests
```

A small math node set (constant, add, multiply, output) and its compiler are used by both the unit tests and the `NodeGraph` example. They live with the example and the test target compiles the same files; they are not part of the engine library, which ships no domain nodes.

`PikzelImGui` is a new static library on the editor side of the runtime/editor boundary. It holds what more than one tool needs: the engine's ImGui integration (the ImGui layer and its NRI renderer, currently in `PikzelEd/ImGui`), the per-`FieldType` widgets, and the graph editor presentation. Code inside an executable cannot be linked by another program, so without this library the graph editor could only ever run inside `PikzelEd`. With it, the `NodeGraph` example, and later tools such as an asset viewer or animation previewer, use the same code. The runtime library `Pikzel` still has no ImGui dependency.

`Pikzel/Graph` may depend on `Core` (reflection, logging, filesystem, `AssetId`), RTM and nlohmann/json (already used by the scene serializer; keep it out of public headers, as there). It must not depend on `Scene`, EnTT, the renderer, NRI, Dear ImGui or imgui-node-editor. It must work headlessly, so the asset compiler and runtime builds can load and compile graphs.

Domain node types live in the domain's own subsystem. The graph library knows nothing about animation, sound or AI.

**Why not a standalone library?** A standalone library could not use `FieldDescription`, `AssetId` or the engine's JSON helpers, and would end up re-implementing field reflection, property editing and serialization that the engine already has. The boundary that matters is "no dependency on Scene, Renderer or the editor", and depending on `Core` keeps it.

imgui-node-editor is a new dependency of `PikzelImGui` only, already listed in AGENTS.md's technology table.

------------------------------------------------------------------------

## 3. The graph model

The authored graph is a **value type**: plain data that can be copied, compared and saved. That makes snapshot undo trivial (section 9), and keeps the model easy to inspect in a debugger and in tests.

Illustrative shape (names follow engine conventions; details to be settled in Phase 2):

```cpp
namespace Pikzel {

class Graph; // nodes own child graphs, so the types refer to each other

// Unique within one Graph, never reused, assigned from a per-graph counter. Saved in files, so
// it must be stable; a counter keeps files deterministic and diffs readable.
enum class NodeId : uint32_t { Invalid = 0 };

// One end of a link. The pin is identified by the name given in its node's description, never
// by its display label or its position in the pin list.
struct PinRef {
   NodeId node = NodeId::Invalid;
   std::string pin;
};

struct Link {
   PinRef from; // an output pin
   PinRef to;   // an input pin
   // Data carried by the link, if its graph kind declares any: for example a state machine
   // transition's duration and conditions. Empty for plain dataflow links.
   std::any properties;
};

struct Node {
   NodeId id = NodeId::Invalid;
   std::string type; // registered node type, such as "anim.blend2"
   // An instance of the node type's properties struct (see section 4).
   std::any properties;
   // Graphs owned by this node, by slot name: a state machine node owns a graph of states, and
   // each state owns a blend graph.
   std::vector<std::pair<std::string, Graph>> children;
   // Set when the node's type was not registered when the graph was loaded: the node's saved
   // JSON, kept so that saving the graph again does not lose it.
   std::optional<std::string> unknownData;
};

// A value the graph reads but does not compute, supplied by whoever runs the graph: gameplay
// code for an animation graph (speed, a jump trigger), the asset compiler for a procedural one
// (a seed), an agent's blackboard for a behaviour tree. Each runtime instance has its own values.
struct GraphParameter {
   std::string name;
   std::string type;      // registered pin type
   std::any defaultValue; // only for pin types that map to a FieldType (section 4.2)
   // Editor hints (limits, unit) are stored as owned values here, because they come from the
   // graph file rather than from code, unlike FieldSettings' string views.
};

// Editor layout. Saved with the source graph; compilers never read it.
struct GraphLayout {
   std::unordered_map<NodeId, std::array<float, 2>> positions;
   // Later: comments, groups, reroute points.
};

class Graph {
public:
   explicit Graph(std::string kind);

   NodeId AddNode(std::string type, std::any properties);
   void RemoveNode(NodeId id); // also removes links to and from it
   bool AddLink(Link link);    // structural check only; type checking is validation's job
   void RemoveLink(const PinRef& to);

   void AddParameter(GraphParameter parameter);
   void RemoveParameter(std::string_view name);

   const std::string& GetKind() const;
   const Node* FindNode(NodeId id) const;
   Node* FindNode(NodeId id);
   std::span<const Node> GetNodes() const;
   std::span<const Link> GetLinks() const;
   std::span<const GraphParameter> GetParameters() const;
   GraphLayout& GetLayout();

private:
   std::string m_Kind; // registered graph kind, such as "animation"
   std::vector<GraphParameter> m_Parameters; // declared on the root graph only
   std::vector<Node> m_Nodes;
   std::vector<Link> m_Links;
   GraphLayout m_Layout;
   uint32_t m_NextNodeId = 1;
};

}
```

Points to note:

- **Graph kind.** Every graph declares its kind explicitly, and the kind is saved. The kind decides which node types it may contain, whether links carry properties, and whether cycles are allowed. It does not decide how the graph runs; that is the compiler's business.
- **Nesting is in the model from the start.** Animation graphs nearly always contain state machines, behaviour trees are hierarchical, and procedural graphs need loop bodies. A node declares named child-graph slots, each with a graph kind (section 4). Subgraphs that are *references to other graph assets* are a later, separate feature.
- **Child graphs have a declared interface.** A slot declares the values that pass into and out of its child graph: a state's blend graph produces one pose; a procedural loop body receives the iteration index and the value carried from the previous iteration, and returns the next one. Inside the child graph, these appear as the pins of two built-in nodes, `graph.input` and `graph.output`. The framework defines the interface and validates it; what crossing the boundary *means* (run once, run N times, run while a state is active) is the domain compiler's decision. Interfaces fixed by the node description come first; interfaces the author edits per node (a user-defined subgraph with chosen inputs) need dynamic pins and come later.
- **Graph parameters are part of the shared model.** Every planned client needs values supplied from outside at run time, so they are declared once, on the root graph, rather than reinvented per domain. A built-in `graph.parameter` node reads one by name, in the root graph or any child graph. Its output's pin type comes from the parameter's declaration, which makes it the one pin whose type is not fixed by its node description; validation and the editor handle it specifically rather than through a general dynamic-type mechanism.
- **Pin-to-pin links everywhere.** State machine transitions are modelled as links between a state's `out` and another state's `in` pin, carrying a transition properties struct. This keeps one link model for every graph kind, and matches how state machines are usually drawn with imgui-node-editor.
- **Mutation is plain.** `Graph` methods change the data directly. There is no observer or command layer; the editor records undo by snapshotting (section 9).
- **`std::any` for properties** follows `ComponentDescription::copy` and `assign`. Properties structs must be copyable and default-constructible, as registered components must be.

------------------------------------------------------------------------

## 4. Node types, pins and reflection

### 4.1 Node types are described like components

A node type is a C++ struct of authored properties, registered once with a builder, exactly as components are registered with `ComponentRegistry`. The registry is an ordinary object that the program creates and fills explicitly, not a global filled by static initialisers (see "The registry is an object, not a global" in ComponentReflection.md).

**An input pin can be bound to a field.** When the pin is not connected, the field holds the pin's value, edited inline on the node or in the properties panel. When it is connected, the value comes from upstream. Fields not bound to pins are plain properties.

```cpp
struct BlendNode {
   float Weight = 0.5f;
   BlendSyncMode SyncMode = BlendSyncMode::None;
};

registry.RegisterNode<BlendNode>("anim.blend2", {.category = "Blend", .graphKinds = {"animation"}})
   .Input("a", "anim.Pose")
   .Input("b", "anim.Pose")
   .Input<&BlendNode::Weight>("weight", {.min = 0.0f, .max = 1.0f}) // pin with an inline value
   .Field<&BlendNode::SyncMode>("syncMode", {.enumValues = s_SyncModeNames}) // property only
   .Output("pose", "anim.Pose");
```

The builder produces a `NodeDescription`:

```cpp
struct PinDescription {
   std::string_view name;   // stable identifier, saved in links
   std::string label;       // made with MakeDisplayLabel unless given
   PinDirection direction = PinDirection::Input;
   std::string_view type;   // registered pin type, such as "anim.Pose" or "Float"
   // For an input bound to a field: the index of that field in NodeDescription::fields.
   std::optional<std::size_t> field;
   bool allowsManyLinks = false; // inputs accept one link unless set; outputs accept many
   bool isRequired = false;      // an unbound, unconnected required input is a validation error
};

struct ChildGraphSlot {
   std::string_view name; // "states"
   std::string_view kind; // "animation.statemachine"
   // Values passed into and out of the child graph. Inside it, they are the pins of the
   // built-in "graph.input" and "graph.output" nodes (section 3).
   std::vector<PinDescription> inputs;
   std::vector<PinDescription> outputs;
};

struct NodeDescription {
   std::string_view type; // "anim.blend2": stable, saved in files
   std::string label;
   std::string_view category;
   std::string_view description;
   std::vector<std::string_view> graphKinds; // graph kinds this node may appear in
   uint32_t version = 1;                     // bumped when the saved form changes (section 8)
   std::vector<FieldDescription> fields;     // Core/Reflection.h, unchanged
   std::vector<PinDescription> pins;
   std::vector<ChildGraphSlot> childGraphs;
   std::any (*create)() = nullptr;           // a default-constructed properties struct
};
```

Note what a `NodeDescription` does **not** contain: an evaluate callback. How a node runs belongs to the domain's compiler and runtime (section 7). The generic description is what authoring needs and nothing more.

**What this reuses.** Because node properties are ordinary described fields:

- The properties panel and inline pin widgets reuse the editor's existing per-`FieldType` widgets.
- Saving and loading reuse the scene serializer's per-`FieldType` JSON code, including paths saved relative to the file and `AssetId`s.
- `FieldSettings` (limits, units, hints, `isSaved`, `isEditable`) apply to node properties without change.
- Registration gets the same compile-time checks: a member of the wrong struct, or a type with no `FieldType`, is a compile error.

### 4.2 Pin types are separate from field types

There are two different notions of type here, and they must not be merged:

- **`FieldType`** (existing) is a deliberately *closed* set of types for data that is authored, saved and edited. Every tool has a case for each.
- **Pin types** are an *open* set of names for values that flow along links at run time: `anim.Pose`, `pcg.PointSet`, `audio.Signal`, `ai.Status`. Most of them are never saved or edited, and only their domain knows what they are.

A pin type is registered by name, and optionally maps to a `FieldType`:

```cpp
struct PinTypeDescription {
   std::string_view name;               // "anim.Pose", "Float"
   std::string label;
   std::optional<FieldType> fieldType;  // set if an unconnected input of this type can hold an inline value
};
```

The registry creates a pin type for each `FieldType` automatically (`Float`, `Bool`, `AssetId`, ...), and an input bound to a field takes its pin type from the field. Domain pin types such as `anim.Pose` have no `FieldType`, so their inputs can only be connected, never given an inline value. The editor's colour and shape for each pin type is presentation, kept on the editor side.

Adding a pin type therefore touches only the domain that owns it. Adding a `FieldType` still means a case in every tool, so `FieldType`s continue to be added only when a client needs one.

The generic graph library never names a domain's pin types. If `Pikzel/Graph` ever mentions `Pose`, `Mesh` or an audio buffer, the boundary has been broken (see section 12).

Later, caching compilers (procedural content in particular) will want to recognise that a node's inputs are unchanged since the last run and reuse its result. That needs a content hash for values, so pin types may gain an optional hash operation. It is not implemented until a client needs it, but the pin type description is the place it will go.

### 4.3 Graph kinds

Graph kinds are registered too, so that validation and the editor know their rules:

```cpp
registry.RegisterGraphKind("animation", {.allowsCycles = false});

registry.RegisterGraphKind<TransitionSettings>("animation.statemachine", {.allowsCycles = true})
   .Field<&TransitionSettings::Duration>("duration", {.min = 0.0f, .unit = "s"})
   .Field<&TransitionSettings::Condition>("condition"); // representation of conditions: open question
```

The optional template argument is the struct carried by links in graphs of that kind.

### 4.4 Compatibility and conversion

Initially a connection is allowed only between identical pin types. Conversion rules (integer to float, scalar broadcast to vector for shader graphs) come later, as explicit registered rules, never as surprising implicit conversions.

### 4.5 Gaps in reflection to close when needed

- **Arrays.** `FieldType` has no array type. Multi-input blends, blend spaces and mixers need variable-length data and dynamic pin counts. This is likely to be needed early in animation work, and should be designed then, not deferred to the end.
- **Other value types** (signed integer, two- and four-component vectors, colour with alpha, matrix) are added as `FieldType`s when a client needs them, following the existing closed-set rule.
- **Schema versions.** `FieldDescription` has no notion of a struct's version; `NodeDescription::version` and the migration hook (section 8) provide it.

------------------------------------------------------------------------

## 5. Registration API summary

One `NodeRegistry` object holds pin types, graph kinds and node types. Each domain provides a function that fills it, following `RegisterSceneComponents`:

```cpp
NodeRegistry registry;
RegisterAnimationNodes(registry); // pin types, graph kinds and nodes of the animation subsystem
```

Registration happens at startup; afterwards the registry is only read, which is safe from any number of threads. Names are views and must outlive the registry (normally string literals). Lookups may be linear, as in `ComponentRegistry`, until profiling says otherwise.

------------------------------------------------------------------------

## 6. Validation and diagnostics

Validation is a free function over a graph and a registry, recursing into child graphs:

```cpp
struct Diagnostic {
   DiagnosticSeverity severity = DiagnosticSeverity::Error;
   std::vector<NodeId> path; // from the root graph down through owning nodes to the node concerned; empty for the graph itself
   std::string pin;          // empty if not about a pin
   std::string message;
};

std::vector<Diagnostic> ValidateGraph(const Graph& graph, const NodeRegistry& registry);
```

It reports unknown node types, nodes not allowed in the graph kind, links to missing pins, incompatible pin types, too many links into an input, missing required inputs, cycles in kinds that forbid them, parameter nodes naming a parameter that is not declared, and child graphs whose interface nodes do not match their slot. Diagnostics are data, so the editor can show them on nodes and command-line tools can print them. Compilers add their own domain-specific diagnostics in the same form.

------------------------------------------------------------------------

## 7. Compilation: each domain owns its runtime

AGENTS.md requires that the compiled runtime representation does not depend on editor layout. This brief goes further: the runtime representation is **domain-specific**. Each domain provides a compiler:

```cpp
// In Pikzel/Animation.
std::optional<AnimationGraphAsset> CompileAnimationGraph(const Graph& graph, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics);
```

The graph library supplies shared helpers that compilers build on, as plain functions rather than a framework:

- Topological ordering, and cycle detection that reports the nodes involved.
- Finding the link into an input pin, and resolving an input to "connected to node X pin Y" or "inline value from field Z".
- Walking child graphs.

**Why no generic evaluator?** The original brief proposed an `IGraphEvaluator` interface and a per-node `evaluate` callback using `context.GetInput<float>("A")`. For the clients listed in section 1 that interface would carry almost no shared behaviour, and the callback's shape (looking up inputs by name, passing type-erased values on every evaluation) is wrong for the performance-sensitive ones. An animation graph evaluated for a hundred characters a frame wants inputs resolved to indices at compile time and typed data in contiguous arrays; a sound graph must not allocate on the audio thread; a shader graph produces source code, not values. Each domain is better served by a compiler designed for its runtime, built on shared helpers.

### 7.1 A recommended pattern for dataflow compilers

Not a framework class: a pattern that dataflow-style compilers (procedural content, the math test compiler, and possibly animation) are expected to follow, so that inputs are resolved once at compile time and execution sees only typed data.

Each runtime node type has typed input and output structs and a static function that computes one from the other:

```cpp
struct MultiplyNode {
   struct Inputs {
      float A = 0.0f;
      float B = 0.0f;
   };
   struct Outputs {
      float Result = 0.0f;
   };
   static Outputs Execute(const Inputs& inputs, EvaluationContext& context);
};
```

The compiler walks the graph in topological order and, for each node:

1. Assigns a storage slot to each output.
2. Binds each input to either an upstream output's slot or a constant slot (an inline value or a parameter, see 7.2).
3. Records a function pointer to `ExecuteNode<MultiplyNode>`, a function template instantiated once per node type, which gathers the bound slots into an `Inputs`, calls `Execute` and writes the `Outputs` back to their slots.

Evaluation is then a loop over compiled nodes calling their function pointers. There are no name lookups, no tagged-union values and no virtual calls per input on the hot path; the type is erased in exactly one place, the instantiated function pointer. This is the same idea `ComponentRegistry` uses to reach components without naming their types, applied to execution.

Details each domain decides for itself:

- **Value storage.** The simplest choice, and the starting point, is one array per value type the domain uses, indexed by slot, which keeps all access typed. Packing every node's inputs and outputs into one byte buffer at computed offsets is faster, but needs casts from raw bytes; adopt it only if profiling shows the simple version is too slow.
- **Large values.** Poses, point sets and buffers are not copied into `Inputs`; the structs hold references or handles to storage owned by the evaluation.
- **Temporary memory.** Memory needed only during one evaluation comes from a per-evaluator `std::pmr::monotonic_buffer_resource`, released all at once when the evaluation ends and reused by the next. AGENTS.md asks for `std::pmr` to be considered before custom allocators, and this is exactly the case it suits.

### 7.2 Value edits without recompiling

Live preview in the editor (dragging a blend weight, changing a procedural seed) must not rebuild the compiled graph on every slider movement. So compiled forms keep two things apart:

- **Structure:** nodes, evaluation order and bindings. Changing a connection, or adding or removing a node, recompiles.
- **Values:** inline input values and parameter defaults, stored in a constants table. The compiler also returns a map from each authored value (node id and pin, or parameter name) to its constant slot, so the editor can write a changed value straight into the compiled graph.

Per-instance parameter values follow the same route: each runtime instance has its own copy of the parameter slots, set by gameplay code, while the compiled structure is shared.

### 7.3 State belongs to the instance, not the node

Animation playback times, the active state of a state machine, a behaviour tree's running node and a filter's history are per-instance state. A dataflow evaluator can be made to carry them by giving nodes hidden storage that survives between evaluations, but that fights a model built for stateless computation, and makes sharing one compiled graph between many instances awkward. Domains with state keep it in their runtime instance data, laid out by their compiler, and leave the compiled graph immutable.

### 7.4 Animation as the first compiler (outline only)

To be designed properly with the animation subsystem, but the expected shape is:

- A **shared compiled asset** per graph: runtime nodes in evaluation order, with inputs resolved to indices and properties copied from the authored structs into runtime structs. Immutable after compilation, so shared by every character using it.
- A **per-character instance** holding mutable state: clip playback times, the current state and transition progress of each state machine, parameter values set by gameplay.
- Evaluation per character as a job on the job system, producing a local-space pose.
- The animation subsystem keeps its own table from node type to runtime-node factory. A small helper can register the authoring description and the runtime factory together, so they cannot drift apart, without the generic `NodeDescription` knowing about runtimes.

Whether graphs are compiled at load time or by the asset compiler into a runtime asset is an open question (section 13). Starting with compiling at load time is simpler, and the compiler is the same code either way.

------------------------------------------------------------------------

## 8. Serialization

Graphs are saved as JSON with nlohmann/json, like scenes, so that they diff well under version control. The JSON code lives in `Graph/GraphSerializer.cpp`; nlohmann types do not appear in public headers.

```json
{
   "format": 1,
   "kind": "animation",
   "parameters": [
      { "name": "speed", "type": "Float", "default": 0.0, "min": 0.0, "max": 10.0, "unit": "m/s" }
   ],
   "nodes": [
      { "id": 3, "type": "anim.blend2", "version": 1, "properties": { "weight": 0.5, "syncMode": "None" } },
      { "id": 4, "type": "anim.stateMachine", "version": 1, "properties": {},
        "children": { "states": { "kind": "animation.statemachine", "nodes": [], "links": [] } } }
   ],
   "links": [
      { "from": [3, "pose"], "to": [7, "a"] }
   ],
   "layout": { "3": [120.0, 40.0], "4": [320.0, 40.0] }
}
```

- **The file is the authored graph.** Loading never rewrites a graph's structure: it does not flatten child graphs, turn parameters into generated nodes, or insert adapter nodes. Anything like that happens only in a compiler's private working copy. The graph the editor shows is then always the graph in the file, and editing and saving it is simple. Systems that expand graphs on load end up keeping the original source alongside the expanded graph, tracking which nodes were generated, and refusing or translating edits to them, which costs far more complexity than it saves.
- **Saved:** format version, graph kind, parameters, node ids, node type names, each node's definition version, property values (by field name, through the existing per-`FieldType` code), links by node id and pin name, link properties, child graphs, and layout in its own section.
- **Never saved:** pointers, function pointers, imgui-node-editor ids, selection, or anything that depends on registration order.
- **Migration.** When a node's saved `version` is older than its description's, a migration function registered with the node type rewrites the node's saved JSON (renaming pins or properties, splitting a node's data) before the fields are read. Migration runs once, on load; the loaded graph is in the current form, and the next save writes the current version. Old forms are never kept alive in the loaded graph through compatibility nodes. The migration hook is declared in the serialization layer, so that the graph model's headers stay free of JSON types. The file `format` version covers changes to the file structure itself.
- **Names, not numbers.** Node types, pin types, pins, enum values and graph kinds are saved by name. Saving an enum's numeric value ties every file to the order of the enum's declaration, so that new values can only ever be appended. Names cost a few bytes and remove that constraint.
- **Readable names in the model.** The graph model keeps names as strings. If a compiler wants hashed identifiers for speed, it creates them in its compiled output; a hash cannot be turned back into a name for an error message, so it does not belong in data that people edit and read diagnostics about.
- **Unknown node types** are kept: the node is loaded with `unknownData` holding its JSON, reported as a diagnostic, shown in the editor as a placeholder, and written back unchanged on save. Links to its pins are kept too.
- **Unknown properties** produce a warning and are skipped, as the scene serializer does; missing ones keep their defaults unless `isRequired`.

The per-`FieldType` JSON functions currently live privately in `SceneSerializer.cpp`. They move to a shared place first (section 10).

------------------------------------------------------------------------

## 9. Editor

The graph editor presentation lives in `PikzelImGui` (section 2) and is the only code that uses imgui-node-editor. It is a reusable widget for editing one `Graph`, not a panel: the host program decides where it appears, owns the graph document (file, undo history, dirty state) and supplies the registry. `PikzelEd` wraps it in a dockable panel with asset browser integration; the `NodeGraph` example puts it in a plain window.

- **Presentation by imgui-node-editor.** Nodes, pins, links, pan, zoom, selection and link dragging come from the library. Pikzel's code translates between it and the graph model: node and pin ids, accepting or refusing a link (using the same compatibility check as validation), creating and deleting.
- **Ids are mapped on the editor side.** imgui-node-editor needs pointer-sized ids unique within an editor context. Node ids can be used directly; pin and link ids are generated by the editor (for example from a node id and pin index) and never saved. Each open graph, and each child graph opened for editing, has its own editor context.
- **Transient state stays in the editor:** selection, hover, open child-graph breadcrumbs, search text.
- **Undo by snapshot.** Each open graph document keeps its own history of before-and-after copies of the `Graph`, the same approach as the scene editor's `UndoHistory` (whose header explains why snapshots were chosen over commands). Hand-authored graphs are small, so copying a whole graph per step is cheap; if one proves too large, snapshotting only the changed nodes and links is a later optimisation. `UndoHistory` itself is specific to scene edits, so the graph editor has its own small history class in `PikzelImGui`, which each host's graph document uses; the shared idea is the snapshot, not the class.
- **Property editing reuses the existing widgets.** Inline values on unconnected inputs, and the properties of the selected node or link, are drawn with the same per-`FieldType` widgets as the scene properties panel.
- **Node creation** uses a searchable palette built from the registry, filtered by the graph's kind.
- **Diagnostics** from validation and from the domain compiler are shown on the nodes they concern.
- **Custom node presentation** (curve editors, clip previews, thumbnails) is an editor-side hook keyed by node type name, added when a node needs it. Ordinary nodes need no drawing code.

------------------------------------------------------------------------

## 10. Preparatory refactors

Before the graph work starts, so that it reuses rather than duplicates:

1. **Field serialization.** Move `WriteField` and `ReadField` out of `SceneSerializer.cpp` into a shared place (for example `Core/FieldSerialization.cpp`, with a header that does not expose nlohmann types), and have the scene serializer use them. Behaviour unchanged; scene tests must still pass.
2. **Shared ImGui library.** Create `PikzelImGui` and move into it the ImGui layer and renderer (`PikzelEd/ImGui`, including its shader build), the shared UI helpers (`PikzelEd/UI`), and `PropertiesPanel::DrawField` as a free function that draws one described field of any object. Have `PikzelEd` link the library and the properties panel call the new function. Behaviour unchanged.

------------------------------------------------------------------------

## 11. Development plan

Each phase leaves the engine building, with tests.

### Phase 1: Preparatory refactors

Section 10. **Done when:** scenes save, load and edit exactly as before, with the field code shared and the editor's ImGui code in `PikzelImGui`.

### Phase 2: Graph model and registry

`Graph`, `Node`, `Link`, child graphs with their interfaces, graph parameters, layout, `NodeRegistry` with pin types, graph kinds and node types, the builder, and the built-in `graph.input`, `graph.output` and `graph.parameter` nodes. The math node set (section 2) and a two-level nested graph kind defined in the tests.

**Done when:** tests build graphs programmatically, including nested ones with interface nodes, links with properties and parameter nodes, without any UI.

### Phase 3: Validation and shared compile helpers

`ValidateGraph`, topological ordering, cycle detection, input resolution. The math nodes' compiler, following the pattern in section 7.1, evaluates `(2 × 3) + 4` to `10`.

**Done when:** each diagnostic in section 6 has a test; the math graph evaluates correctly; changing an inline value or a parameter through the constants table (section 7.2) changes the result without recompiling.

### Phase 4: Serialization

Save and load, including child graphs, link properties, layout, unknown nodes and a migration test.

**Done when:** a graph survives a round trip unchanged, independently of registration order; a graph with an unregistered node type loads with a diagnostic and saves back without loss; an old node version is migrated.

### Phase 5: Graph editor and the NodeGraph example

Add imgui-node-editor to `PikzelImGui`, and build the graph editor widget there: creating and deleting nodes and links with type checking, inline values, the properties of the selected node or link, the node palette, navigating into child graphs, diagnostics, and snapshot undo.

Its first host is `examples/NodeGraph`, which registers the math nodes, opens and saves a graph file, and shows the result of evaluating it, updating live as values are dragged (section 7.2). Building the widget against a small example first proves that it depends only on `Pikzel` and `PikzelImGui`, and gives readers a short program showing the whole framework, from registration to evaluation, without the rest of the editor. Then `PikzelEd` hosts the same widget in a panel, opening graph assets from the asset browser.

**Done when:** in the example, the math graph and a nested test graph can be built, edited, undone, evaluated and saved; the same graphs open and edit in `PikzelEd`.

### Phase 6: Animation graph

Animation pin types, graph kinds and a first set of nodes (clip player, two-way blend, state machine with states and transitions), the animation compiler, and per-character evaluation. Designed together with the animation subsystem.

**Done when:** a character in the editor is animated by a graph built in the editor, including a state machine transition.

### Later, when a client needs them

Arrays and dynamic pins; conversion rules; graph assets referenced as subgraphs; copy and paste; comments and groups; editor-side custom node presentation; debugging (showing values and the active state while the game runs); compile caching for procedural graphs; the next domain compilers.

------------------------------------------------------------------------

## 12. Lessons from existing node graph systems

Mature node graph systems show some recurring problems that this design is meant to avoid. Each rule below backs a decision made earlier in this brief.

1. **The generic layer never names a domain or host type.** A closed list of value types in a supposedly generic core grows with every client: geometry, then materials, then a particular engine's vertex layout, then another engine's state machine pins. Eventually the "independent" core cannot be used without knowing about all of them. Pin types are therefore an open set registered by each domain (section 4.2), and `Pikzel/Graph` contains none of them. This is checked in review.
2. **The saved file is the authored graph.** Expanding or normalising graphs on load (flattening subgraphs, generating nodes for parameters, inserting adapters for old data) makes the editor's graph differ from the file, and the machinery needed to reconcile them comes to dominate the system. Loading migrates data once and changes nothing else; expansion happens only in compilers (section 8).
3. **Save names, and keep names readable.** Saving enum ordinals forces append-only enums forever; storing only hashed names forces extra fields later just to print errors (section 8).
4. **Do not stretch one evaluator over every domain.** It is possible to run state machines, inverse kinematics and audio inside a geometry dataflow evaluator by giving nodes hidden state, but each domain then fights the evaluator, and the shared runtime accumulates special cases for all of them. Each domain compiles to its own runtime (section 7), keeping state in instance data (7.3).
5. **Registration is explicit.** Global registries filled by static initialisers or by scanning source files at build time are convenient, but they hide what a program contains and conflict with AGENTS.md's rule against global mutable state. Registries are objects the program fills and passes around (section 5).

------------------------------------------------------------------------

## 13. Open questions

To be resolved when the phase that needs them begins:

1. **Where compilation happens.** At load time, or in the asset compiler producing a binary runtime asset (as models are)? The compiler is the same code either way; the question is which asset the runtime loads.
2. **Representation of transition conditions.** Conditions on state machine transitions test graph parameters (section 3). How a condition is expressed is still open; a small fixed set of comparisons, combined with "all of" or "any of", is the likely starting point, rather than an expression language. Triggers (parameters that are set for one update and then cleared) also need defining.
3. **Arrays in `FieldType`.** What an array field looks like in reflection, serialization and the properties panel, and how a dynamic pin count is derived from it.
4. **Whether `std::any` is the right container for properties** once graphs are large, or whether node properties should be stored per type. Start with `std::any`, as components do, and measure.

------------------------------------------------------------------------

## 14. Guidance for implementation

- Treat this as direction, not permission to build every phase at once. Work phase by phase, with tests.
- Follow AGENTS.md and the existing conventions, particularly those of `Core/Reflection.h`, `Scene/ComponentRegistry.h` and the scene serializer, which this design deliberately mirrors.
- Name things as the engine does: `NodeDescription`, `PinDescription` (not `Descriptor`), no `I` prefix on interfaces.
- Add no dependencies beyond imgui-node-editor (for `PikzelImGui`, in Phase 5) without discussing it first.
- Keep `Pikzel/Graph` free of Scene, EnTT, renderer, ImGui and imgui-node-editor dependencies; it must build and its tests run headlessly.
- Write a `docs/NodeGraph.md` describing the framework as built, and update this brief's status, as phases land.

**The central objective:** the framework owns graph *authoring*, meaning the model, types, validation, serialization and editor. Each domain owns how its graphs *run*.
