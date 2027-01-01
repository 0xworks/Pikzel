#pragma once

#include "Pikzel/Graph/Graph.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Questions about a graph that validation and every domain's compiler ask: in what order can its
// nodes run, where does an input get its value, what type is a pin, and what graphs are nested
// in it.
//
// These are plain functions rather than a compiler framework. Each domain compiles graphs into
// its own runtime form (see docs/NodeGraph.md), and builds that on these.
namespace Pikzel {

class NodeRegistry;
struct ChildGraphSlot;
struct FieldDescription;
struct NodeDescription;
struct PinDescription;

// The graph's nodes in an order in which every node comes after the nodes linked into it, so
// that running them in that order computes each node's inputs before the node. Nodes that do
// not depend on each other keep the order they have in the graph, so the result is the same
// every time. Returns nothing if the links form a cycle, since then there is no such order (see
// FindCycle).
std::optional<std::vector<NodeId>> SortTopologically(const Graph& graph);

// The nodes of one cycle of links, in link order (each node links to the next, and the last to
// the first), or nothing if there is none. A node linked to itself is a cycle of one.
std::vector<NodeId> FindCycle(const Graph& graph);

// Every link into the input pin, in the order they were added.
std::vector<const Link*> FindLinksTo(const Graph& graph, const PinRef& to);

// Where an input gets its value: from upstream through a link, from the field it is bound to, or
// nowhere (an unbound input that is not linked).
struct PinSource {
   const Link* link = nullptr;
   const FieldDescription* field = nullptr;

   bool IsLinked() const {
      return link != nullptr;
   }

   bool IsInline() const {
      return link == nullptr && field != nullptr;
   }
};

// Where the input pin of the given node gets its value. A link takes precedence over a bound
// field. For an input that allows many links, the first is returned; use FindLinksTo for all.
PinSource ResolveInput(const Graph& graph, NodeId node, const NodeDescription& description, const PinDescription& pin);

// The type of a pin of node. That is the pin's own type, except for the output of a
// "graph.input" node, whose type is that of the graph input it reads, declared on root (the
// root graph). Empty if the graph input is not declared.
std::string_view ResolvePinType(const Graph& root, const Node& node, const PinDescription& pin);

// A graph reached by ForEachGraph.
struct GraphVisit {
   const Graph& graph;
   // The ids of the nodes that own the graph, from the root graph down: empty for the root.
   std::span<const NodeId> path;
   // The slot of the owning node's type that the graph fills, or null: for the root, and for
   // graphs owned by nodes whose type, or slot, is not registered.
   const ChildGraphSlot* slot = nullptr;
};

// Calls visit for root, then for every graph nested in it, depth first, parents before children
// and children in the order of their owners' nodes and slots.
void ForEachGraph(const Graph& root, const NodeRegistry& registry, const std::function<void(const GraphVisit&)>& visit);

// Has whatever names the graph input "from", in root and the graphs nested in it, name "to"
// instead, for when that input is renamed: every described field with the hint
// FieldHint::GraphInput, whether a node's, a link's or the graph's own, and however deep in lists.
// The graph input itself is the caller's to rename. Returns how many named it, so with from and to
// the same it only counts them.
std::size_t RenameInputReferences(Graph& root, const NodeRegistry& registry, std::string_view from, const std::string& to);

}
