#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <any>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <utility>

namespace Pikzel {

namespace {

// The graph's links as adjacency lists over node indices (positions in GetNodes()), which the
// algorithms below walk without looking ids up again.
struct Adjacency {
   std::unordered_map<NodeId, std::size_t> indices;
   // For each node, the nodes its outputs are linked to, once per link.
   std::vector<std::vector<std::size_t>> successors;
};


Adjacency
BuildAdjacency(const Graph& graph) {
   const std::span<const Node> nodes = graph.GetNodes();
   Adjacency adjacency;
   adjacency.successors.resize(nodes.size());
   for (std::size_t i = 0; i < nodes.size(); ++i) {
      adjacency.indices.emplace(nodes[i].id, i);
   }
   for (const Link& link : graph.GetLinks()) {
      // Graph::AddLink only links nodes in the graph, and RemoveNode removes their links, so
      // both ends are always found.
      adjacency.successors[adjacency.indices.at(link.from.node)].push_back(adjacency.indices.at(link.to.node));
   }
   return adjacency;
}


void
VisitGraph(const Graph& graph, const NodeRegistry& registry, std::vector<NodeId>& path, const ChildGraphSlot* slot, const std::function<void(const GraphVisit&)>& visit) {
   visit(GraphVisit{.graph = graph, .path = path, .slot = slot});
   for (const Node& node : graph.GetNodes()) {
      const NodeDescription* description = registry.FindNode(node.type);
      path.push_back(node.id);
      for (const ChildGraph& child : node.children) {
         const ChildGraphSlot* childSlot = description != nullptr ? description->FindChildGraph(child.slot) : nullptr;
         VisitGraph(child.graph, registry, path, childSlot, visit);
      }
      path.pop_back();
   }
}


// Renames the graph input in the fields of object, which is null for properties that do not hold
// the struct described, such as those of a node this program could not read.
std::size_t
RenameInputFields(const std::span<const FieldDescription> fields, void* object, const std::string_view from, const std::string& to) {
   if (object == nullptr) {
      return 0;
   }
   std::size_t count = 0;
   for (const FieldDescription& field : fields) {
      if (field.type == FieldType::String && field.settings.hint == FieldHint::GraphInput) {
         if (std::string& name = field.Get<std::string>(object); name == from) {
            name = to;
            ++count;
         }
      } else if (field.type == FieldType::List) {
         for (std::size_t i = 0; i < field.GetListSize(object); ++i) {
            count += RenameInputFields(field.elementFields, field.GetListElement(object, i), from, to);
         }
      }
   }
   return count;
}

}


// Kahn's algorithm: repeatedly take a node with no links into it from nodes not yet taken. Each
// node's in-degree counts its incoming links still to be satisfied; taking a node satisfies the
// links out of it. If nodes remain that are never ready, they lie on (or after) a cycle.
std::optional<std::vector<NodeId>>
SortTopologically(const Graph& graph) {
   const std::span<const Node> nodes = graph.GetNodes();
   const Adjacency adjacency = BuildAdjacency(graph);

   std::vector<uint32_t> inDegree(nodes.size(), 0);
   for (const std::vector<std::size_t>& successors : adjacency.successors) {
      for (const std::size_t successor : successors) {
         ++inDegree[successor];
      }
   }

   // Ready nodes are taken in the order they became ready, and the first are taken in the
   // graph's own order, so the result depends only on the graph.
   std::deque<std::size_t> ready;
   for (std::size_t i = 0; i < nodes.size(); ++i) {
      if (inDegree[i] == 0) {
         ready.push_back(i);
      }
   }

   std::vector<NodeId> order;
   order.reserve(nodes.size());
   while (!ready.empty()) {
      const std::size_t index = ready.front();
      ready.pop_front();
      order.push_back(nodes[index].id);
      for (const std::size_t successor : adjacency.successors[index]) {
         if (--inDegree[successor] == 0) {
            ready.push_back(successor);
         }
      }
   }

   if (order.size() != nodes.size()) {
      return std::nullopt;
   }
   return order;
}


// A depth-first search that marks each node as unvisited, on the current path, or finished. A
// link to a node on the current path closes a cycle: the cycle is the part of the path from that
// node on. The path is kept on an explicit stack, rather than the call stack, so that a long
// chain of nodes cannot overflow it.
std::vector<NodeId>
FindCycle(const Graph& graph) {
   enum class State : uint8_t {
      Unvisited,
      OnPath,
      Finished,
   };

   const std::span<const Node> nodes = graph.GetNodes();
   const Adjacency adjacency = BuildAdjacency(graph);
   std::vector<State> states(nodes.size(), State::Unvisited);

   // Each entry is a node on the current path, and how many of its successors have been tried.
   std::vector<std::pair<std::size_t, std::size_t>> path;
   for (std::size_t start = 0; start < nodes.size(); ++start) {
      if (states[start] != State::Unvisited) {
         continue;
      }
      path.emplace_back(start, 0);
      states[start] = State::OnPath;
      while (!path.empty()) {
         auto& [index, next] = path.back();
         const std::vector<std::size_t>& successors = adjacency.successors[index];
         if (next == successors.size()) {
            states[index] = State::Finished;
            path.pop_back();
            continue;
         }
         const std::size_t successor = successors[next++];
         if (states[successor] == State::OnPath) {
            std::vector<NodeId> cycle;
            bool isInCycle = false;
            for (const auto& [pathIndex, unused] : path) {
               isInCycle |= pathIndex == successor;
               if (isInCycle) {
                  cycle.push_back(nodes[pathIndex].id);
               }
            }
            return cycle;
         }
         if (states[successor] == State::Unvisited) {
            states[successor] = State::OnPath;
            path.emplace_back(successor, 0);
         }
      }
   }
   return {};
}


std::vector<const Link*>
FindLinksTo(const Graph& graph, const PinRef& to) {
   std::vector<const Link*> links;
   for (const Link& link : graph.GetLinks()) {
      if (link.to == to) {
         links.push_back(&link);
      }
   }
   return links;
}


PinSource
ResolveInput(const Graph& graph, const NodeId node, const NodeDescription& description, const PinDescription& pin) {
   PinSource source;
   for (const Link& link : graph.GetLinks()) {
      if (link.to.node == node && link.to.pin == pin.name) {
         source.link = &link;
         break;
      }
   }
   if (pin.field) {
      source.field = &description.fields[*pin.field];
   }
   return source;
}


std::string_view
ResolvePinType(const Graph& root, const Node& node, const PinDescription& pin) {
   if (node.type != GraphInputNodeType || pin.name != GraphInputNodePin) {
      return pin.type;
   }
   const auto* properties = std::any_cast<GraphInputNode>(&node.properties);
   if (properties == nullptr) {
      return {};
   }
   const GraphInput* input = root.FindInput(properties->Input);
   return input != nullptr ? std::string_view(input->type) : std::string_view();
}


void
ForEachGraph(const Graph& root, const NodeRegistry& registry, const std::function<void(const GraphVisit&)>& visit) {
   std::vector<NodeId> path;
   VisitGraph(root, registry, path, nullptr, visit);
}


std::size_t
RenameInputReferences(Graph& root, const NodeRegistry& registry, const std::string_view from, const std::string& to) {
   std::size_t count = 0;
   const GraphKindDescription* kind = registry.FindGraphKind(root.GetKind());
   if (kind != nullptr) {
      count += RenameInputFields(kind->graphFields, kind->GetGraphProperties(root.GetProperties()), from, to);
      // The graph gives out its links and nodes as const, and one at a time to change.
      for (const Link& constLink : root.GetLinks()) {
         Link& link = *root.FindLink(constLink.from, constLink.to);
         count += RenameInputFields(kind->linkFields, kind->GetLinkProperties(link.properties), from, to);
      }
   }
   for (const Node& constNode : root.GetNodes()) {
      Node& node = *root.FindNode(constNode.id);
      if (const NodeDescription* description = registry.FindNode(node.type)) {
         count += RenameInputFields(description->fields, description->GetProperties(node.properties), from, to);
      }
      for (ChildGraph& child : node.children) {
         count += RenameInputReferences(child.graph, registry, from, to);
      }
   }
   return count;
}

}
