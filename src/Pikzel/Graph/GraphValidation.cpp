#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <any>
#include <cstddef>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {


// Checks one graph of the hierarchy at a time, as ForEachGraph visits them. Messages name node
// types and pins as they are saved, which is how they appear in files and in the registry; the
// editor shows diagnostics on the nodes themselves, where labels are visible anyway.
class Validator {
public:
   Validator(const Graph& root, const NodeRegistry& registry, std::vector<Diagnostic>& diagnostics)
   : m_Root(root)
   , m_Registry(registry)
   , m_Diagnostics(diagnostics) {}

   void ValidateGraph(const GraphVisit& visit) {
      m_Visit = &visit;
      const Graph& graph = visit.graph;
      const GraphKindDescription* kind = m_Registry.FindGraphKind(graph.GetKind());
      if (kind == nullptr) {
         Report(NodeId::Invalid, {}, std::format("The graph kind '{}' is not registered", graph.GetKind()));
      }
      if (visit.path.empty()) {
         ValidateGraphInputs(graph, kind);
      }
      for (const Node& node : graph.GetNodes()) {
         ValidateNode(node, kind);
      }
      ValidateInterface(graph);
      for (const Link& link : graph.GetLinks()) {
         ValidateLink(link);
      }
      if (kind != nullptr && !kind->allowsCycles) {
         ValidateNoCycles(graph);
      }
   }

private:
   // Reports a diagnostic about node in the graph being visited, or about the graph itself if
   // node is Invalid.
   void Report(const NodeId node, std::string pin, std::string message, const DiagnosticSeverity severity = DiagnosticSeverity::Error) {
      Diagnostic diagnostic{.severity = severity, .path = {m_Visit->path.begin(), m_Visit->path.end()}, .pin = std::move(pin), .message = std::move(message)};
      if (node != NodeId::Invalid) {
         diagnostic.path.push_back(node);
      }
      m_Diagnostics.push_back(std::move(diagnostic));
   }

   bool IsChildGraph() const {
      return !m_Visit->path.empty();
   }

   void ValidateGraphInputs(const Graph& graph, const GraphKindDescription* kind) {
      for (const GraphInput& input : graph.GetInputs()) {
         if (m_Registry.FindPinType(input.type) == nullptr) {
            Report(NodeId::Invalid, {}, std::format("The graph input '{}' has the type '{}', which is not registered", input.name, input.type));
         } else if (kind != nullptr && !kind->IsInputTypeAllowed(input.type)) {
            Report(NodeId::Invalid, {}, std::format("The graph input '{}' has the type '{}', which {} graphs cannot use", input.name, input.type, kind->label));
         }
      }
   }

   void ValidateNode(const Node& node, const GraphKindDescription* kind) {
      const NodeDescription* description = m_Registry.FindNode(node.type);
      if (description == nullptr) {
         Report(node.id, {}, std::format("The node type '{}' is not registered", node.type));
         return;
      }
      if (node.unknownData) {
         Report(node.id, {}, "The node's saved data could not be read, and is kept unchanged");
         return;
      }
      if (kind != nullptr && !description->IsAllowedIn(kind->name)) {
         Report(node.id, {}, std::format("'{}' nodes are not allowed in graphs of kind '{}'", node.type, kind->name));
      }

      if (node.type == InterfaceInputNodeType || node.type == InterfaceOutputNodeType) {
         ValidateInterfaceNode(node);
      } else if (node.type == GraphInputNodeType) {
         ValidateGraphInputNode(node);
      }
      ValidateChildGraphs(node, *description);
      ValidateInputs(node, *description);
   }

   void ValidateInterfaceNode(const Node& node) {
      if (!IsChildGraph()) {
         Report(node.id, {}, std::format("'{}' nodes belong only in graphs owned by another node", node.type));
         return;
      }
      const ChildGraphSlot* slot = m_Visit->slot;
      if (slot == nullptr) {
         return; // The owner's type or slot is unknown, which is reported on the owner.
      }
      const bool isInput = node.type == InterfaceInputNodeType;
      if (isInput && slot->inputs.empty()) {
         Report(node.id, {}, std::format("The slot '{}' passes no values into its graph, so the graph has no use for a '{}' node", slot->name, node.type));
      } else if (!isInput && slot->outputs.empty()) {
         Report(node.id, {}, std::format("The slot '{}' takes no values back from its graph, so the graph has no use for a '{}' node", slot->name, node.type));
      }
   }

   void ValidateGraphInputNode(const Node& node) {
      const auto* properties = std::any_cast<GraphInputNode>(&node.properties);
      if (properties == nullptr || properties->Input.empty()) {
         Report(node.id, {}, "No graph input is chosen");
      } else if (m_Root.FindInput(properties->Input) == nullptr) {
         Report(node.id, {}, std::format("The graph input '{}' is not declared", properties->Input));
      }
   }

