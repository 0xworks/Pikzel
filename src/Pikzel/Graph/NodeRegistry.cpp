#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Graph/GraphAlgorithms.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>

namespace Pikzel {

namespace {

// Every FieldType that holds a single value, for registering a pin type for each. The maps,
// collections of named values, are not something a link carries.
constexpr std::array s_FieldTypes = {
   FieldType::Bool,
   FieldType::Float,
   FieldType::Uint32,
   FieldType::String,
   FieldType::Path,
   FieldType::Float3,
   FieldType::OptionalFloat,
   FieldType::Vector3,
   FieldType::Quaternion,
   FieldType::Enum,
   FieldType::Guid,
};


// The colors of the FieldTypes' pin types: those of the matching Blueprint pin types in Unreal
// (UGraphEditorSettings), as linear RGB, so that pins look as people coming from Unreal expect.
// Types Unreal draws as structs (a Guid, a path, three floats such as a color) share its struct
// blue, and one it has no match for gets its color for pins of no particular type.
std::array<float, 3>
GetFieldTypeColor(const FieldType type) {
   constexpr std::array s_Struct = {0.0f, 0.1f, 0.6f};
   switch (type) {
      case FieldType::Bool:
         // Not Unreal's maroon, which is too dark to read on the editor's dark background: a
         // pink, apart from String's magenta.
         return {1.0f, 0.25f, 0.45f};
      case FieldType::Float:
         return {0.357667f, 1.0f, 0.06f};
      case FieldType::Uint32:
         return {0.013575f, 0.77f, 0.429609f};
      case FieldType::String:
         return {1.0f, 0.0f, 0.660537f};
      case FieldType::Vector3:
         return {1.0f, 0.591255f, 0.016512f};
      case FieldType::Quaternion:
         // Unreal's rotator.
         return {0.353393f, 0.454175f, 1.0f};
      case FieldType::Enum:
         // Unreal's byte, which its enums are.
         return {0.0f, 0.160f, 0.131f};
      case FieldType::Path:
      case FieldType::Float3:
      case FieldType::Guid:
      case FieldType::Id:
         return s_Struct;
      case FieldType::OptionalFloat:
      case FieldType::FloatMap:
      case FieldType::GuidMap:
      case FieldType::IdMap:
      case FieldType::Vector3Map:
      case FieldType::QuaternionMap:
      case FieldType::List:
      case FieldType::JsonObject:
         return {0.75f, 0.6f, 0.4f};
   }
   return {0.75f, 0.6f, 0.4f};
}


// A label made from the last part of a dotted name: "anim.blend2" is shown as "Blend2", and
// "anim.Pose" as "Pose". The prefix says which domain a name belongs to, which matters in
// files but is clutter in the editor, where the graph's kind already says it.
std::string
MakeLabel(const std::string_view label, const std::string_view name) {
   if (!label.empty()) {
      return std::string(label);
   }
   const std::size_t dot = name.rfind('.');
   return MakeDisplayLabel(dot == std::string_view::npos ? name : name.substr(dot + 1));
}


// A default value of the C++ type of a FieldType. Enums have none: the FieldType does not say
// which enum.
std::any
MakeDefaultValue(const FieldType type) {
   switch (type) {
      case FieldType::Bool:
         return false;
      case FieldType::Float:
         return 0.0f;
      case FieldType::Uint32:
         return uint32_t{0};
      case FieldType::String:
         return std::string();
      case FieldType::Path:
         return std::filesystem::path();
      case FieldType::Float3:
         return std::array<float, 3>{};
      case FieldType::OptionalFloat:
         return std::optional<float>();
      // RTM's vector_zero() and quat_identity() return helper types that convert to the vector
      // or quaternion they are assigned to. A std::any would hold the helper type instead, so
      // the type is named.
      case FieldType::Vector3:
         return rtm::vector4f(rtm::vector_zero());
      case FieldType::Quaternion:
         return rtm::quatf(rtm::quat_identity());
      case FieldType::Enum:
         return {};
      case FieldType::Guid:
         return Guid{};
      case FieldType::Id:
         return Id{};
      case FieldType::FloatMap:
         return std::map<std::string, float>();
      case FieldType::GuidMap:
         return std::map<std::string, Guid>();
      case FieldType::IdMap:
         return std::map<std::string, Id>();
      case FieldType::Vector3Map:
         return std::map<std::string, rtm::vector4f>();
      case FieldType::QuaternionMap:
         return std::map<std::string, rtm::quatf>();
      case FieldType::List:
         // As for an enum, the FieldType does not say what the elements are.
         return {};
      case FieldType::JsonObject:
         return std::string();
   }
   return {};
}


// Reaching the value held by a std::any as a field: the field's object is the std::any.
using FieldAccess = void* (*)(void* object);

template<typename T>
void*
AccessAny(void* object) {
   return std::any_cast<T>(static_cast<std::any*>(object));
}


FieldAccess
GetAnyAccess(const FieldType type) {
   switch (type) {
      case FieldType::Bool:
         return &AccessAny<bool>;
      case FieldType::Float:
         return &AccessAny<float>;
      case FieldType::Uint32:
         return &AccessAny<uint32_t>;
      case FieldType::String:
         return &AccessAny<std::string>;
      case FieldType::Path:
         return &AccessAny<std::filesystem::path>;
      case FieldType::Float3:
         return &AccessAny<std::array<float, 3>>;
      case FieldType::OptionalFloat:
         return &AccessAny<std::optional<float>>;
      case FieldType::Vector3:
         return &AccessAny<rtm::vector4f>;
      case FieldType::Quaternion:
         return &AccessAny<rtm::quatf>;
      case FieldType::Guid:
         return &AccessAny<Guid>;
      case FieldType::Id:
         return &AccessAny<Id>;
      case FieldType::FloatMap:
         return &AccessAny<std::map<std::string, float>>;
      case FieldType::GuidMap:
         return &AccessAny<std::map<std::string, Guid>>;
      case FieldType::IdMap:
         return &AccessAny<std::map<std::string, Id>>;
      case FieldType::Vector3Map:
         return &AccessAny<std::map<std::string, rtm::vector4f>>;
      case FieldType::QuaternionMap:
         return &AccessAny<std::map<std::string, rtm::quatf>>;
      case FieldType::JsonObject:
         return &AccessAny<std::string>;
      case FieldType::Enum:
      case FieldType::List:
         return nullptr;
   }
   return nullptr;
}

}


bool
Detail::IsPinTypeOf(const NodeRegistry& registry, const std::string_view type, const FieldType fieldType) {
   const PinTypeDescription* pinType = registry.FindPinType(type);
   return pinType != nullptr && pinType->fieldType == fieldType;
}


void*
NodeDescription::GetProperties(std::any& properties) const {
   return access(properties);
}


const void*
NodeDescription::GetProperties(const std::any& properties) const {
   // access only finds an address, so it is safe to give it const properties.
   return access(const_cast<std::any&>(properties));
}


const FieldDescription*
NodeDescription::FindField(const std::string_view fieldName) const {
   const auto field = std::ranges::find(fields, fieldName, &FieldDescription::name);
   return field != fields.end() ? &*field : nullptr;
}


const PinDescription*
NodeDescription::FindPin(const std::string_view pinName) const {
   const auto pin = std::ranges::find(pins, pinName, &PinDescription::name);
   return pin != pins.end() ? &*pin : nullptr;
}


const ChildGraphSlot*
NodeDescription::FindChildGraph(const std::string_view slotName) const {
   const auto slot = std::ranges::find(childGraphs, slotName, &ChildGraphSlot::name);
   return slot != childGraphs.end() ? &*slot : nullptr;
}


bool
NodeDescription::IsAllowedIn(const std::string_view kind) const {
   return graphKinds.empty() || std::ranges::contains(graphKinds, kind);
}


void*
GraphKindDescription::GetLinkProperties(std::any& properties) const {
   return accessLinkProperties != nullptr ? accessLinkProperties(properties) : nullptr;
}


const void*
GraphKindDescription::GetLinkProperties(const std::any& properties) const {
   return GetLinkProperties(const_cast<std::any&>(properties));
}


const FieldDescription*
GraphKindDescription::FindLinkField(const std::string_view fieldName) const {
   const auto field = std::ranges::find(linkFields, fieldName, &FieldDescription::name);
   return field != linkFields.end() ? &*field : nullptr;
}


void*
GraphKindDescription::GetGraphProperties(std::any& properties) const {
   return accessGraphProperties != nullptr ? accessGraphProperties(properties) : nullptr;
}


const void*
GraphKindDescription::GetGraphProperties(const std::any& properties) const {
   return GetGraphProperties(const_cast<std::any&>(properties));
}


const FieldDescription*
GraphKindDescription::FindGraphField(const std::string_view fieldName) const {
   const auto field = std::ranges::find(graphFields, fieldName, &FieldDescription::name);
   return field != graphFields.end() ? &*field : nullptr;
}


bool
GraphKindDescription::IsInputTypeAllowed(const std::string_view pinType) const {
   return inputTypes.empty() || std::ranges::contains(inputTypes, pinType);
}


NodeRegistry::NodeRegistry() {
   for (const FieldType type : s_FieldTypes) {
      const std::string_view name = GetFieldTypeName(type);
      m_PinTypes.push_back(PinTypeDescription{.name = name, .label = std::string(name), .fieldType = type, .color = GetFieldTypeColor(type)});
   }

   // The interface nodes have no properties of their own, and their pins come from the slot
   // that owns their graph (see GetNodePins).
   struct InterfaceNode {};
   RegisterNode<InterfaceNode>(InterfaceInputNodeType, {.label = "Interface Input", .description = "The values passed into this graph by the node that owns it."});
   RegisterNode<InterfaceNode>(InterfaceOutputNodeType, {.label = "Interface Output", .description = "The values this graph passes back to the node that owns it."});

   // The graph input node's output has no type of its own (an empty type): it has the type of the
   // graph input it reads, found through the root graph.
   RegisterNode<GraphInputNode>(GraphInputNodeType, {.label = "Graph Input", .description = "Reads one of the graph's inputs, which are set from outside it."})
      .Field<&GraphInputNode::Input>("input", {.hint = FieldHint::GraphInput})
      .Output(GraphInputNodePin, {});
}


void
NodeRegistry::RegisterPinType(const std::string_view name, const std::string_view label) {
   RegisterPinType(name, PinTypeSettings{.label = label});
}


void
NodeRegistry::RegisterPinType(const std::string_view name, const PinTypeSettings& settings) {
   PKZL_CORE_ASSERT(FindPinType(name) == nullptr, "A pin type with this name is already registered");
   PKZL_CORE_ASSERT(settings.hint != FieldHint::Asset || settings.fieldType == FieldType::Guid, "FieldHint::Asset is for Guid pin types");
   m_PinTypes.push_back(PinTypeDescription{.name = name, .label = MakeLabel(settings.label, name), .fieldType = settings.fieldType, .hint = settings.hint, .assetType = settings.assetType, .color = settings.color, .isDrawnBetweenNodes = settings.isDrawnBetweenNodes});
}


void
NodeRegistry::RegisterGraphKind(const std::string_view name, const GraphKindSettings& settings) {
   AddGraphKind(name, settings);
}


const PinTypeDescription*
NodeRegistry::FindPinType(const std::string_view name) const {
   const auto pinType = std::ranges::find(m_PinTypes, name, &PinTypeDescription::name);
   return pinType != m_PinTypes.end() ? &*pinType : nullptr;
}


const GraphKindDescription*
NodeRegistry::FindGraphKind(const std::string_view name) const {
   const auto kind = std::ranges::find(m_GraphKinds, name, &GraphKindDescription::name);
   return kind != m_GraphKinds.end() ? &*kind : nullptr;
}


const NodeDescription*
NodeRegistry::FindNode(const std::string_view type) const {
   const auto node = std::ranges::find(m_Nodes, type, &NodeDescription::type);
   return node != m_Nodes.end() ? &*node : nullptr;
}


const std::deque<PinTypeDescription>&
NodeRegistry::GetPinTypes() const {
   return m_PinTypes;
}


const std::deque<GraphKindDescription>&
NodeRegistry::GetGraphKinds() const {
   return m_GraphKinds;
}


const std::deque<NodeDescription>&
NodeRegistry::GetNodes() const {
   return m_Nodes;
}


GraphKindDescription&
NodeRegistry::AddGraphKind(const std::string_view name, const GraphKindSettings& settings) {
   PKZL_CORE_ASSERT(FindGraphKind(name) == nullptr, "A graph kind with this name is already registered");
   return m_GraphKinds.emplace_back(GraphKindDescription{.name = name, .label = MakeLabel(settings.label, name), .allowsCycles = settings.allowsCycles, .inputTypes = settings.inputTypes});
}


GraphKindDescription&
NodeRegistry::GetGraphKind(const std::string_view name) {
   const auto kind = std::ranges::find(m_GraphKinds, name, &GraphKindDescription::name);
   PKZL_CORE_ASSERT(kind != m_GraphKinds.end(), "Register the graph kind before its graph properties");
   return *kind;
}


NodeDescription&
NodeRegistry::AddNode(const std::string_view type, NodeSettings settings) {
   PKZL_CORE_ASSERT(FindNode(type) == nullptr, "A node type with this name is already registered");
   return m_Nodes.emplace_back(NodeDescription{
      .type = type,
      .label = MakeLabel(settings.label, type),
      .category = settings.category,
      .description = settings.description,
      .graphKinds = std::move(settings.graphKinds),
      .color = settings.color,
      .titleField = settings.titleField,
      .version = settings.version,
   });
}


std::span<const PinDescription>
GetNodePins(const NodeDescription& description, const ChildGraphSlot* slot) {
   if (description.type == InterfaceInputNodeType) {
      return slot != nullptr ? std::span<const PinDescription>(slot->inputs) : std::span<const PinDescription>();
   }
   if (description.type == InterfaceOutputNodeType) {
      return slot != nullptr ? std::span<const PinDescription>(slot->outputs) : std::span<const PinDescription>();
   }
   return description.pins;
}


std::string
GetNodeTitle(const Node& node, const NodeDescription& description) {
   if (!description.titleField.empty()) {
      const FieldDescription* field = description.FindField(description.titleField);
      const void* properties = description.GetProperties(node.properties);
      if (field != nullptr && field->type == FieldType::String && properties != nullptr) {
         if (const std::string& title = field->Get<std::string>(properties); !title.empty()) {
            return title;
         }
      }
   }
   return description.label;
}


std::string
GetNodeTitle(const NodeRegistry& registry, const Node& node) {
   const NodeDescription* description = registry.FindNode(node.type);
   return description != nullptr ? GetNodeTitle(node, *description) : node.type;
}


std::string
MakeListPinName(const std::string_view list, const std::size_t index) {
   return std::format("{}.{}", list, index);
}


std::size_t
GetListPinCount(const NodeDescription& description, const PinDescription& list, const std::any& properties) {
   PKZL_CORE_ASSERT(list.listField, "GetListPinCount with a pin that is not a pin list");
   const void* object = description.GetProperties(properties);
   return object != nullptr ? description.fields[*list.listField].GetListSize(object) : 0;
}


const PinDescription*
FindNodePin(const NodeDescription& description, const ChildGraphSlot* slot, const std::any& properties, const std::string_view name) {
   const std::span<const PinDescription> pins = GetNodePins(description, slot);
   const auto pin = std::ranges::find(pins, name, &PinDescription::name);
   if (pin != pins.end()) {
      // A pin list's own name is not a pin: only its elements' are.
      return pin->listField ? nullptr : &*pin;
   }
   // An element's pin: the list's name, a dot, and an index of digits only, so that "samples.01"
   // and "samples.+1" are not taken for "samples.1".
   const std::size_t dot = name.rfind('.');
   if (dot == std::string_view::npos) {
      return nullptr;
   }
   const std::string_view digits = name.substr(dot + 1);
   std::size_t index = 0;
   const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), index);
   if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || (digits.size() > 1 && digits.front() == '0')) {
      return nullptr;
   }
   const auto list = std::ranges::find(pins, name.substr(0, dot), &PinDescription::name);
   if (list == pins.end() || !list->listField || index >= GetListPinCount(description, *list, properties)) {
      return nullptr;
   }
   return &*list;
}


