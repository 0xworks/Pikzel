#include "PikzelContent/GraphContent.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/Graph.h"
#include "Pikzel/Graph/NodeRegistry.h"

#include <algorithm>
#include <any>
#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace Pikzel {

namespace {

// Something in a graph that has fields: the object, and descriptions of them.
struct FieldOwner {
   std::span<const FieldDescription> fields;
   void* object = nullptr;
};


Json
WriteFields(const std::span<const FieldDescription> fields, const void* object, const void* defaults, const std::filesystem::path& baseDirectory) {
   Json json = Json::object();
   if (object == nullptr) {
      return json;
   }
   for (const FieldDescription& field : fields) {
      if (!field.settings.isSaved || IsFieldValueAbsent(field, object)) {
         continue;
      }
      Json value = WriteField(field, object, baseDirectory);
      if (defaults == nullptr || IsFieldValueAbsent(field, defaults) || value != WriteField(field, defaults, baseDirectory)) {
         json[field.name] = std::move(value);
      }
   }
   return json;
}


// The node's title, for a person to read and to name it by.
std::string
GetTitle(const Graph& graph, const NodeRegistry& nodes, const NodeId id) {
   const Node* const node = graph.FindNode(id);
   return node != nullptr ? GetNodeTitle(nodes, *node) : std::string("?");
}


void
OutlineNested(const Graph& graph, const NodeRegistry& nodes, const std::filesystem::path& baseDirectory, const std::size_t depth, std::string& outline) {
   const std::string indent(depth * 3, ' ');
   for (const Node& node : graph.GetNodes()) {
      outline += std::format("{}[{}] {}  {}", indent, node.id, GetNodeTitle(nodes, node), node.type);
      if (const NodeDescription* const description = nodes.FindNode(node.type)) {
         const std::any defaults = description->create();
         const Json fields = WriteFields(description->fields, description->GetProperties(node.properties), description->GetProperties(defaults), baseDirectory);
         if (!fields.empty()) {
            outline += "  " + fields.dump();
         }
      }
      outline += '\n';
      for (const ChildGraph& child : node.children) {
         OutlineNested(child.graph, nodes, baseDirectory, depth + 1, outline);
      }
   }
   const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind());
   for (const Link& link : graph.GetLinks()) {
      outline += std::format("{}{}[{}].{} -> {}[{}].{}", indent, GetTitle(graph, nodes, link.from.node), link.from.node, link.from.pin, GetTitle(graph, nodes, link.to.node), link.to.node, link.to.pin);
      if (kind != nullptr && kind->createLinkProperties != nullptr) {
         const std::any defaults = kind->createLinkProperties();
         const Json fields = WriteFields(kind->linkFields, kind->GetLinkProperties(link.properties), kind->GetLinkProperties(defaults), baseDirectory);
         if (!fields.empty()) {
            outline += "  " + fields.dump();
         }
      }
      outline += '\n';
   }
}


Node&
FindNodeByName(Graph& graph, const NodeRegistry& nodes, const std::string_view name) {
   uint32_t id = 0;
   const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), id);
   if (error == std::errc() && end == name.data() + name.size()) {
      if (Node* const node = graph.FindNode(static_cast<NodeId>(id))) {
         return *node;
      }
   }
   std::vector<NodeId> named;
   std::string all;
   for (const Node& node : graph.GetNodes()) {
      const std::string title = GetNodeTitle(nodes, node);
      if (title == name) {
         named.push_back(node.id);
      }
      all += std::format("{}{} [{}]", all.empty() ? "" : ", ", title, node.id);
   }
   if (named.empty()) {
      throw std::runtime_error(std::format("there is no node '{}', only: {}", name, all));
   }
   if (named.size() > 1) {
      std::string ids;
      for (const NodeId node : named) {
         ids += std::format("{}{}", ids.empty() ? "" : ", ", node);
      }
      throw std::runtime_error(std::format("{} nodes are named '{}'. Say which by its id: {}", named.size(), name, ids));
   }
   return *graph.FindNode(named.front());
}


FieldOwner
FindLinkOwner(Graph& graph, const NodeRegistry& nodes, const std::string_view from, const std::string_view to) {
   const NodeId fromNode = FindNodeByName(graph, nodes, from).id;
   const NodeId toNode = FindNodeByName(graph, nodes, to).id;
   const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind());
   if (kind == nullptr || kind->linkFields.empty()) {
      throw std::runtime_error("links in this graph have no fields");
   }
   std::vector<const Link*> links;
   for (const Link& link : graph.GetLinks()) {
      if (link.from.node == fromNode && link.to.node == toNode) {
         links.push_back(&link);
      }
   }
   if (links.size() != 1) {
      throw std::runtime_error(std::format("there are {} links from '{}' to '{}', where one is wanted", links.size(), from, to));
   }
   Link& link = *graph.FindLink(links.front()->from, links.front()->to);
   return {.fields = kind->linkFields, .object = kind->GetLinkProperties(link.properties)};
}


