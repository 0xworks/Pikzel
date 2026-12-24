#pragma once

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/Graph.h"

#include <any>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// The types a node graph can be built from: pin types, graph kinds and node types.
//
// Each domain that authors graphs (animation, and later procedural content, sound, AI) registers
// what it needs: the types of value that flow along its links (pin types), the kinds of graph it
// builds and their rules (graph kinds), and its nodes (node types). The generic graph code
// (validation, serialization, the editor) then works from these descriptions, and never names a
// domain's types. Registration describes authoring only: how a node runs is decided by the
// domain's compiler, so a NodeDescription has no evaluate function (see docs/NodeGraph.md).
//
// A node type is described the way a component is (see Scene/ComponentRegistry.h): a C++ struct
// of the node's authored properties, registered with a builder that describes its fields and
// pins.
//
//    struct BlendNode {
//       float Weight = 0.5f;
//       BlendSyncMode SyncMode = BlendSyncMode::None;
//    };
//
//    registry.RegisterNode<BlendNode>("anim.blend2", {.category = "Blend", .graphKinds = {"animation"}})
//       .Input("a", "anim.Pose")
//       .Input("b", "anim.Pose")
//       .Input<&BlendNode::Weight>("weight", {.min = 0.0f, .max = 1.0f})
//       .Field<&BlendNode::SyncMode>("syncMode", {.enumValues = s_SyncModeNames})
//       .Output("pose", "anim.Pose");
//
// An input can be bound to a field, like "weight" above. While the input is not linked, the
// field holds its value, edited on the node; once linked, the value comes from upstream. Fields
// not bound to inputs are plain properties.
//
// A node can also have a pin list: an input for each element of a List field, so that the
// number of inputs is chosen per node, as a blend space chooses how many poses it blends.
//
//    registry.RegisterNode<BlendSpace1DNode>("anim.blendSpace1D")
//       .InputList<&BlendSpace1DNode::Samples>("samples", "anim.Pose", {MakeField<&BlendSpace1DSample::X>("x")}, {.label = "Sample"})
//
// Each element's pin is named for the list and the element's index ("samples.0", "samples.1"),
// and each element's own fields (here, where the sample is placed) are edited beside its pin.
// Pins are named by index, rather than by an id kept in each element, so that a list's pins can
// be found from the list alone; the price is that removing an element renames the pins after
// it, which RemoveListElement does, moving their links with them.
//
// The registry is an ordinary object, which the program fills at startup and passes to whatever
// needs it. After registration it is only read, which is safe from any number of threads. Names
// are kept as views, so they must outlive the registry: normally they are string literals.
namespace Pikzel {

enum class PinDirection {
   Input,
   Output,
};

// The type of value that flows along links, such as "Float" or "anim.Pose".
//
// Pin types are an open set, unlike FieldTypes: each domain registers its own, and only that
// domain knows what its values are. Most are never saved or edited. A pin type that maps to a
// FieldType can also hold a value written on the node, for an input that is not linked; one that
// does not, such as a pose, can only be linked.
//
// The registry creates one pin type for each FieldType, named as the FieldType ("Float",
// "Bool", ...; see GetFieldTypeName). A domain can register more pin types with a FieldType, to
// keep values that are held alike apart: an animation clip and a mesh are both Guids, but a
// link that carries a clip must not be connected to a pin that wants a mesh.
struct PinTypeDescription {
   std::string_view name;
   std::string label;
   std::optional<FieldType> fieldType;
   // How tools should present a value of the type, as for a field: FieldHint::Asset for a Guid
   // naming an asset, so that a graph input's default is chosen from the assets.
   FieldHint hint = FieldHint::None;
   std::string_view assetType;
   // The color tools draw the type's pins, links and graph inputs in, as linear RGB (the values
   // Unreal's FLinearColor holds; tools convert them to sRGB to draw them). Like the label, a hint
   // for presenting the type. None means one worked out from the type's name.
   std::optional<std::array<float, 3>> color;
   // Another hint for presenting the type: its links join nodes rather than particular rows of
   // them, as a state machine's transitions join states. Tools draw such links as straight
   // arrows between the edges of their nodes, and do not give the pins rows of their own.
   bool isDrawnBetweenNodes = false;
};

// Optional settings for a pin type.
struct PinTypeSettings {
   // Empty means one made from the type's name.
   std::string_view label;
   // The FieldType of the type's values, if they can be written on a node, or set as a graph
   // input's default.
   std::optional<FieldType> fieldType;
   FieldHint hint = FieldHint::None;
   // With FieldHint::Asset, the type of asset, as in FieldSettings::assetType.
   std::string_view assetType;
   // Give a type a color of its own when the one made from its name is too like another type's
   // that it will be seen beside.
   std::optional<std::array<float, 3>> color;
   // See PinTypeDescription::isDrawnBetweenNodes.
   bool isDrawnBetweenNodes = false;
};

struct PinDescription {
   // The pin's identifier, saved in links. Unique among the node's pins.
   std::string_view name;
   std::string label;
   PinDirection direction = PinDirection::Input;
   // A registered pin type. Empty for the output of a "graph.input" node, whose type is the
   // type of the graph input it reads.
   std::string_view type;
   // For an input bound to a field: the index of the field in NodeDescription::fields.
   std::optional<std::size_t> field;
   // For a pin list: the index in NodeDescription::fields of the List field it has an input for
   // each element of. The description stands for every element's pin: name is the list's name,
   // and each element's pin is named by MakeListPinName. isRequired and allowsManyLinks apply
   // to each element's pin.
   std::optional<std::size_t> listField;
   // Inputs accept one link unless this is set; outputs always accept any number.
   bool allowsManyLinks = false;
   // For an input not bound to a field: whether it must be linked.
   bool isRequired = false;
};

// Optional settings for a pin that is not bound to a field.
struct PinSettings {
   // Empty means one made from the pin's name.
   std::string_view label;
   bool allowsManyLinks = false;
   bool isRequired = false;
};

// A graph owned by each node of a type: a state machine node owns a graph of states, a loop
// node owns the graph of its body.
//
// A slot can declare an interface: values passed into the child graph and values it passes back.
// Inside the child graph these are the pins of two built-in nodes. Values passed in come out of
// the "graph.interfaceInput" node's output pins, and values passed back go into the "graph.interfaceOutput" node's
// input pins. The framework declares and checks the interface; what passing values in and out
// means (run once, run once per iteration, run while a state is active) is up to the domain's
// compiler.
struct ChildGraphSlot {
   std::string_view name;
   // The kind of the child graph.
   std::string_view kind;
   // The pins of the graph.interfaceInput node inside the child graph: outputs.
   std::vector<PinDescription> inputs;
   // The pins of the graph.interfaceOutput node inside the child graph: inputs.
   std::vector<PinDescription> outputs;
};

// Optional settings for a node type.
struct NodeSettings {
   // Empty means one made from the part of the type name after its last '.': "anim.blend2" is
   // shown as "Blend2".
   std::string_view label;
   // Where the node is listed in the editor's node palette, such as "Blend".
   std::string_view category;
   // Shown as a tooltip in the editor.
   std::string_view description;
   // The graph kinds the node may appear in. Empty means any kind.
   std::vector<std::string_view> graphKinds;
   // The color of the node's title bar, as linear RGB, normally that of the pin type the node is
   // about (a clip node's is the clip's), which tools darken so that the title reads on it. None
   // means the category's, worked out from its name.
   std::optional<std::array<float, 3>> color;
   // The name of a String field whose value, when it is not empty, tools show as the node's
   // title instead of its label: a state's name, so that a state machine reads as "Idle", "Walk"
   // and "Jump" rather than as three nodes called "State". Empty for none.
   std::string_view titleField;
   // Incremented when the node's saved form changes, so that older files can be migrated as
   // they are loaded.
   uint32_t version = 1;
};

struct NodeDescription {
   // The node's type name, saved in files. Conventionally prefixed by its domain: "anim.blend2".
   std::string_view type;
   std::string label;
   std::string_view category;
   std::string_view description;
   std::vector<std::string_view> graphKinds;
   std::optional<std::array<float, 3>> color;
   std::string_view titleField;
   uint32_t version = 1;
   // The fields of the node's properties struct, in the order described. Bound inputs' fields
   // are among them.
   std::vector<FieldDescription> fields;
   // In the order described, inputs and outputs mixed.
   std::vector<PinDescription> pins;
   std::vector<ChildGraphSlot> childGraphs;
   // Returns a default-constructed instance of the node's properties struct.
   std::any (*create)() = nullptr;
   // Returns the address of the properties struct held by a node's properties, or null if they
   // hold something else. This is how fields are reached: a FieldDescription needs the address
   // of the struct, and std::any only gives one to code that names the type.
   void* (*access)(std::any& properties) = nullptr;

