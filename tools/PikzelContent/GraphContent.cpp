#include "PikzelContent/GraphContent.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "PikzelContent/GraphPlacement.h"

#include <algorithm>
#include <any>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Something in a graph that has fields: the object, and descriptions of them.
struct FieldOwner {
   std::span<const FieldDescription> fields;
   void* object = nullptr;
   // An object with its default values, and what is in it, as descriptions have them.
   std::any defaults;
   void* (*access)(std::any& properties) = nullptr;
};


// A graph that a path leads to.
struct GraphPlace {
   Graph* graph = nullptr;
   // The slot it fills, or null for the root graph.
   const ChildGraphSlot* slot = nullptr;
   // The nodes it is nested in, from the root graph down.
   std::vector<NodeId> path;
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


// The nodes of the graph that name could mean: the one with that id, or that was given that name (see
// GraphNodeNames), or else all with that title.
std::vector<NodeId>
FindNamed(const GraphPlace& place, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string_view name) {
   uint32_t id = 0;
   const auto [end, error] = std::from_chars(name.data(), name.data() + name.size(), id);
   if (error == std::errc() && end == name.data() + name.size() && place.graph->FindNode(static_cast<NodeId>(id)) != nullptr) {
      return {static_cast<NodeId>(id)};
   }
   if (const auto given = names.find({place.path, std::string(name)}); given != names.end()) {
      return {given->second};
   }
   std::vector<NodeId> named;
   for (const Node& node : place.graph->GetNodes()) {
      if (GetNodeTitle(nodes, node) == name) {
         named.push_back(node.id);
      }
   }
   return named;
}


Node&
FindNodeByName(const GraphPlace& place, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string_view name) {
   const std::vector<NodeId> named = FindNamed(place, nodes, names, name);
   if (named.empty()) {
      std::string all;
      for (const Node& node : place.graph->GetNodes()) {
         all += std::format("{}{} [{}]", all.empty() ? "" : ", ", GetNodeTitle(nodes, node), node.id);
      }
      throw std::runtime_error(std::format("there is no node '{}', only: {}", name, all.empty() ? "none" : all));
   }
   if (named.size() > 1) {
      std::string ids;
      for (const NodeId node : named) {
         ids += std::format("{}{}", ids.empty() ? "" : ", ", node);
      }
      throw std::runtime_error(std::format("{} nodes are named '{}'. Say which by its id: {}", named.size(), name, ids));
   }
   return *place.graph->FindNode(named.front());
}


// The graph that holds what path names, and the name of that in it: the last part of the path.
std::pair<GraphPlace, std::string_view>
FindPlace(Graph& root, const NodeRegistry& nodes, const GraphNodeNames& names, std::string_view path) {
   GraphPlace place{.graph = &root, .slot = nullptr, .path = {}};
   while (true) {
      const std::size_t slash = path.find('/');
      if (slash == std::string_view::npos) {
         return {std::move(place), path};
      }
      const std::string_view name = path.substr(0, slash);
      Node& node = FindNodeByName(place, nodes, names, name);
      // No node type has more than one child graph yet. If one comes to, the path will have to say
      // which.
      if (node.children.size() != 1) {
         throw std::runtime_error(std::format("'{}' holds no graph", name));
      }
      ChildGraph& child = node.children.front();
      const NodeDescription* const description = nodes.FindNode(node.type);
      place.graph = &child.graph;
      place.slot = description != nullptr ? description->FindChildGraph(child.slot) : nullptr;
      place.path.push_back(node.id);
      path = path.substr(slash + 1);
   }
}


const NodeDescription&
FindKnownType(const NodeRegistry& nodes, const Node& node) {
   const NodeDescription* const description = nodes.FindNode(node.type);
   if (description == nullptr || node.unknownData) {
      throw std::runtime_error(std::format("'{}' is of type '{}', which this version of the engine does not know", GetNodeTitle(nodes, node), node.type));
   }
   return *description;
}


// The two ends of a link's name, or nothing if name is a node's.
std::optional<std::pair<std::string_view, std::string_view>>
SplitLinkName(const std::string_view name) {
   const std::size_t arrow = name.find("->");
   if (arrow == std::string_view::npos) {
      return std::nullopt;
   }
   return std::pair(name.substr(0, arrow), name.substr(arrow + 2));
}


// The node at one end of a link's name, and its pin if that is given. A node's name may have dots in
// it as well, so the longest name that there is a node of is taken to be it.
PinRef
FindLinkEnd(const GraphPlace& place, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string_view text) {
   for (std::size_t end = text.size(); end != std::string_view::npos && end > 0; end = text.rfind('.', end - 1)) {
      if (!FindNamed(place, nodes, names, text.substr(0, end)).empty()) {
         return {.node = FindNodeByName(place, nodes, names, text.substr(0, end)).id, .pin = std::string(end < text.size() ? text.substr(end + 1) : std::string_view())};
      }
   }
   // Not there, which this reports.
   return {.node = FindNodeByName(place, nodes, names, text.substr(0, text.find('.'))).id, .pin = {}};
}


Link&
FindLinkByName(const GraphPlace& place, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string_view fromText, const std::string_view toText) {
   const PinRef from = FindLinkEnd(place, nodes, names, fromText);
   const PinRef to = FindLinkEnd(place, nodes, names, toText);
   std::vector<const Link*> links;
   std::string pins;
   for (const Link& link : place.graph->GetLinks()) {
      if (link.from.node == from.node && link.to.node == to.node && (from.pin.empty() || link.from.pin == from.pin) && (to.pin.empty() || link.to.pin == to.pin)) {
         links.push_back(&link);
         pins += std::format("{}{}->{}", pins.empty() ? ". Say which by its pins: " : ", ", link.from.pin, link.to.pin);
      }
   }
   if (links.size() != 1) {
      throw std::runtime_error(std::format("there are {} links from '{}' to '{}', where one is wanted{}", links.size(), fromText, toText, pins));
   }
   return *place.graph->FindLink(links.front()->from, links.front()->to);
}


// The node or link at a path of node names.
FieldOwner
FindOwner(Graph& root, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string_view path) {
   const auto [place, name] = FindPlace(root, nodes, names, path);
   if (const auto ends = SplitLinkName(name)) {
      Link& link = FindLinkByName(place, nodes, names, ends->first, ends->second);
      const GraphKindDescription* const kind = nodes.FindGraphKind(place.graph->GetKind());
      if (kind == nullptr || kind->linkFields.empty()) {
         throw std::runtime_error("links in this graph have no fields");
      }
      return {.fields = kind->linkFields, .object = kind->GetLinkProperties(link.properties), .defaults = kind->createLinkProperties(), .access = kind->accessLinkProperties};
   }
   Node& node = FindNodeByName(place, nodes, names, name);
   const NodeDescription& description = FindKnownType(nodes, node);
   return {.fields = description.fields, .object = description.GetProperties(node.properties), .defaults = description.create(), .access = description.access};
}


// Calls use with the owner the target names, whose object is only good for the call, as the
// description of a graph input's default is made on the spot.
template<typename Use>
void
WithOwner(Graph& graph, const NodeRegistry& nodes, const GraphNodeNames& names, const ContentTarget& target, Use&& use) {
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
      use(FieldOwner{.fields = std::span(&*field, 1), .object = &input->defaultValue, .defaults = {}, .access = nullptr});
   } else if (target.owner == "graph") {
      const GraphKindDescription* const kind = nodes.FindGraphKind(graph.GetKind());
      if (kind == nullptr || kind->createGraphProperties == nullptr) {
         throw std::runtime_error("the graph has no properties");
      }
      if (!graph.GetProperties().has_value()) {
         graph.GetProperties() = kind->createGraphProperties();
      }
      use(FieldOwner{.fields = kind->graphFields, .object = kind->GetGraphProperties(graph.GetProperties()), .defaults = kind->createGraphProperties(), .access = kind->accessGraphProperties});
   } else {
      use(FindOwner(graph, nodes, names, target.owner));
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


// The pins of node that a link from it, or into it, could join, for an error to list. A pin list is
// given as its elements' pins are named.
std::string
ListPins(const NodeDescription& description, const ChildGraphSlot* slot, const PinDirection direction) {
   std::string pins;
   for (const PinDescription& pin : GetNodePins(description, slot)) {
      if (pin.direction == direction) {
         pins += std::format("{}{}{}", pins.empty() ? "" : ", ", pin.name, pin.listField ? ".<index>" : "");
      }
   }
   return pins.empty() ? "none" : pins;
}


// Fills in end's pin, if it was not given, with the node's only pin of the type (or of any, if type is
// empty) that a link could join.
void
ChoosePin(const Graph& root, const GraphPlace& place, const NodeRegistry& nodes, PinRef& end, const PinDirection direction, const std::string_view type) {
   const Node& node = *place.graph->FindNode(end.node);
   const NodeDescription& description = FindKnownType(nodes, node);
   const std::string_view side = direction == PinDirection::Input ? "input" : "output";
   if (end.pin.empty()) {
      std::vector<const PinDescription*> pins;
      for (const PinDescription& pin : GetNodePins(description, place.slot)) {
         if (pin.direction == direction && (type.empty() || ResolvePinType(root, node, pin) == type)) {
            pins.push_back(&pin);
         }
      }
      if (pins.size() != 1 || pins.front()->listField) {
         throw std::runtime_error(std::format("say which {} of '{}' to link, as in \"Walk.pose->Blend.samples.0\". It has: {}", side, GetNodeTitle(nodes, node), ListPins(description, place.slot, direction)));
      }
      end.pin = pins.front()->name;
   } else if (const PinDescription* const pin = FindNodePin(description, place.slot, node.properties, end.pin); pin == nullptr || pin->direction != direction) {
      throw std::runtime_error(std::format("'{}' has no {} '{}', only: {}", GetNodeTitle(nodes, node), side, end.pin, ListPins(description, place.slot, direction)));
   }
}


// If pin is the one after the last of a pin list, adds an element to the list for it.
void
ExtendPinList(const NodeRegistry& nodes, Node& node, const std::string_view pin) {
   const NodeDescription& description = FindKnownType(nodes, node);
   for (const PinDescription& list : description.pins) {
      if (list.listField) {
         const std::size_t count = GetListPinCount(description, list, node.properties);
         if (pin == MakeListPinName(list.name, count)) {
            description.fields[*list.listField].ResizeList(description.GetProperties(node.properties), count + 1);
         }
      }
   }
}


std::string
AddLink(Graph& root, const GraphPlace& place, const NodeRegistry& nodes, const GraphNodeNames& names, const std::string& what, const std::string_view fromText, const std::string_view toText) {
   Graph& graph = *place.graph;
   PinRef from = FindLinkEnd(place, nodes, names, fromText);
   PinRef to = FindLinkEnd(place, nodes, names, toText);
   ChoosePin(root, place, nodes, from, PinDirection::Output, {});
   const Node& fromNode = *graph.FindNode(from.node);
   const PinDescription& fromPin = *FindNodePin(FindKnownType(nodes, fromNode), place.slot, fromNode.properties, from.pin);
   ExtendPinList(nodes, *graph.FindNode(to.node), to.pin);
   ChoosePin(root, place, nodes, to, PinDirection::Input, ResolvePinType(root, fromNode, fromPin));
   if (const std::optional<std::string> reason = CheckNewLink(root, graph, place.slot, nodes, from, to)) {
      throw std::runtime_error(std::format("'{}' cannot be added. {}", what, *reason));
   }
   // The graph editor would replace the link that is there. Here that is more likely to be a mistake.
   const Node& toNode = *graph.FindNode(to.node);
   const PinDescription& toPin = *FindNodePin(FindKnownType(nodes, toNode), place.slot, toNode.properties, to.pin);
   if (const std::vector<const Link*> links = FindLinksTo(graph, to); !links.empty() && !toPin.allowsManyLinks) {
      throw std::runtime_error(std::format("'{}' of '{}' takes one link, and has one from '{}' [{}]. Remove that first", to.pin, GetNodeTitle(nodes, toNode), GetTitle(graph, nodes, links.front()->from.node), links.front()->from.node));
   }
   CreateLink(graph, nodes, from, to);
   // With the pins, as they may have been chosen here.
   const Json line = {{what, {{"from", std::format("{}.{}", from.node, from.pin)}, {"to", std::format("{}.{}", to.node, to.pin)}}}};
   return line.dump() + "\n";
}


bool
IsInterfaceNode(const std::string_view type) {
   return type == InterfaceInputNodeType || type == InterfaceOutputNodeType;
}


const NodeDescription&
FindTypeToAdd(const NodeRegistry& nodes, const Graph& graph, const std::string& type) {
   const NodeDescription* const description = nodes.FindNode(type);
   if (description != nullptr && description->IsAllowedIn(graph.GetKind()) && !IsInterfaceNode(type)) {
      return *description;
   }
   std::string types;
   for (const NodeDescription& node : nodes.GetNodes()) {
      if (node.IsAllowedIn(graph.GetKind()) && !IsInterfaceNode(node.type)) {
         types += std::format("{}{}", types.empty() ? "" : ", ", node.type);
      }
   }
   throw std::runtime_error(std::format("{} of the types a node here can be: {}", type.empty() ? std::string("say which") : std::format("'{}' is not one", type), types));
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
QueryGraph(const Graph& graph, const NodeRegistry& nodes, const ContentTarget& target, const std::filesystem::path& baseDirectory, const GraphNodeNames& names) {
   if (target.owner == "inputs" && target.member.empty()) {
      throw std::runtime_error("say which input, as in inputs:Speed. Without a target, query lists them all");
   }
   // Finding an owner to read and one to change is the same but for const, so this works on a copy.
   Graph copy = graph;
   Json line = Json::object();
   WithOwner(copy, nodes, names, target, [&](const FieldOwner& owner) {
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


GraphContentEditor::GraphContentEditor(Graph& graph, const NodeRegistry& nodes, const ValueContext& context)
: m_Graph(graph)
, m_Nodes(nodes)
, m_Context(context) {
}


std::string
GraphContentEditor::Apply(const ContentEdit& edit) {
   switch (edit.kind) {
      case ContentEdit::Kind::Set:
         Set(edit.target, edit.value);
         return QueryGraph(m_Graph, m_Nodes, edit.target, m_Context.baseDirectory, m_Names);
      case ContentEdit::Kind::Add:
         return Add(edit.target, edit.value);
      case ContentEdit::Kind::Remove:
         return Remove(edit.target);
   }
   return {};
}


void
GraphContentEditor::Finish() {
   if (m_HasNewNodes) {
      PlaceNewNodes(m_Graph, m_Nodes);
   }
}


void
GraphContentEditor::Set(const ContentTarget& target, const std::string& value) {
   if (target.member.empty()) {
      throw std::runtime_error(std::format("'{}' does not say which field to set, as Locomotion/Walk:speed does", target.text));
   }
   WithOwner(m_Graph, m_Nodes, m_Names, target, [&](const FieldOwner& owner) {
      SetFieldAt(FindOwnerField(owner, target.GetFirst()), owner.object, target.GetRest(), value, target.GetFirst(), m_Context);
   });
}


std::string
GraphContentEditor::Add(const ContentTarget& target, const std::string& type) {
   if (target.owner == "inputs") {
      return AddInput(target, type);
   }
   if (!target.member.empty()) {
      throw std::runtime_error(std::format("'{}' is a field, which is set rather than added", target.text));
   }
   const auto [place, name] = FindPlace(m_Graph, m_Nodes, m_Names, target.owner);
   if (const auto ends = SplitLinkName(name)) {
      if (!type.empty()) {
         throw std::runtime_error(std::format("'{}' is left over: a link has no type", type));
      }
      return AddLink(m_Graph, place, m_Nodes, m_Names, target.text, ends->first, ends->second);
   }

   const NodeDescription& description = FindTypeToAdd(m_Nodes, *place.graph, type);
   if (name.empty() || std::ranges::all_of(name, [](const char c) {
          return c >= '0' && c <= '9';
       })) {
      throw std::runtime_error(std::format("'{}' is not a name for a node, as numbers are ids", name));
   }
   if (!FindNamed(place, m_Nodes, m_Names, name).empty()) {
      throw std::runtime_error(std::format("there is already a node '{}'", target.owner));
   }
   const NodeId id = CreateNode(*place.graph, m_Nodes, description.type);
   m_HasNewNodes = true;
   if (const FieldDescription* const title = description.FindField(description.titleField)) {
      title->Get<std::string>(description.GetProperties(place.graph->FindNode(id)->properties)) = name;
   } else {
      m_Names[{place.path, std::string(name)}] = id;
   }
   const Json line = {{target.text, {{"id", static_cast<uint32_t>(id)}, {"type", description.type}}}};
   return line.dump() + "\n";
}


std::string
GraphContentEditor::AddInput(const ContentTarget& target, const std::string& type) {
   if (target.member.empty() || !target.GetRest().empty()) {
      throw std::runtime_error(std::format("'{}' does not name an input to add, as inputs:Speed does", target.text));
   }
   const GraphKindDescription* const kind = m_Nodes.FindGraphKind(m_Graph.GetKind());
   if (kind == nullptr || m_Nodes.FindPinType(type) == nullptr || !kind->IsInputTypeAllowed(type)) {
      std::string types;
      for (const PinTypeDescription& pinType : m_Nodes.GetPinTypes()) {
         if (kind != nullptr && kind->IsInputTypeAllowed(pinType.name)) {
            types += std::format("{}{}", types.empty() ? "" : ", ", pinType.name);
         }
      }
      throw std::runtime_error(std::format("{} of the types an input can be: {}", type.empty() ? std::string("say which") : std::format("'{}' is not one", type), types));
   }
   if (!m_Graph.AddInput(CreateGraphInput(m_Nodes, target.member, type))) {
      throw std::runtime_error(std::format("there is already an input '{}'", target.member));
   }
   const Json line = {{target.text, {{"type", type}}}};
   return line.dump() + "\n";
}


std::string
GraphContentEditor::Remove(const ContentTarget& target) {
   Json line = {{"removed", target.text}};
   if (target.owner == "inputs") {
      RemoveInput(target);
   } else if (!target.member.empty()) {
      ResetField(target);
   } else {
      const auto [place, name] = FindPlace(m_Graph, m_Nodes, m_Names, target.owner);
      if (const auto ends = SplitLinkName(name)) {
         // Copies, as they are the link's own.
         const Link& link = FindLinkByName(place, m_Nodes, m_Names, ends->first, ends->second);
         const PinRef from = link.from;
         const PinRef to = link.to;
         place.graph->RemoveLink(from, to);
      } else {
         const Node& node = FindNodeByName(place, m_Nodes, m_Names, name);
         if (IsInterfaceNode(node.type)) {
            throw std::runtime_error(std::format("'{}' joins the graph to the node it is in, so it cannot be removed", target.text));
         }
         const NodeId id = node.id;
         const std::size_t linkCount = place.graph->GetLinks().size();
         place.graph->RemoveNode(id);
         std::erase_if(m_Names, [&](const auto& entry) {
            return entry.first.first == place.path && entry.second == id;
         });
         line["links"] = linkCount - place.graph->GetLinks().size();
      }
   }
   return line.dump() + "\n";
}


void
GraphContentEditor::RemoveInput(const ContentTarget& target) {
   if (target.member.empty() || m_Graph.FindInput(target.member) == nullptr) {
      throw std::runtime_error(std::format("the graph has no input '{}'", target.member));
   }
   if (const std::size_t count = RenameInputReferences(m_Graph, m_Nodes, target.member, target.member); count > 0) {
      throw std::runtime_error(std::format("the input '{}' is read in {} place{} in the graph, so it cannot be removed", target.member, count, count == 1 ? "" : "s"));
   }
   m_Graph.RemoveInput(target.member);
}


void
GraphContentEditor::ResetField(const ContentTarget& target) {
   // An element of a node's list may have a pin, whose links go with it, and those of the elements
   // after it follow them down.
   if (target.owner != "graph" && !target.owner.contains("->")) {
      const auto [place, name] = FindPlace(m_Graph, m_Nodes, m_Names, target.owner);
      Node& node = FindNodeByName(place, m_Nodes, m_Names, name);
      const NodeDescription& description = FindKnownType(m_Nodes, node);
      const FieldDescription* const field = description.FindField(target.GetFirst());
      if (field != nullptr && field->type == FieldType::List) {
         const std::string_view text = target.GetRest();
         std::size_t index = 0;
         const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
         if (text.empty()) {
            for (std::size_t count = field->GetListSize(description.GetProperties(node.properties)); count > 0; --count) {
               RemoveListElement(*place.graph, m_Nodes, node.id, field->name, count - 1);
            }
         } else if (error != std::errc() || end != text.data() + text.size() || !RemoveListElement(*place.graph, m_Nodes, node.id, field->name, index)) {
            throw std::runtime_error(std::format("'{}' has no element {}", target.GetFirst(), text));
         }
         return;
      }
   }
   WithOwner(m_Graph, m_Nodes, m_Names, target, [&](FieldOwner owner) {
      ResetFieldAt(FindOwnerField(owner, target.GetFirst()), owner.object, owner.access(owner.defaults), target.GetRest(), target.GetFirst(), m_Context.baseDirectory);
   });
}

}