// The node or link at a path of node names.
FieldOwner
FindOwner(Graph& root, const NodeRegistry& nodes, std::string_view path) {
   Graph* graph = &root;
   std::vector<Graph*> children;
   while (true) {
      const std::size_t slash = path.find('/');
      const std::string_view name = path.substr(0, slash);
      if (slash == std::string_view::npos) {
         if (const std::size_t arrow = name.find("->"); arrow != std::string_view::npos) {
            return FindLinkOwner(*graph, nodes, name.substr(0, arrow), name.substr(arrow + 2));
         }
         Node& node = FindNodeByName(*graph, nodes, name);
         const NodeDescription* const description = nodes.FindNode(node.type);
         if (description == nullptr || node.unknownData) {
            throw std::runtime_error(std::format("'{}' is of type '{}', which this version of the engine does not know", name, node.type));
         }
         return {.fields = description->fields, .object = description->GetProperties(node.properties)};
      }
      Node& node = FindNodeByName(*graph, nodes, name);
      // No node type has more than one child graph yet. If one comes to, the path will have to say
      // which.
      if (node.children.size() != 1) {
         throw std::runtime_error(std::format("'{}' holds no graph", name));
      }
      graph = &node.children.front().graph;
      path = path.substr(slash + 1);
   }
}


// Calls use with the owner the target names, whose object is only good for the call, as the
// description of a graph input's default is made on the spot.
template<typename Use>
void
WithOwner(Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, Use&& use) {
   if (target.owner == "inputs") {
      GraphInput* const input = graph.FindInput(target.GetFirst());
      if (input == nullptr) {
         throw std::runtime_error(std::format("the graph has no input '{}'", target.GetFirst()));
      }
      std::optional<FieldDescription> field = MakeGraphInputField(nodes, *input);
      if (!field) {
         throw std::runtime_error(std::format("the input '{}' is a {}, which has no default value", input->name, input->type));
      }
      field->name = input->name;
      use(FieldOwner{.fields = std::span(&*field, 1), .object = &input->defaultValue});
   } else if (target.owner == "graph") {
      const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind());
      if (kind == nullptr || kind->createGraphProperties == nullptr) {
         throw std::runtime_error("the graph has no properties");
      }
      if (!graph.GetProperties().has_value()) {
         graph.GetProperties() = kind->createGraphProperties();
      }
      use(FieldOwner{.fields = kind->graphFields, .object = kind->GetGraphProperties(graph.GetProperties())});
   } else {
      use(FindOwner(graph, nodes, target.owner));
   }
}


const FieldDescription&
FindOwnerField(const FieldOwner& owner, const std::string_view name) {
   const auto found = std::ranges::find(owner.fields, name, &FieldDescription::name);
   if (found == owner.fields.end()) {
      throw std::runtime_error(std::format("there is no field '{}', only: {}", name, ListFieldNames({owner.fields.begin(), owner.fields.end()})));
   }
   return *found;
}

}


std::string
OutlineGraph(const Graph& graph, const NodeRegistry& nodes, const std::filesystem::path& baseDirectory) {
   std::string outline;
   if (const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind()); kind != nullptr && !kind->graphFields.empty()) {
      outline += std::format("graph  {}\n", WriteFields(kind->graphFields, kind->GetGraphProperties(graph.GetProperties()), nullptr, baseDirectory).dump());
   }
   if (!graph.GetInputs().empty()) {
      outline += "inputs\n";
   }
   for (const GraphInput& input : graph.GetInputs()) {
      outline += std::format("   {}  {}", input.name, input.type);
      if (const std::optional<FieldDescription> field = MakeGraphInputField(nodes, input)) {
         outline += "  " + WriteField(*field, &input.defaultValue, baseDirectory).dump();
      }
      outline += '\n';
   }
   outline += "nodes\n";
   OutlineNested(graph, nodes, baseDirectory, 1, outline);
   return outline;
}


std::string
QueryGraph(const Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, const std::filesystem::path& baseDirectory) {
   if (target.owner == "inputs" && target.member.empty()) {
      throw std::runtime_error("say which input, as in inputs:Speed. Without a target, query lists them all");
   }
   // Finding an owner to read and one to change is the same but for const, so this works on a copy.
   Graph copy = graph;
   Json line = Json::object();
   WithOwner(copy, nodes, target, [&](const FieldOwner& owner) {
      if (target.member.empty()) {
         line[target.owner] = WriteFields(owner.fields, owner.object, nullptr, baseDirectory);
         return;
      }
      const std::optional<Json> value = ReadFieldAt(FindOwnerField(owner, target.GetFirst()), owner.object, target.GetRest(), target.GetFirst(), baseDirectory);
      if (!value) {
         throw std::runtime_error(std::format("'{}' has no value", target.text));
      }
      line[target.text] = *value;
   });
   return line.dump() + "\n";
}


void
SetGraphField(Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, const std::string_view text, const ValueContext& context) {
   if (target.member.empty()) {
      throw std::runtime_error(std::format("'{}' does not say which field to set, as Locomotion/Walk:speed does", target.text));
   }
   WithOwner(graph, nodes, target, [&](const FieldOwner& owner) {
      SetFieldAt(FindOwnerField(owner, target.GetFirst()), owner.object, target.GetRest(), text, target.GetFirst(), context);
   });
}

}