   // The node's properties struct, for use with the fields' Get functions, or null if
   // properties does not hold one.
   void* GetProperties(std::any& properties) const;
   const void* GetProperties(const std::any& properties) const;

   const FieldDescription* FindField(std::string_view fieldName) const;
   const PinDescription* FindPin(std::string_view pinName) const;
   const ChildGraphSlot* FindChildGraph(std::string_view slotName) const;
   // Whether the node may appear in a graph of the given kind.
   bool IsAllowedIn(std::string_view kind) const;
};

// Optional settings for a graph kind.
struct GraphKindSettings {
   // Empty means one made from the kind's name.
   std::string_view label;
   // Whether links may form cycles. Dataflow graphs, which compute each value from the values
   // before it, may not; state machines, whose links are transitions, may.
   bool allowsCycles = false;
   // The pin types a graph of this kind may have graph inputs of, by name. Empty means any pin
   // type with a value. A kind whose nodes, or whose compiler, take only some types lists
   // them, so that tools offer only graph inputs that can be used.
   std::vector<std::string_view> inputTypes;
};

struct GraphKindDescription {
   std::string_view name;
   std::string label;
   bool allowsCycles = false;
   std::vector<std::string_view> inputTypes;

   // Whether a graph of this kind may have a graph input of the pin type named.
   bool IsInputTypeAllowed(std::string_view pinType) const;
   // The fields of the struct carried by each link in graphs of this kind, such as a state
   // machine transition's duration. Empty when links carry nothing.
   std::vector<FieldDescription> linkFields;
   // Returns a default-constructed link properties struct, or null when links carry nothing.
   std::any (*createLinkProperties)() = nullptr;
   // As NodeDescription::access, for link properties. Null when links carry nothing.
   void* (*accessLinkProperties)(std::any& properties) = nullptr;

