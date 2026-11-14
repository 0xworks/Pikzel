#pragma once

#include <any>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// The authored form of a node graph: nodes, the links between their pins, the graphs nested
// inside nodes, the graph inputs a graph reads, and the editor's layout.
//
// A Graph is a value type: plain data that can be copied and saved. Copying a whole graph is
// how the graph editor records undo steps, and the model is easy to inspect in a debugger and
// to build in tests. Methods change the data directly; there is no observer or command layer.
//
// The model knows nothing about what nodes mean. A node is a type name and a properties struct
// (held in a std::any); what types exist, what pins they have and how they run is the business
// of the NodeRegistry (NodeRegistry.h) and of each domain's compiler. Graph methods only keep
// the data structurally sound (links join nodes that exist, ids are unique); checking that a
// graph makes sense, such as that linked pins have the same type, is validation's job.
//
// See docs/NodeGraph.md.
namespace Pikzel {

// Identifies a node within the graph that holds it. Ids are unique within one Graph and never
// reused while it exists: they come from a per-graph counter. A nested graph has ids of its
// own. They are saved in files, and a counter keeps those deterministic and easy to diff.
enum class NodeId : uint32_t {
   Invalid = 0,
};

// One end of a link. The pin is named as in its node's description, never by its label or its
// position, so that pins can be relabelled or reordered without breaking saved graphs.
struct PinRef {
   NodeId node = NodeId::Invalid;
   std::string pin;

   bool operator==(const PinRef&) const = default;
};

struct Link {
   PinRef from; // an output pin
   PinRef to;   // an input pin
   // Data carried by the link, if the graph's kind declares a link properties struct, such as
   // a state machine transition's duration (see GraphKindDescription). Empty otherwise.
   std::any properties;
};

// Nodes own graphs (ChildGraph, below) and graphs own nodes, so one of them is declared first.
// std::vector may hold a type that is not yet complete, which lets Graph hold its nodes by value.
struct Node;

// A value the graph reads but does not compute, supplied by whoever runs it: gameplay code for
// an animation graph (speed, a jump trigger), the asset compiler for a procedural one (a seed),
// an agent's blackboard for a behaviour tree. Graph inputs are declared on the root graph, and
// read anywhere in it, including nested graphs, by "graph.input" nodes.
struct GraphInput {
   std::string name;
   // A registered pin type, such as "Float".
   std::string type;
   // The value used until whoever runs the graph sets one: a value of the C++ type of the pin
   // type's FieldType, such as a float for "Float". Empty for pin types without a FieldType,
   // which have no value that can be written down.
   std::any defaultValue;
   // Hints for editing the default value, as in FieldSettings. They are owned here, rather than
   // views as in FieldSettings, because they come from the graph file rather than from code.
   float min = 0.0f;
   float max = 0.0f;
   std::string unit;
};

// Where the editor drew the graph's nodes: the top left corner of each, in logical pixels (so
// independent of the display's scale). Saved with the source graph so that it opens as it was
// left; compilers never read it.
struct GraphLayout {
   std::unordered_map<NodeId, std::array<float, 2>> positions;
};

class Graph {
public:
   // kind is a registered graph kind, such as "animation": it decides which node types the
   // graph may hold, whether its links carry properties, and whether it may have cycles.
   explicit Graph(std::string kind);

   const std::string& GetKind() const;

   // Adds a node of the given registered type, with properties holding an instance of the
   // type's properties struct, and returns its new id. Nodes with child graph slots also need
   // their child graphs: CreateNode (NodeRegistry.h) makes the node with everything it needs.
   NodeId AddNode(std::string type, std::any properties);
   // Adds a whole node, keeping its id, for code that restores nodes: loading a file, or putting
   // back a node that was removed. Returns false, adding nothing, if the id is Invalid or already
   // used. Ids added later continue after the highest id in the graph.
   bool InsertNode(Node node);
   // Removes the node, its layout position, and every link to or from it.
   void RemoveNode(NodeId id);

   const Node* FindNode(NodeId id) const;
   Node* FindNode(NodeId id);
   // In the order they were added.
   std::span<const Node> GetNodes() const;

   // Adds the link, unless either node is not in this graph, either pin name is empty, or the
   // same two pins are already linked; returns whether it was added. Whether the pins exist and
   // their types match is not checked here: a graph being edited, or loaded from a file written
   // with different node types, may be invalid for a while, and validation reports it.
   bool AddLink(Link link);
   // Removes the link between the two pins, if there is one; returns whether there was.
   bool RemoveLink(const PinRef& from, const PinRef& to);
   // Removes every link into the input pin.
   void RemoveLinksTo(const PinRef& to);

   const Link* FindLink(const PinRef& from, const PinRef& to) const;
   Link* FindLink(const PinRef& from, const PinRef& to);
   // In the order they were added.
   std::span<const Link> GetLinks() const;

   // Adds the graph input, unless one with the same name exists; returns whether it was added.
   // Graph inputs belong on the root graph, where every nested graph can read them.
   bool AddInput(GraphInput input);
   bool RemoveInput(std::string_view name);

   const GraphInput* FindInput(std::string_view name) const;
   GraphInput* FindInput(std::string_view name);
   std::span<const GraphInput> GetInputs() const;

   const GraphLayout& GetLayout() const;
   GraphLayout& GetLayout();

   // The root graph's properties, if its kind declares a struct of them, such as the skeleton an
   // animation graph is authored against (see GraphKindDescription). Empty until something sets
   // them: a graph made in code, or loaded from a file that has none, is taken to have its
   // kind's defaults. Child graphs have none.
   const std::any& GetProperties() const;
   std::any& GetProperties();

private:
   std::string m_Kind;
   std::any m_Properties;
   std::vector<GraphInput> m_Inputs;
   std::vector<Node> m_Nodes;
   std::vector<Link> m_Links;
   GraphLayout m_Layout;
   // The id the next node added gets.
   uint32_t m_NextNodeId = 1;
};

// A graph owned by a node, in one of the child graph slots its type declares: a state machine
// node owns a graph of states, and each state owns a blend graph (see ChildGraphSlot).
struct ChildGraph {
   // The slot's name in the node's description.
   std::string slot;
   Graph graph;
};

struct Node {
   NodeId id = NodeId::Invalid;
   // A registered node type, such as "anim.blend2".
   std::string type;
   // An instance of the node type's properties struct (see NodeDescription).
   std::any properties;
   // One for each child graph slot of the node's type, in the order of the slots.
   std::vector<ChildGraph> children;
   // Set when the node's type was not registered when the graph was loaded: the node's saved
   // data, kept so that saving the graph again does not lose it.
   std::optional<std::string> unknownData;

   const Graph* FindChild(std::string_view slot) const;
   Graph* FindChild(std::string_view slot);
};

}

// Formats a NodeId as its number, for messages: std::format("node {}", id).
template<>
struct std::formatter<Pikzel::NodeId> : std::formatter<uint32_t> {
   auto format(const Pikzel::NodeId id, std::format_context& context) const {
      return std::formatter<uint32_t>::format(static_cast<uint32_t>(id), context);
   }
};