   void ValidateChildGraphs(const Node& node, const NodeDescription& description) {
      for (const ChildGraphSlot& slot : description.childGraphs) {
         const Graph* child = node.FindChild(slot.name);
         if (child == nullptr) {
            Report(node.id, {}, std::format("The child graph '{}' is missing", slot.name));
         } else if (child->GetKind() != slot.kind) {
            Report(node.id, {}, std::format("The child graph '{}' is of kind '{}', but must be of kind '{}'", slot.name, child->GetKind(), slot.kind));
         }
      }
      for (const ChildGraph& child : node.children) {
         if (description.FindChildGraph(child.slot) == nullptr) {
            Report(node.id, {}, std::format("The child graph '{}' is not one that '{}' nodes have", child.slot, node.type));
         }
      }
   }

   // A pin list's rules apply to each element's pin.
   void ValidateInputs(const Node& node, const NodeDescription& description) {
      for (const PinDescription& pin : GetNodePins(description, m_Visit->slot)) {
         if (pin.direction != PinDirection::Input) {
            continue;
         }
         if (!pin.listField) {
            ValidateInput(node, pin, std::string(pin.name));
            continue;
         }
         for (std::size_t i = 0; i < GetListPinCount(description, pin, node.properties); ++i) {
            ValidateInput(node, pin, MakeListPinName(pin.name, i));
         }
      }
   }

   void ValidateInput(const Node& node, const PinDescription& pin, std::string name) {
      const std::size_t linkCount = FindLinksTo(m_Visit->graph, {node.id, name}).size();
      if (pin.isRequired && !pin.field && linkCount == 0) {
         std::string message = std::format("The input '{}' must be linked", name);
         Report(node.id, std::move(name), std::move(message));
      } else if (!pin.allowsManyLinks && linkCount > 1) {
         std::string message = std::format("The input '{}' accepts one link, but has {}", name, linkCount);
         Report(node.id, std::move(name), std::move(message));
      }
   }

   // At most one of each interface node, and an output node whenever the slot takes values back.
   void ValidateInterface(const Graph& graph) {
      if (!IsChildGraph()) {
         return;
      }
      bool hasInput = false;
      bool hasOutput = false;
      for (const Node& node : graph.GetNodes()) {
         const bool isInput = node.type == InterfaceInputNodeType;
         if (!isInput && node.type != InterfaceOutputNodeType) {
            continue;
         }
         bool& hasOne = isInput ? hasInput : hasOutput;
         if (hasOne) {
            Report(node.id, {}, std::format("A graph has at most one '{}' node", node.type));
         }
         hasOne = true;
      }
      // A graph of the wrong kind is reported on its owner, and its interface would only add
      // noise to that.
      const ChildGraphSlot* slot = m_Visit->slot;
      if (slot != nullptr && slot->kind == graph.GetKind() && !slot->outputs.empty() && !hasOutput) {
         Report(NodeId::Invalid, {}, std::format("The child graph '{}' has no '{}' node, so it passes nothing back", slot->name, InterfaceOutputNodeType));
      }
   }

   void ValidateLink(const Link& link) {
      const Graph& graph = m_Visit->graph;
      const Node& from = *graph.FindNode(link.from.node);
      const Node& to = *graph.FindNode(link.to.node);
      // Links to nodes that are unregistered or could not be read cannot be checked, as their
      // pins are unknown; the nodes themselves are reported.
      const NodeDescription* fromDescription = !from.unknownData ? m_Registry.FindNode(from.type) : nullptr;
      const NodeDescription* toDescription = !to.unknownData ? m_Registry.FindNode(to.type) : nullptr;
      const PinDescription* fromPin = fromDescription != nullptr ? FindNodePin(*fromDescription, m_Visit->slot, from.properties, link.from.pin) : nullptr;
      const PinDescription* toPin = toDescription != nullptr ? FindNodePin(*toDescription, m_Visit->slot, to.properties, link.to.pin) : nullptr;

      if (fromDescription != nullptr && fromPin == nullptr) {
         Report(from.id, link.from.pin, std::format("A link starts at the pin '{}', which '{}' nodes do not have", link.from.pin, from.type));
      } else if (fromPin != nullptr && fromPin->direction != PinDirection::Output) {
         Report(from.id, link.from.pin, std::format("A link starts at '{}', which is an input; links run from outputs to inputs", link.from.pin));
         fromPin = nullptr;
      }
      if (toDescription != nullptr && toPin == nullptr) {
         Report(to.id, link.to.pin, std::format("A link ends at the pin '{}', which '{}' nodes do not have", link.to.pin, to.type));
      } else if (toPin != nullptr && toPin->direction != PinDirection::Input) {
         Report(to.id, link.to.pin, std::format("A link ends at '{}', which is an output; links run from outputs to inputs", link.to.pin));
         toPin = nullptr;
      }

      // Pin types must match exactly. A graph input node's type is unknown when its graph input is
      // not declared, which is reported on the graph input node.
      if (fromPin != nullptr && toPin != nullptr) {
         const std::string_view fromType = ResolvePinType(m_Root, from, *fromPin);
         const std::string_view toType = ResolvePinType(m_Root, to, *toPin);
         if (!fromType.empty() && !toType.empty() && fromType != toType) {
            Report(to.id, link.to.pin, std::format("A '{}' output cannot be linked to the '{}' input '{}'", fromType, toType, link.to.pin));
         }
      }
   }