   // The link properties struct, or null if properties does not hold one.
   void* GetLinkProperties(std::any& properties) const;
   const void* GetLinkProperties(const std::any& properties) const;

   const FieldDescription* FindLinkField(std::string_view fieldName) const;

   // Likewise for the struct of properties a root graph of this kind has, such as the skeleton
   // an animation graph is authored against (see Graph::GetProperties). Empty when root graphs
   // have none.
   std::vector<FieldDescription> graphFields;
   std::any (*createGraphProperties)() = nullptr;
   void* (*accessGraphProperties)(std::any& properties) = nullptr;

   // The graph properties struct, or null if properties does not hold one.
   void* GetGraphProperties(std::any& properties) const;
   const void* GetGraphProperties(const std::any& properties) const;

   const FieldDescription* FindGraphField(std::string_view fieldName) const;
};

// The built-in node types, registered in every NodeRegistry.
//
// The interface nodes of a child graph (see ChildGraphSlot). Their pins come from the slot that
// owns the graph, so their descriptions have none.
inline constexpr std::string_view InterfaceInputNodeType = "graph.interfaceInput";
inline constexpr std::string_view InterfaceOutputNodeType = "graph.interfaceOutput";
// Reads a graph input of the root graph by name. Its one output pin, "value", has the type of the
// graph input, and so the only pin type not fixed by a node's description.
inline constexpr std::string_view GraphInputNodeType = "graph.input";
inline constexpr std::string_view GraphInputNodePin = "value";

// The properties of a "graph.input" node.
struct GraphInputNode {
   std::string Input;
};

class NodeRegistry;

namespace Detail {

// Whether type is a registered pin type whose values are of fieldType. A function rather than a
// call in NodeBuilder, which is defined before NodeRegistry is complete.
bool IsPinTypeOf(const NodeRegistry& registry, std::string_view type, FieldType fieldType);

}

// Adds fields and pins to a node type as it is registered (see NodeRegistry::RegisterNode).
// Each function that names a member checks, at compile time, that it belongs to T.
template<typename T>
class NodeBuilder {
public:
   NodeBuilder(NodeDescription& description, const NodeRegistry& registry)
   : m_Description(description)
   , m_Registry(registry) {}