bool
RemoveListElement(Graph& graph, const NodeRegistry& registry, const NodeId nodeId, const std::string_view fieldName, const std::size_t index) {
   Node* node = graph.FindNode(nodeId);
   const NodeDescription* description = node != nullptr ? registry.FindNode(node->type) : nullptr;
   const FieldDescription* field = description != nullptr ? description->FindField(fieldName) : nullptr;
   void* properties = description != nullptr ? description->GetProperties(node->properties) : nullptr;
   if (field == nullptr || field->type != FieldType::List || properties == nullptr || index >= field->GetListSize(properties)) {
      return false;
   }
   const std::size_t count = field->GetListSize(properties);
   field->EraseListElement(properties, index);

   const auto list = std::ranges::find_if(description->pins, [&](const PinDescription& pin) {
      return pin.listField && &description->fields[*pin.listField] == field;
   });
   if (list == description->pins.end()) {
      return true;
   }
   graph.RemoveLinksTo({nodeId, MakeListPinName(list->name, index)});
   // Renamed in order, each into the name just freed, so that no two links ever end at the same
   // pin name with the same start.
   for (std::size_t later = index + 1; later < count; ++later) {
      const std::string from = MakeListPinName(list->name, later);
      const std::string to = MakeListPinName(list->name, later - 1);
      for (const Link* link : FindLinksTo(graph, {nodeId, from})) {
         if (Link* renamed = graph.FindLink(link->from, link->to)) {
            renamed->to.pin = to;
         }
      }
   }
   return true;
}