   void ValidateNoCycles(const Graph& graph) {
      const std::vector<NodeId> cycle = FindCycle(graph);
      if (cycle.empty()) {
         return;
      }
      const auto describe = [&](const NodeId id) {
         return std::format("'{}'", GetNodeTitle(m_Registry, *graph.FindNode(id)));
      };
      std::string nodes;
      for (const NodeId id : cycle) {
         nodes += describe(id) + " > ";
      }
      nodes += describe(cycle.front());
      // Reported on each node of the cycle, so that the editor marks all of them.
      for (const NodeId id : cycle) {
         Report(id, {}, std::format("The links form a cycle ({}), which graphs of kind '{}' do not allow", nodes, graph.GetKind()));
      }
   }

   const Graph& m_Root;
   const NodeRegistry& m_Registry;
   std::vector<Diagnostic>& m_Diagnostics;
   const GraphVisit* m_Visit = nullptr;
};

}


namespace {

// Whether following links forward from start reaches target. Breadth-first, with an explicit
// queue, as FindCycle avoids recursion.
bool
IsReachable(const Graph& graph, const NodeId start, const NodeId target) {
   std::vector<NodeId> visited = {start};
   for (std::size_t next = 0; next < visited.size(); ++next) {
      for (const Link& link : graph.GetLinks()) {
         if (link.from.node != visited[next] || std::ranges::contains(visited, link.to.node)) {
            continue;
         }
         if (link.to.node == target) {
            return true;
         }
         visited.push_back(link.to.node);
      }
   }
   return false;
}

}


std::optional<std::string>
CheckNewLink(const Graph& root, const Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry, const PinRef& from, const PinRef& to) {
   if (from.node == to.node) {
      return "A node cannot be linked to itself";
   }
   const Node* fromNode = graph.FindNode(from.node);
   const Node* toNode = graph.FindNode(to.node);
   if (fromNode == nullptr || toNode == nullptr) {
      return "The node is not in the graph";
   }
   const NodeDescription* fromDescription = !fromNode->unknownData ? registry.FindNode(fromNode->type) : nullptr;
   const NodeDescription* toDescription = !toNode->unknownData ? registry.FindNode(toNode->type) : nullptr;
   if (fromDescription == nullptr || toDescription == nullptr) {
      return "Nodes that are not registered, or could not be read, cannot be linked";
   }
   const PinDescription* fromPin = FindNodePin(*fromDescription, slot, fromNode->properties, from.pin);
   const PinDescription* toPin = FindNodePin(*toDescription, slot, toNode->properties, to.pin);
   if (fromPin == nullptr || toPin == nullptr) {
      return "The pin does not exist";
   }
   if (fromPin->direction != PinDirection::Output || toPin->direction != PinDirection::Input) {
      return "Links run from an output to an input";
   }
   if (graph.FindLink(from, to) != nullptr) {
      return "These pins are already linked";
   }

   const std::string_view fromType = ResolvePinType(root, *fromNode, *fromPin);
   const std::string_view toType = ResolvePinType(root, *toNode, *toPin);
   if (fromType.empty() || toType.empty()) {
      return "Choose the graph input node's input first";
   }
   if (fromType != toType) {
      return std::format("A '{}' output cannot be linked to a '{}' input", fromType, toType);
   }

   // The link closes a cycle if the node it starts from can already be reached from the node it
   // ends at.
   const GraphKindDescription* kind = registry.FindGraphKind(graph.GetKind());
   if (kind != nullptr && !kind->allowsCycles && IsReachable(graph, to.node, from.node)) {
      return std::format("The link would make a cycle, which '{}' graphs do not allow", graph.GetKind());
   }
   return std::nullopt;
}


std::vector<Diagnostic>
ValidateGraph(const Graph& graph, const NodeRegistry& registry) {
   std::vector<Diagnostic> diagnostics;
   Validator validator(graph, registry, diagnostics);
   ForEachGraph(graph, registry, [&validator](const GraphVisit& visit) {
      validator.ValidateGraph(visit);
   });
   return diagnostics;
}

}