   // An input of the given pin type that can only be linked.
   NodeBuilder& Input(const std::string_view name, const std::string_view type, const PinSettings& settings = {}) {
      return AddPin(MakePin(name, PinDirection::Input, type, settings));
   }

   // An input bound to a field: the field holds the input's value while it is not linked. Its
   // pin type is the field's FieldType's.
   template<auto... Members>
   NodeBuilder& Input(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      static_assert(!std::is_enum_v<Detail::FieldValueType<Members...>>, "Enum inputs are not supported yet: every enum would share the pin type \"Enum\". Use Field for an enum property.");
      FieldDescription field = MakeField<Members...>(name, settings);
      return AddBoundInput(name, GetFieldTypeName(field.type), std::move(field));
   }

   // An input bound to a field, of a pin type of the domain's own, such as "anim.Clip" for a
   // Guid naming a clip. The pin type must already be registered, with the field's FieldType
   // (see PinTypeSettings).
   template<auto... Members>
   NodeBuilder& Input(const std::string_view name, const std::string_view type, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      static_assert(!std::is_enum_v<Detail::FieldValueType<Members...>>, "Enum inputs are not supported yet. Use Field for an enum property.");
      return AddBoundInput(name, type, MakeField<Members...>(name, settings));
   }

   // Inputs bound to an rtm::vector4f holding a 3D vector, and to an rtm::quatf, which cannot be
   // told apart by their C++ types (see MakeVector3Field).
   template<auto... Members>
   NodeBuilder& Vector3Input(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return AddBoundInput(name, GetFieldTypeName(FieldType::Vector3), MakeVector3Field<Members...>(name, settings));
   }

   template<auto... Members>
   NodeBuilder& QuaternionInput(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return AddBoundInput(name, GetFieldTypeName(FieldType::Quaternion), MakeQuaternionField<Members...>(name, settings));
   }

   // A pin list (see above): an input of the given pin type for each element of a List field,
   // whose elements' fields are given. The list is saved and edited as the field name; the
   // label in settings names one element ("Sample"), and is shown with its index.
   template<auto... Members>
   NodeBuilder& InputList(const std::string_view name, const std::string_view type, std::vector<FieldDescription> elementFields, const PinSettings& settings = {}) {
      CheckOwner<Members...>();
      PKZL_CORE_ASSERT(name.find('.') == std::string_view::npos, "A pin list's name cannot contain '.', which separates it from an element's index");
      PinDescription pin = MakePin(name, PinDirection::Input, type, settings);
      pin.listField = m_Description.fields.size();
      AddField(MakeListField<Members...>(name, std::move(elementFields)));
      return AddPin(std::move(pin));
   }

   NodeBuilder& Output(const std::string_view name, const std::string_view type, const PinSettings& settings = {}) {
      PKZL_CORE_ASSERT(!settings.isRequired && !settings.allowsManyLinks, "isRequired and allowsManyLinks apply to inputs");
      return AddPin(MakePin(name, PinDirection::Output, type, settings));
   }

   // A property that is not an input.
   template<auto... Members>
   NodeBuilder& Field(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return AddField(MakeField<Members...>(name, settings));
   }

   template<auto... Members>
   NodeBuilder& Vector3Field(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return AddField(MakeVector3Field<Members...>(name, settings));
   }

   template<auto... Members>
   NodeBuilder& QuaternionField(const std::string_view name, const FieldSettings& settings = {}) {
      CheckOwner<Members...>();
      return AddField(MakeQuaternionField<Members...>(name, settings));
   }

   // A child graph of the given kind. The ChildGraphInput and ChildGraphOutput calls that follow
   // declare its interface.
   NodeBuilder& ChildGraph(const std::string_view name, const std::string_view kind) {
      PKZL_CORE_ASSERT(m_Description.FindChildGraph(name) == nullptr, "Two child graph slots of a node have the same name");
      m_Description.childGraphs.push_back(ChildGraphSlot{.name = name, .kind = kind});
      return *this;
   }