NodeId
CreateNode(Graph& graph, const NodeRegistry& registry, const std::string_view type) {
   const NodeDescription* description = registry.FindNode(type);
   PKZL_CORE_ASSERT(description != nullptr, "CreateNode with a node type that is not registered");
   if (description == nullptr) {
      return NodeId::Invalid;
   }

   const NodeId id = graph.AddNode(std::string(type), description->create());
   Node& node = *graph.FindNode(id);
   for (const ChildGraphSlot& slot : description->childGraphs) {
      Graph child{std::string(slot.kind)};
      if (!slot.inputs.empty()) {
         CreateNode(child, registry, InterfaceInputNodeType);
      }
      if (!slot.outputs.empty()) {
         CreateNode(child, registry, InterfaceOutputNodeType);
      }
      node.children.push_back(ChildGraph{.slot = std::string(slot.name), .graph = std::move(child)});
   }
   return id;
}


bool
CreateLink(Graph& graph, const NodeRegistry& registry, PinRef from, PinRef to) {
   Link link{.from = std::move(from), .to = std::move(to)};
   if (const GraphKindDescription* kind = registry.FindGraphKind(graph.GetKind()); kind != nullptr && kind->createLinkProperties != nullptr) {
      link.properties = kind->createLinkProperties();
   }
   return graph.AddLink(std::move(link));
}


std::optional<FieldDescription>
MakeGraphInputField(const NodeRegistry& registry, const GraphInput& input) {
   const PinTypeDescription* pinType = registry.FindPinType(input.type);
   if (pinType == nullptr || !pinType->fieldType || *pinType->fieldType == FieldType::Enum) {
      return std::nullopt;
   }
   const FieldType type = *pinType->fieldType;
   if (!input.defaultValue.has_value() || input.defaultValue.type() != MakeDefaultValue(type).type()) {
      return std::nullopt;
   }
   FieldDescription field;
   field.name = "default";
   field.label = "Default";
   field.type = type;
   field.settings = {.hint = pinType->hint, .min = input.min, .max = input.max, .unit = input.unit, .assetType = pinType->assetType};
   field.access = GetAnyAccess(type);
   return field;
}


GraphInput
CreateGraphInput(const NodeRegistry& registry, std::string name, const std::string_view type) {
   GraphInput input{.name = std::move(name), .type = std::string(type)};
   if (const PinTypeDescription* pinType = registry.FindPinType(type); pinType != nullptr && pinType->fieldType) {
      input.defaultValue = MakeDefaultValue(*pinType->fieldType);
   }
   return input;
}

}
