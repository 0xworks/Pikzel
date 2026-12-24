#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Core/Assert.h"

#include <algorithm>
#include <utility>

namespace Pikzel {

Graph::Graph(std::string kind)
: m_Kind(std::move(kind)) {}


const std::string&
Graph::GetKind() const {
   return m_Kind;
}


NodeId
Graph::AddNode(std::string type, std::any properties) {
   const NodeId id = static_cast<NodeId>(m_NextNodeId++);
   m_Nodes.push_back(Node{.id = id, .type = std::move(type), .properties = std::move(properties)});
   return id;
}


bool
Graph::InsertNode(Node node) {
   if (node.id == NodeId::Invalid || FindNode(node.id) != nullptr) {
      return false;
   }
   m_NextNodeId = std::max(m_NextNodeId, static_cast<uint32_t>(node.id) + 1);
   m_Nodes.push_back(std::move(node));
   return true;
}


void
Graph::RemoveNode(const NodeId id) {
   std::erase_if(m_Nodes, [id](const Node& node) {
      return node.id == id;
   });
   std::erase_if(m_Links, [id](const Link& link) {
      return link.from.node == id || link.to.node == id;
   });
   m_Layout.positions.erase(id);
}


const Node*
Graph::FindNode(const NodeId id) const {
   const auto node = std::ranges::find(m_Nodes, id, &Node::id);
   return node != m_Nodes.end() ? &*node : nullptr;
}


Node*
Graph::FindNode(const NodeId id) {
   return const_cast<Node*>(std::as_const(*this).FindNode(id));
}


std::span<const Node>
Graph::GetNodes() const {
   return m_Nodes;
}


bool
Graph::AddLink(Link link) {
   if (FindNode(link.from.node) == nullptr || FindNode(link.to.node) == nullptr) {
      return false;
   }
   if (link.from.pin.empty() || link.to.pin.empty() || FindLink(link.from, link.to) != nullptr) {
      return false;
   }
   m_Links.push_back(std::move(link));
   return true;
}


bool
Graph::RemoveLink(const PinRef& from, const PinRef& to) {
   return std::erase_if(m_Links, [&](const Link& link) {
             return link.from == from && link.to == to;
          }) > 0;
}


void
Graph::RemoveLinksTo(const PinRef& to) {
   std::erase_if(m_Links, [&](const Link& link) {
      return link.to == to;
   });
}


const Link*
Graph::FindLink(const PinRef& from, const PinRef& to) const {
   const auto link = std::ranges::find_if(m_Links, [&](const Link& candidate) {
      return candidate.from == from && candidate.to == to;
   });
   return link != m_Links.end() ? &*link : nullptr;
}


Link*
Graph::FindLink(const PinRef& from, const PinRef& to) {
   return const_cast<Link*>(std::as_const(*this).FindLink(from, to));
}


std::span<const Link>
Graph::GetLinks() const {
   return m_Links;
}


bool
Graph::AddInput(GraphInput input) {
   PKZL_CORE_ASSERT(!input.name.empty(), "A graph input needs a name");
   if (FindInput(input.name) != nullptr) {
      return false;
   }
   m_Inputs.push_back(std::move(input));
   return true;
}


bool
Graph::RemoveInput(const std::string_view name) {
   return std::erase_if(m_Inputs, [name](const GraphInput& input) {
             return input.name == name;
          }) > 0;
}


const GraphInput*
Graph::FindInput(const std::string_view name) const {
   const auto input = std::ranges::find(m_Inputs, name, &GraphInput::name);
   return input != m_Inputs.end() ? &*input : nullptr;
}


GraphInput*
Graph::FindInput(const std::string_view name) {
   return const_cast<GraphInput*>(std::as_const(*this).FindInput(name));
}


std::span<const GraphInput>
Graph::GetInputs() const {
   return m_Inputs;
}


const GraphLayout&
Graph::GetLayout() const {
   return m_Layout;
}


GraphLayout&
Graph::GetLayout() {
   return m_Layout;
}


const std::any&
Graph::GetProperties() const {
   return m_Properties;
}


std::any&
Graph::GetProperties() {
   return m_Properties;
}


const Graph*
Node::FindChild(const std::string_view slot) const {
   const auto child = std::ranges::find(children, slot, &ChildGraph::slot);
   return child != children.end() ? &child->graph : nullptr;
}


Graph*
Node::FindChild(const std::string_view slot) {
   return const_cast<Graph*>(std::as_const(*this).FindChild(slot));
}

}