   // A value passed into the child graph declared last: an output of its graph.interfaceInput node.
   NodeBuilder& ChildGraphInput(const std::string_view name, const std::string_view type, const PinSettings& settings = {}) {
      ChildGraphSlot& slot = GetLastChildGraph();
      PKZL_CORE_ASSERT(FindInterfacePin(slot.inputs, name) == nullptr, "Two inputs of a child graph have the same name");
      slot.inputs.push_back(MakePin(name, PinDirection::Output, type, settings));
      return *this;
   }

   // A value passed back from the child graph declared last: an input of its graph.interfaceOutput node.
   NodeBuilder& ChildGraphOutput(const std::string_view name, const std::string_view type, const PinSettings& settings = {}) {
      ChildGraphSlot& slot = GetLastChildGraph();
      PKZL_CORE_ASSERT(FindInterfacePin(slot.outputs, name) == nullptr, "Two outputs of a child graph have the same name");
      slot.outputs.push_back(MakePin(name, PinDirection::Input, type, settings));
      return *this;
   }

private:
   template<auto... Members>
   static constexpr void CheckOwner() {
      static_assert(std::same_as<Detail::OwnerOf<Members...>, T>, "The field must be a member of the node's properties struct");
   }

   static PinDescription MakePin(const std::string_view name, const PinDirection direction, const std::string_view type, const PinSettings& settings) {
      return {
         .name = name,
         .label = settings.label.empty() ? MakeDisplayLabel(name) : std::string(settings.label),
         .direction = direction,
         .type = type,
         .allowsManyLinks = settings.allowsManyLinks,
         .isRequired = settings.isRequired,
      };
   }

   static const PinDescription* FindInterfacePin(const std::span<const PinDescription> pins, const std::string_view name) {
      for (const PinDescription& pin : pins) {
         if (pin.name == name) {
            return &pin;
         }
      }
      return nullptr;
   }

   NodeBuilder& AddBoundInput(const std::string_view name, const std::string_view type, FieldDescription field) {
      PKZL_CORE_ASSERT(Detail::IsPinTypeOf(m_Registry, type, field.type), "A bound input's pin type must be registered, with the field's FieldType");
      PinDescription pin = MakePin(name, PinDirection::Input, type, {.label = field.settings.label});
      pin.field = m_Description.fields.size();
      AddField(std::move(field));
      return AddPin(std::move(pin));
   }

   NodeBuilder& AddField(FieldDescription field) {
      PKZL_CORE_ASSERT(m_Description.FindField(field.name) == nullptr, "Two fields of a node have the same name");
      m_Description.fields.push_back(std::move(field));
      return *this;
   }

   NodeBuilder& AddPin(PinDescription pin) {
      PKZL_CORE_ASSERT(m_Description.FindPin(pin.name) == nullptr, "Two pins of a node have the same name");
      m_Description.pins.push_back(std::move(pin));
      return *this;
   }

   ChildGraphSlot& GetLastChildGraph() {
      PKZL_CORE_ASSERT(!m_Description.childGraphs.empty(), "Declare the child graph (ChildGraph) before its interface");
      return m_Description.childGraphs.back();
   }

   NodeDescription& m_Description;
   const NodeRegistry& m_Registry;
};

// Adds fields to the struct carried by the links of a graph kind (see
// NodeRegistry::RegisterGraphKind).
template<typename T>
class GraphKindBuilder {
public:
   explicit GraphKindBuilder(GraphKindDescription& description)
   : m_Description(description) {}

   template<auto... Members>
   GraphKindBuilder& Field(const std::string_view name, const FieldSettings& settings = {}) {
      static_assert(std::same_as<Detail::OwnerOf<Members...>, T>, "The field must be a member of the graph kind's link properties struct");
      PKZL_CORE_ASSERT(m_Description.FindLinkField(name) == nullptr, "Two link fields of a graph kind have the same name");
      m_Description.linkFields.push_back(MakeField<Members...>(name, settings));
      return *this;
   }

   // A List field: a std::vector of a struct whose own fields are given, such as a transition's
   // conditions. Unlike a node's pin list, it stands for no pins, so tools may add and remove its
   // elements freely.
   template<auto... Members>
   GraphKindBuilder& ListField(const std::string_view name, std::vector<FieldDescription> elementFields, const FieldSettings& settings = {}) {
      static_assert(std::same_as<Detail::OwnerOf<Members...>, T>, "The field must be a member of the graph kind's link properties struct");
      PKZL_CORE_ASSERT(m_Description.FindLinkField(name) == nullptr, "Two link fields of a graph kind have the same name");
      m_Description.linkFields.push_back(MakeListField<Members...>(name, std::move(elementFields), settings));
      return *this;
   }

private:
   GraphKindDescription& m_Description;
};

// Adds fields to the struct of properties of a graph kind's root graphs (see
// NodeRegistry::RegisterGraphProperties).
template<typename T>
class GraphPropertiesBuilder {
public:
   explicit GraphPropertiesBuilder(GraphKindDescription& description)
   : m_Description(description) {}

   template<auto... Members>
   GraphPropertiesBuilder& Field(const std::string_view name, const FieldSettings& settings = {}) {
      static_assert(std::same_as<Detail::OwnerOf<Members...>, T>, "The field must be a member of the graph kind's graph properties struct");
      PKZL_CORE_ASSERT(m_Description.FindGraphField(name) == nullptr, "Two graph fields of a graph kind have the same name");
      m_Description.graphFields.push_back(MakeField<Members...>(name, settings));
      return *this;
   }

private:
   GraphKindDescription& m_Description;
};

class NodeRegistry {
public:
   // Registers the pin types for FieldTypes, and the built-in nodes.
   NodeRegistry();

   NodeRegistry(const NodeRegistry&) = delete;
   NodeRegistry& operator=(const NodeRegistry&) = delete;
   NodeRegistry(NodeRegistry&&) = default;
   NodeRegistry& operator=(NodeRegistry&&) = default;

   // A pin type with no FieldType: its values can only be passed along links.
   void RegisterPinType(std::string_view name, std::string_view label = {});
   void RegisterPinType(std::string_view name, const PinTypeSettings& settings);

   // A graph kind whose links carry nothing.
   void RegisterGraphKind(std::string_view name, const GraphKindSettings& settings = {});

   // A graph kind whose links each carry an instance of T, described with the builder returned.
   template<typename T>
   GraphKindBuilder<T> RegisterGraphKind(const std::string_view name, const GraphKindSettings& settings = {}) {
      CheckPropertiesType<T>();
      GraphKindDescription& description = AddGraphKind(name, settings);
      description.createLinkProperties = []() -> std::any {
         return T{};
      };
      description.accessLinkProperties = [](std::any& properties) -> void* {
         return std::any_cast<T>(&properties);
      };
      return GraphKindBuilder<T>(description);
   }

   // Gives the root graphs of a registered graph kind an instance of T as their properties (see
   // Graph::GetProperties), described with the builder returned.
   template<typename T>
   GraphPropertiesBuilder<T> RegisterGraphProperties(const std::string_view kind) {
      CheckPropertiesType<T>();
      GraphKindDescription& description = GetGraphKind(kind);
      PKZL_CORE_ASSERT(description.createGraphProperties == nullptr, "The graph kind already has graph properties");
      description.createGraphProperties = []() -> std::any {
         return T{};
      };
      description.accessGraphProperties = [](std::any& properties) -> void* {
         return std::any_cast<T>(&properties);
      };
      return GraphPropertiesBuilder<T>(description);
   }

   // A node type whose properties are an instance of T, described with the builder returned.
   template<typename T>
   NodeBuilder<T> RegisterNode(const std::string_view type, NodeSettings settings = {}) {
      CheckPropertiesType<T>();
      NodeDescription& description = AddNode(type, std::move(settings));
      description.create = []() -> std::any {
         return T{};
      };
      description.access = [](std::any& properties) -> void* {
         return std::any_cast<T>(&properties);
      };
      return NodeBuilder<T>(description, *this);
   }

   const PinTypeDescription* FindPinType(std::string_view name) const;
   const GraphKindDescription* FindGraphKind(std::string_view name) const;
   const NodeDescription* FindNode(std::string_view type) const;

   // In the order registered. Deques, so that registering more does not move the descriptions
   // that pointers from the Find functions refer to.
   const std::deque<PinTypeDescription>& GetPinTypes() const;
   const std::deque<GraphKindDescription>& GetGraphKinds() const;
   const std::deque<NodeDescription>& GetNodes() const;

private:
   template<typename T>
   static constexpr void CheckPropertiesType() {
      static_assert(std::default_initializable<T>, "Properties structs must be default-constructible, so that tools can create them");
      static_assert(std::copy_constructible<T> && std::is_copy_assignable_v<T>, "Properties structs must be copyable, so that graphs can be copied");
   }

   GraphKindDescription& AddGraphKind(std::string_view name, const GraphKindSettings& settings);
   // The registered graph kind of the name; asserts that there is one.
   GraphKindDescription& GetGraphKind(std::string_view name);
   NodeDescription& AddNode(std::string_view type, NodeSettings settings);

   // Searched linearly, as in ComponentRegistry: lookups happen when loading, validating and
   // compiling, not every frame. A compiler resolves names once, into its own runtime form.
   std::deque<PinTypeDescription> m_PinTypes;
   std::deque<GraphKindDescription> m_GraphKinds;
   std::deque<NodeDescription> m_Nodes;
};

// The pins of a node as it appears in a graph: its description's pins, except for the interface
// nodes (graph.interfaceInput and graph.interfaceOutput), whose pins are given by the slot that owns the graph.
// slot is null for a root graph, where interface nodes have no pins.
std::span<const PinDescription> GetNodePins(const NodeDescription& description, const ChildGraphSlot* slot);

// A node's title, as tools show it: the value of its type's title field (a state's name) when it
// has one and it is not empty, or else its type's label. Tools name nodes by their titles, never
// by their ids, which mean nothing to the author.
std::string GetNodeTitle(const Node& node, const NodeDescription& description);
// As above, or the node's type name if its type is not registered.
std::string GetNodeTitle(const NodeRegistry& registry, const Node& node);

// The name of the pin of element index of a pin list: "samples.2" for element 2 of "samples".
std::string MakeListPinName(std::string_view list, std::size_t index);

// How many pins a pin list has on a node: the number of elements of its List field in the
// node's properties, or none if they are not of the node's type.
std::size_t GetListPinCount(const NodeDescription& description, const PinDescription& list, const std::any& properties);

// The description of a node's pin with the given name, as links name pins: one of GetNodePins,
// or, for the pin of an element of a pin list ("samples.2"), the pin list's, if the node's list
// has that element. Null if the node has no such pin.
const PinDescription* FindNodePin(const NodeDescription& description, const ChildGraphSlot* slot, const std::any& properties, std::string_view name);

// Removes element index of the List field named field from a node's properties. If a pin list
// has its inputs for the field, the links into the element's pin are removed, and those into the
// pins of the elements after it are renamed to follow their elements down by one. Returns
// whether there was such an element to remove.
bool RemoveListElement(Graph& graph, const NodeRegistry& registry, NodeId node, std::string_view field, std::size_t index);

// Adds a node of a registered type to graph, with default properties, and with an empty child
// graph for each of its type's child graph slots. A child graph whose slot declares an interface
// starts with its graph.interfaceInput and graph.interfaceOutput nodes. Returns the new node's id.
//
// The type must be registered. Whether it is allowed in the graph's kind is not checked here;
// the editor offers only the types that are, and validation reports any others.
NodeId CreateNode(Graph& graph, const NodeRegistry& registry, std::string_view type);

// Adds a link to graph, with default link properties if the graph's kind declares any. Returns
// whether it was added (see Graph::AddLink).
bool CreateLink(Graph& graph, const NodeRegistry& registry, PinRef from, PinRef to);

// A description of a graph input's default value as a field, so that the code written for fields
// (serialization, the editor's field widgets) handles it too. The field's object is the
// graph input's defaultValue: pass &input.defaultValue (a std::any*) to its Get functions.
// Limits and unit come from the graph input, and are views of its strings, so the description is
// only valid while the graph input is unchanged.
//
// The field has the pin type's hint, so that a clip input's default is chosen as an asset.
//
// Returns nothing if the graph input's type has no FieldType, is an Enum, or its default value
// does not hold the FieldType's C++ type.
std::optional<FieldDescription> MakeGraphInputField(const NodeRegistry& registry, const GraphInput& input);

// A graph input of the given registered pin type, with the default value of the pin type's
// FieldType (zero, false, empty), or none if it has no FieldType. Enum pin types have no default
// either, since the enum is unknown.
GraphInput CreateGraphInput(const NodeRegistry& registry, std::string name, std::string_view type);

}
