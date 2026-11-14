#include "PikzelImGui/GraphEditor.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/GraphAlgorithms.h"
#include "Pikzel/Graph/GraphValidation.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Renderer/Color.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_node_editor.h>
#include <imgui_stdlib.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <any>
#include <array>
#include <cctype>
#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <string_view>
#include <unordered_map>

namespace ed = ax::NodeEditor;

namespace Pikzel {

namespace {

// imgui-node-editor ids
// ---------------------
// imgui-node-editor identifies nodes, pins and links by pointer-sized numbers, unique within one
// editor context. Node ids are the graph's own. A pin's id packs its node's id with the pin's
// index among the node's pins as drawn, so it is worked out again every frame rather than
// stored, and turned back into a node and pin name when imgui-node-editor reports one. Link ids
// are handed out by the canvas (see Canvas::GetLinkId). None of them is ever saved.
constexpr int s_PinIndexBits = 16;

// The ImGui drag and drop payload of a graph input dragged from the inputs list to the canvas.
constexpr const char* s_InputPayloadType = "PKZL_GRAPH_INPUT";


ed::NodeId ToEditorId(const NodeId id) {
   return ed::NodeId(static_cast<uintptr_t>(id));
}


NodeId FromEditorId(const ed::NodeId id) {
   return static_cast<NodeId>(id.Get());
}


ed::PinId MakePinId(const NodeId node, const std::size_t index) {
   return ed::PinId((static_cast<uintptr_t>(node) << s_PinIndexBits) | (index + 1));
}


std::pair<NodeId, std::size_t> SplitPinId(const ed::PinId id) {
   const uintptr_t value = id.Get();
   return {static_cast<NodeId>(value >> s_PinIndexBits), (value & ((uintptr_t(1) << s_PinIndexBits) - 1)) - 1};
}


// Node positions are saved in logical pixels, like every other size in the user interface, so
// a graph laid out on one display looks the same on a display with another scale. The canvas
// works in pixels at zoom 1.
ImVec2 ToCanvas(const std::array<float, 2>& position) {
   return {position[0] * GetUiScale(), position[1] * GetUiScale()};
}


std::array<float, 2> FromCanvas(const ImVec2& position) {
   return {position.x / GetUiScale(), position.y / GetUiScale()};
}


bool IsInterfaceNode(const Node& node) {
   return node.type == InterfaceInputNodeType || node.type == InterfaceOutputNodeType;
}


const NodeDescription* FindDescription(const NodeRegistry& registry, const Node& node) {
   return node.unknownData ? nullptr : registry.FindNode(node.type);
}


// A pin as drawn on a node. For a pin list, there is one per element, each with the list's
// description but a name and label of its own.
struct DrawnPin {
   PinDescription description;
   // The pin's name, as links name it.
   std::string name;
   std::string label;
   // For an element of a pin list: its index.
   std::optional<std::size_t> element;
};


// The pins a node is drawn with. A registered node has its description's pins (GetNodePins),
// with a pin list's expanded into a pin for each element of its list. A node that is not
// registered, or could not be read, has no description, so it is drawn with a pin for each pin
// name its links use: its links stay visible, and are saved unchanged, even though nothing is
// known about them.
std::vector<DrawnPin> GetDrawnPins(const Graph& graph, const Node& node, const ChildGraphSlot* slot, const NodeRegistry& registry) {
   std::vector<DrawnPin> pins;
   if (const NodeDescription* description = FindDescription(registry, node)) {
      for (const PinDescription& pin : GetNodePins(*description, slot)) {
         if (!pin.listField) {
            pins.push_back({.description = pin, .name = std::string(pin.name), .label = pin.label});
            continue;
         }
         for (std::size_t i = 0; i < GetListPinCount(*description, pin, node.properties); ++i) {
            pins.push_back({.description = pin, .name = MakeListPinName(pin.name, i), .label = std::format("{} {}", pin.label, i), .element = i});
         }
      }
      return pins;
   }
   const auto addPin = [&pins](const std::string& name, const PinDirection direction) {
      if (std::ranges::none_of(pins, [&](const DrawnPin& pin) {
             return pin.name == name && pin.description.direction == direction;
          })) {
         pins.push_back({.description = {.direction = direction}, .name = name, .label = name});
      }
   };
   for (const Link& link : graph.GetLinks()) {
      if (link.to.node == node.id) {
         addPin(link.to.pin, PinDirection::Input);
      }
      if (link.from.node == node.id) {
         addPin(link.from.pin, PinDirection::Output);
      }
   }
   return pins;
}


std::optional<std::size_t> FindPinIndex(const std::span<const DrawnPin> pins, const std::string_view name) {
   const auto pin = std::ranges::find(pins, name, &DrawnPin::name);
   return pin != pins.end() ? std::optional(static_cast<std::size_t>(pin - pins.begin())) : std::nullopt;
}


// A registered color, which is linear RGB, as ImGui takes colors: sRGB.
ImVec4 ToImGuiColor(const std::array<float, 3>& linear) {
   return {LinearToSrgb(linear[0]), LinearToSrgb(linear[1]), LinearToSrgb(linear[2]), 1.0f};
}


// A color for each pin type, so that which pins fit together can be seen at a glance. The color
// the type was registered with, if any, or else one worked out from the type's name, so that a
// domain's types get colors without registering any.
ImVec4 GetPinTypeColor(const NodeRegistry& registry, const std::string_view type) {
   if (type.empty()) {
      return Theme::TextMuted;
   }
   if (const PinTypeDescription* description = registry.FindPinType(type); description != nullptr && description->color) {
      return ToImGuiColor(*description->color);
   }
   const std::size_t hash = std::hash<std::string_view>{}(type);
   ImVec4 color(0.0f, 0.0f, 0.0f, 1.0f);
   ImGui::ColorConvertHSVtoRGB(static_cast<float>(hash % 360) / 360.0f, 0.55f, 0.9f, color.x, color.y, color.z);
   return color;
}


// A node's title: the value of its type's title field (a state's name) when it has one and it is
// not empty, or else its type's label.
std::string GetNodeTitle(const Node& node, const NodeDescription& description) {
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


// The color of a node's title bar: the color its type was registered with, normally that of the
// pin type it is about, or else one shared by the nodes of its category, worked out from the
// category's name as pin colors are from their type's. Either is made darker and less saturated,
// so that the white title reads on it and the bars do not compete with the pins. A registered
// color keeps its brightness relative to others, so that a white and a light grey give two
// greys. The built-in nodes that bring values into a graph, and take them out, have colors of
// their own, as does a node whose type is not known.
ImVec4 GetNodeHeaderColor(const Node& node, const NodeDescription* description) {
   if (description == nullptr) {
      return Theme::NodeHeaderUnknown;
   }
   if (node.type == GraphInputNodeType || node.type == InterfaceInputNodeType) {
      return Theme::NodeHeaderInput;
   }
   if (node.type == InterfaceOutputNodeType) {
      return Theme::NodeHeaderOutput;
   }
   if (description->color) {
      const ImVec4 bright = ToImGuiColor(*description->color);
      float hue = 0.0f;
      float saturation = 0.0f;
      float value = 0.0f;
      ImGui::ColorConvertRGBtoHSV(bright.x, bright.y, bright.z, hue, saturation, value);
      ImVec4 color(0.0f, 0.0f, 0.0f, 1.0f);
      ImGui::ColorConvertHSVtoRGB(hue, std::min(saturation, 0.55f), value * 0.42f, color.x, color.y, color.z);
      return color;
   }
   if (description->category.empty()) {
      return Theme::NodeHeader;
   }
   const std::size_t hash = std::hash<std::string_view>{}(description->category);
   ImVec4 color(0.0f, 0.0f, 0.0f, 1.0f);
   ImGui::ColorConvertHSVtoRGB(static_cast<float>(hash % 360) / 360.0f, 0.45f, 0.42f, color.x, color.y, color.z);
   return color;
}


// A pin's icon: a circle, filled when the pin is linked, with a small arrowhead pointing right,
// the way values flow, from outputs on the right of a node to inputs on the left of the next.
// Every pin row is as tall as an inline value's frame, with its label aligned to the frame's text
// (AlignTextToFramePadding), whether or not it has a value. Rows are then the same height in
// both columns, so inputs and outputs line up across the node. The icon is as tall as the row,
// with the circle centred, which centres it on the label.
void DrawPinIcon(const ImVec4& color, const bool isLinked) {
   const float size = ImGui::GetTextLineHeight();
   const float height = ImGui::GetFrameHeight();
   const float width = size * 1.25f;
   ImGui::Dummy(ImVec2(width, height));
   const ImVec2 min = ImGui::GetItemRectMin();
   const ImVec2 center(min.x + size * 0.5f, min.y + height * 0.5f);
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   const ImU32 color32 = ImGui::GetColorU32(color);
   const float radius = size * 0.3f;
   if (isLinked) {
      drawList.AddCircleFilled(center, radius, color32);
   } else {
      drawList.AddCircle(center, radius, color32, 0, 1.5_lp);
   }
   const float arrowLeft = center.x + radius + size * 0.12f;
   const float arrowHalfHeight = size * 0.18f;
   drawList.AddTriangleFilled(ImVec2(arrowLeft, center.y - arrowHalfHeight), ImVec2(min.x + width, center.y), ImVec2(arrowLeft, center.y + arrowHalfHeight), color32);
}


bool ContainsCaseless(const std::string_view text, const std::string_view search) {
   const auto match = std::ranges::search(text, search, [](const char a, const char b) {
      return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
   });
   return search.empty() || !match.empty();
}


bool IsJointField(const FieldDescription& field) {
   return field.type == FieldType::String && field.settings.hint == FieldHint::Joint;
}


// The joints, for one to be chosen: as the skeleton's tree, each indented by its depth, or, while
// something is typed into the search box, the joints whose names contain it. "None" comes first,
// for fields that may be left empty. Enter chooses the first joint listed. Returns the name
// chosen, empty for None.
std::optional<std::string> DrawJointList(const std::span<const GraphEditorJoint> joints, std::string& search, const std::string& current) {
   if (ImGui::IsWindowAppearing()) {
      search.clear();
      ImGui::SetKeyboardFocusHere();
   }
   ImGui::SetNextItemWidth(-FLT_MIN);
   const bool isEntered = ImGui::InputTextWithHint("##Search", "Search joints", &search, ImGuiInputTextFlags_EnterReturnsTrue);

   std::optional<std::string> chosen;
   const GraphEditorJoint* first = nullptr;
   const float rowHeight = ImGui::GetTextLineHeightWithSpacing();
   const float height = std::min(static_cast<float>(joints.size() + 1) * rowHeight + ImGui::GetStyle().WindowPadding.y * 2.0f, 320.0_lp);
   if (ImGui::BeginChild("Joints", ImVec2(240.0_lp, height))) {
      if (search.empty() && ImGui::Selectable("None", current.empty())) {
         chosen = std::string();
      }
      const float indent = ImGui::GetStyle().IndentSpacing * 0.5f;
      for (std::size_t i = 0; i < joints.size(); ++i) {
         const GraphEditorJoint& joint = joints[i];
         if (!search.empty() && !ContainsCaseless(joint.name, search)) {
            continue;
         }
         if (first == nullptr) {
            first = &joint;
         }
         const ScopedId jointId(static_cast<int>(i));
         if (search.empty()) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + indent * static_cast<float>(joint.depth));
         }
         const bool isCurrent = joint.name == current;
         if (ImGui::Selectable(joint.name.c_str(), isCurrent)) {
            chosen = joint.name;
         }
         if (isCurrent && ImGui::IsWindowAppearing()) {
            ImGui::SetScrollHereY();
         }
      }
   }
   ImGui::EndChild();
   if (isEntered && first != nullptr) {
      chosen = first->name;
   }
   return chosen;
}


std::string ToLinkKey(const PinRef& from, const PinRef& to) {
   return std::format("{}:{}>{}:{}", from.node, from.pin, to.node, to.pin);
}


// A compact widget for a value drawn on a node: an input's value while it is not linked, or a
// property. Nodes have little room, so these are narrower and plainer than the property rows of
// FieldWidgets.h: a vector is three narrow numbers, and types that need more room or a popup
// (colors, rotations, assets) are edited in the properties instead. imgui-node-editor cannot show tables or popups inside nodes, so
// enums are shown, not chosen, here too.
EditResult DrawInlineField(const FieldDescription& field, void* object) {
   const ScopedId id(field.name.data());
   const ScopedDisabled disabled(!field.settings.isEditable);
   const float width = 70_lp;
   const auto itemResult = [](const bool isChanged) {
      return EditResult{.isChanged = isChanged, .isStarted = ImGui::IsItemActivated(), .isFinished = ImGui::IsItemDeactivatedAfterEdit()};
   };
   const auto instantResult = [](const bool isChanged) {
      return EditResult{.isChanged = isChanged, .isStarted = isChanged, .isFinished = isChanged};
   };
   const FieldSettings& settings = field.settings;
   const float speed = settings.speed > 0.0f ? settings.speed : 0.01f;
   const std::string format = settings.unit.empty() ? std::string("%.3f") : std::format("%.3f {}", settings.unit);
   // Clamp typed values only when the field has limits. AlwaysClamp includes ClampZeroRange, so
   // with no limits (min == max == 0) it would clamp every value to zero.
   const ImGuiSliderFlags sliderFlags = settings.min < settings.max ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;

   switch (field.type) {
      case FieldType::Float: {
         ImGui::SetNextItemWidth(width);
         return itemResult(ImGui::DragFloat("##Value", &field.Get<float>(object), speed, settings.min, settings.max, format.c_str(), sliderFlags));
      }
      case FieldType::Uint32: {
         ImGui::SetNextItemWidth(width);
         return itemResult(ImGui::DragScalar("##Value", ImGuiDataType_U32, &field.Get<uint32_t>(object), 0.1f));
      }
      case FieldType::Bool:
         return instantResult(ImGui::Checkbox("##Value", &field.Get<bool>(object)));
      case FieldType::String: {
         ImGui::SetNextItemWidth(width * 1.5f);
         return itemResult(ImGui::InputText("##Value", &field.Get<std::string>(object)));
      }
      case FieldType::OptionalFloat: {
         std::optional<float>& value = field.Get<std::optional<float>>(object);
         bool isSet = value.has_value();
         EditResult result = instantResult(ImGui::Checkbox("##IsSet", &isSet));
         if (result) {
            value = isSet ? std::optional(settings.min) : std::nullopt;
         }
         if (value) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(width);
            result |= itemResult(ImGui::DragFloat("##Value", &*value, speed, settings.min, settings.max, format.c_str()));
         }
         return result;
      }
      case FieldType::Float3:
      case FieldType::Vector3: {
         if (settings.hint == FieldHint::Color) {
            break;
         }
         const bool isVector = field.type == FieldType::Vector3;
         std::array<float, 3> value{};
         if (isVector) {
            rtm::vector_store3(field.Get<rtm::vector4f>(object), value.data());
         } else {
            value = field.Get<std::array<float, 3>>(object);
         }
         // The properties panel's widget, with its colored X, Y and Z buttons, at a width that
         // leaves each number about as wide as a Float's.
         ImGui::PushItemWidth(width * 2.0f + 3.0f * ImGui::GetFrameHeight());
         const EditResult result = Widgets::Vec3Value(value, 0.0f, {.speed = speed, .min = settings.min, .max = settings.max});
         ImGui::PopItemWidth();
         if (result.isChanged) {
            if (isVector) {
               field.Get<rtm::vector4f>(object) = rtm::vector_load3(value.data());
            } else {
               field.Get<std::array<float, 3>>(object) = value;
            }
         }
         return result;
      }
      case FieldType::Enum:
         ImGui::TextUnformatted(field.GetEnumName(field.GetEnum(object)).data());
         return {};
      default:
         break;
   }
   ImGui::TextDisabled("(in properties)");
   return {};
}


GraphEditResult MakeValueEdit(const EditResult& edit, std::vector<NodeId> node, const FieldDescription& field) {
   GraphEditResult result;
   if (edit.isChanged) {
      result.change = GraphChange::Values;
      result.node = std::move(node);
      result.field = field.name;
   }
   if (edit.isFinished) {
      result.finishedEdit = std::format("Edit {}", field.label);
   }
   return result;
}


GraphEditResult MakeStructureEdit(std::string description) {
   return {.change = GraphChange::Structure, .finishedEdit = std::move(description)};
}


// Renames the graph input that graph input nodes read, in graph and every graph nested in it.
void RenameInputReferences(Graph& graph, const std::string_view from, const std::string& to) {
   for (const Node& constNode : graph.GetNodes()) {
      Node& node = *graph.FindNode(constNode.id);
      if (node.type == GraphInputNodeType && !node.unknownData) {
         if (auto* properties = std::any_cast<GraphInputNode>(&node.properties); properties != nullptr && properties->Input == from) {
            properties->Input = to;
         }
      }
      for (ChildGraph& child : node.children) {
         RenameInputReferences(child.graph, from, to);
      }
   }
}


// The pin types the graph's inputs may have: those that have a value to give a graph input, and
// that the graph's kind can use, and any others the kind names as input types, whose values
// only the host gives (an animation graph's IK targets, entities in the scene) and which so have
// no default.
std::vector<const PinTypeDescription*> GetInputTypes(const Graph& root, const NodeRegistry& registry) {
   const GraphKindDescription* kind = registry.FindGraphKind(root.GetKind());
   std::vector<const PinTypeDescription*> types;
   for (const PinTypeDescription& type : registry.GetPinTypes()) {
      const bool hasValue = type.fieldType && type.fieldType != FieldType::Enum;
      const bool isNamed = kind != nullptr && std::ranges::contains(kind->inputTypes, std::string_view(type.name));
      if ((hasValue && (kind == nullptr || kind->IsInputTypeAllowed(type.name))) || isNamed) {
         types.push_back(&type);
      }
   }
   return types;
}


std::string MakeUniqueInputName(const Graph& graph) {
   for (int i = 1;; ++i) {
      std::string name = i == 1 ? std::string("input") : std::format("input{}", i);
      if (graph.FindInput(name) == nullptr) {
         return name;
      }
   }
}

}


GraphEditResult& GraphEditResult::operator|=(const GraphEditResult& other) {
   // The value changed is kept only while exactly one value has changed: otherwise a host must
   // treat the change as a change to anything.
   if (other.change > change) {
      node = other.node;
      field = other.field;
   } else if (other.change == change && change == GraphChange::Values && (node != other.node || field != other.field)) {
      node.clear();
      field.clear();
   }
   change = std::max(change, other.change);
   if (change != GraphChange::Values) {
      node.clear();
      field.clear();
   }
   if (finishedEdit.empty()) {
      finishedEdit = other.finishedEdit;
   }
   return *this;
}


struct GraphEditor::Canvas {
   ed::EditorContext* context = nullptr;
   // Where each node was last put, or reported moved to, so that a position in the graph's
   // layout that differs (after undo, say) can be given to imgui-node-editor.
   std::unordered_map<NodeId, ImVec2> placed;
   // Link ids by link, kept for as long as the canvas, so that a link keeps its id, and its
   // selection, while other links come and go.
   std::unordered_map<std::string, uintptr_t> linkIds;
   uintptr_t nextLinkId = 1;
   // The links drawn this frame, by id, to turn imgui-node-editor's link ids back into links.
   std::unordered_map<uintptr_t, std::pair<PinRef, PinRef>> drawnLinks;
   // What the node or link context menu was opened on.
   NodeId contextNode = NodeId::Invalid;
   ed::LinkId contextLink;

   Canvas() {
      ed::Config config;
      // Positions are saved with the graph, so imgui-node-editor keeps nothing in imgui.ini.
      config.SettingsName = nullptr;
      config.SettingsContent = ed::SettingsContentFlags::None;
      context = ed::CreateEditor(&config);
   }

   ~Canvas() {
      ed::DestroyEditor(context);
   }

   Canvas(const Canvas&) = delete;
   Canvas& operator=(const Canvas&) = delete;

   ed::LinkId GetLinkId(const PinRef& from, const PinRef& to) {
      const auto [id, isNew] = linkIds.try_emplace(ToLinkKey(from, to), nextLinkId);
      if (isNew) {
         ++nextLinkId;
      }
      return ed::LinkId(id->second);
   }
};


struct GraphEditor::Palette {
   // Where the new node goes, in canvas coordinates.
   ImVec2 position;
   // The pin a link was dragged from into empty space: the new node is linked to it.
   std::optional<PinRef> pin;
   PinDirection pinDirection = PinDirection::Output;
   std::string pinType;
   std::string search;
   bool isSearchFocused = false;
};


GraphEditor::GraphEditor() = default;
GraphEditor::~GraphEditor() = default;


bool GraphEditor::IsEditing() {
   return ImGui::IsAnyItemActive();
}


GraphEditResult GraphEditor::Draw(const char* id, Graph& root, const NodeRegistry& registry, const std::span<const Diagnostic> diagnostics, const std::span<const NodeDebugState> debug) {
   const ScopedId scopedId(id);
   GraphEditResult result;

   DrawBreadcrumbs(root, registry);
   const ChildGraphSlot* slot = nullptr;
   Graph& graph = FindCurrentGraph(root, registry, slot);
   DrawGraphDiagnostics(diagnostics);

   Canvas& canvas = GetCanvas();
   ed::SetCurrentEditor(canvas.context);
   const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
   const ImVec2 canvasSize = ImGui::GetContentRegionAvail();
   ed::Begin("Canvas", canvasSize);
   if (m_IsCanvasSelectionCleared) {
      ed::ClearSelection();
      m_IsCanvasSelectionCleared = false;
   }

   PlaceNodes(canvas, graph);
   // Nodes are drawn from a copy of the ids, as drawing a node can edit the graph.
   std::vector<NodeId> nodeIds;
   for (const Node& node : graph.GetNodes()) {
      nodeIds.push_back(node.id);
   }
   for (const NodeId nodeId : nodeIds) {
      result |= DrawNode(root, graph, *graph.FindNode(nodeId), slot, registry, diagnostics, FindNodeDebug(debug, nodeId));
   }

   canvas.drawnLinks.clear();
   for (const Link& link : graph.GetLinks()) {
      const Node* from = graph.FindNode(link.from.node);
      const Node* to = graph.FindNode(link.to.node);
      const std::vector<DrawnPin> fromPins = GetDrawnPins(graph, *from, slot, registry);
      const std::vector<DrawnPin> toPins = GetDrawnPins(graph, *to, slot, registry);
      const std::optional<std::size_t> fromIndex = FindPinIndex(fromPins, link.from.pin);
      const std::optional<std::size_t> toIndex = FindPinIndex(toPins, link.to.pin);
      // A link to a pin its node does not have (renamed in a newer version, say) cannot be
      // drawn; validation reports it.
      if (!fromIndex || !toIndex) {
         continue;
      }
      const ed::LinkId linkId = canvas.GetLinkId(link.from, link.to);
      canvas.drawnLinks[linkId.Get()] = {link.from, link.to};
      ImVec4 color = GetPinTypeColor(registry, ResolvePinType(root, *from, fromPins[*fromIndex].description));
      float thickness = 2.0f;
      // A link carries what its node contributes: thin and dim for a little, thick for all of it.
      if (const NodeDebugState* fromDebug = FindNodeDebug(debug, from->id); fromDebug != nullptr && fromDebug->weight) {
         const float weight = std::clamp(*fromDebug->weight, 0.0f, 1.0f);
         thickness = 1.0f + 7.0f * weight;
         color.w *= 0.2f + 0.8f * weight;
      }
      ed::Link(linkId, MakePinId(from->id, *fromIndex), MakePinId(to->id, *toIndex), color, thickness);
   }

   result |= HandleCreate(root, graph, slot, registry);
   result |= HandleDelete(graph);
   result |= HandleEdits(graph);

   // Double-clicking a node with child graphs opens its first. The path changes from the next
   // frame, as this frame's graph is still being drawn.
   std::optional<PathStep> openRequest;
   if (const ed::NodeId clicked = ed::GetDoubleClickedNode()) {
      if (const Node* node = graph.FindNode(FromEditorId(clicked)); node != nullptr && !node->children.empty()) {
         openRequest = PathStep{.node = node->id, .slot = node->children.front().slot};
      }
   }

   result |= DrawPopups(root, graph, slot, registry);
   DrawHoveredTooltip(graph, registry, diagnostics);

   m_SelectedNodes.clear();
   m_SelectedLinks.clear();
   if (const int count = ed::GetSelectedObjectCount(); count > 0) {
      std::vector<ed::NodeId> nodes(static_cast<std::size_t>(count));
      nodes.resize(static_cast<std::size_t>(ed::GetSelectedNodes(nodes.data(), count)));
      for (const ed::NodeId node : nodes) {
         m_SelectedNodes.push_back(FromEditorId(node));
      }
      std::vector<ed::LinkId> links(static_cast<std::size_t>(count));
      links.resize(static_cast<std::size_t>(ed::GetSelectedLinks(links.data(), count)));
      for (const ed::LinkId link : links) {
         if (const auto drawn = canvas.drawnLinks.find(link.Get()); drawn != canvas.drawnLinks.end()) {
            m_SelectedLinks.push_back(drawn->second);
         }
      }
   }
   // Selecting on the canvas replaces a selected graph input.
   if (!m_SelectedNodes.empty() || !m_SelectedLinks.empty()) {
      m_SelectedInput.clear();
   }

   ed::End();
   result |= HandleInputDrop(root, graph, registry, canvasMin, ImVec2(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y));
   ed::SetCurrentEditor(nullptr);

   if (openRequest) {
      m_Path.push_back(std::move(*openRequest));
   }
   return result;
}


Graph& GraphEditor::FindCurrentGraph(Graph& root, const NodeRegistry& registry, const ChildGraphSlot*& slot) {
   Graph* graph = &root;
   slot = nullptr;
   for (std::size_t i = 0; i < m_Path.size(); ++i) {
      Node* node = graph->FindNode(m_Path[i].node);
      Graph* child = node != nullptr ? node->FindChild(m_Path[i].slot) : nullptr;
      if (child == nullptr) {
         // The node, or its child graph, is gone (undone, say): show the graph that owned it.
         m_Path.resize(i);
         break;
      }
      const NodeDescription* description = FindDescription(registry, *node);
      slot = description != nullptr ? description->FindChildGraph(m_Path[i].slot) : nullptr;
      graph = child;
   }
   return *graph;
}


std::string GraphEditor::GetCanvasKey() const {
   std::string key;
   for (const PathStep& step : m_Path) {
      key += std::format("{}/{}/", step.node, step.slot);
   }
   return key;
}


// Each graph of the hierarchy has its own imgui-node-editor context, so that each keeps its own
// view (pan and zoom) and selection, and node ids, which are only unique within one graph, never
// meet in one context.
GraphEditor::Canvas& GraphEditor::GetCanvas() {
   std::unique_ptr<Canvas>& canvas = m_Canvases[GetCanvasKey()];
   if (!canvas) {
      canvas = std::make_unique<Canvas>();
   }
   return *canvas;
}


void GraphEditor::DrawBreadcrumbs(Graph& root, const NodeRegistry& registry) {
   if (m_Path.empty()) {
      return;
   }
   std::optional<std::size_t> depth;
   if (ImGui::SmallButton("Graph")) {
      depth = 0;
   }
   const Graph* graph = &root;
   for (std::size_t i = 0; i < m_Path.size() && graph != nullptr; ++i) {
      const Node* node = graph->FindNode(m_Path[i].node);
      if (node == nullptr) {
         break;
      }
      const NodeDescription* description = FindDescription(registry, *node);
      const std::string label = std::format("{} {} ({})", description != nullptr ? std::string_view(description->label) : std::string_view(node->type), node->id, m_Path[i].slot);
      ImGui::SameLine();
      ImGui::TextDisabled(">");
      ImGui::SameLine();
      const ScopedId id(static_cast<int>(i));
      if (i + 1 < m_Path.size()) {
         if (ImGui::SmallButton(label.c_str())) {
            depth = i + 1;
         }
      } else {
         ImGui::TextUnformatted(label.c_str());
      }
      graph = node->FindChild(m_Path[i].slot);
   }
   if (depth) {
      m_Path.resize(*depth);
   }
}


// Diagnostics about the shown graph as a whole, rather than one of its nodes, above it.
void GraphEditor::DrawGraphDiagnostics(const std::span<const Diagnostic> diagnostics) const {
   std::vector<NodeId> path;
   for (const PathStep& step : m_Path) {
      path.push_back(step.node);
   }
   for (const Diagnostic& diagnostic : diagnostics) {
      if (diagnostic.path == path) {
         const ScopedColor color(ImGuiCol_Text, diagnostic.severity == DiagnosticSeverity::Error ? Theme::Error : Theme::Warning);
         ImGui::TextWrapped("%s", diagnostic.message.c_str());
      }
   }
}


// Gives imgui-node-editor the position of every node whose position in the graph's layout it
// does not have yet: new nodes, and nodes whose position changed by other means than dragging,
// such as undo. A node with no position in the layout is placed in a column on the left, and
// gets one in the layout once it is moved.
void GraphEditor::PlaceNodes(Canvas& canvas, Graph& graph) {
   std::erase_if(canvas.placed, [&graph](const auto& entry) {
      return graph.FindNode(entry.first) == nullptr;
   });
   float unplacedY = 0.0f;
   for (const Node& node : graph.GetNodes()) {
      const auto placed = canvas.placed.find(node.id);
      if (const auto position = graph.GetLayout().positions.find(node.id); position != graph.GetLayout().positions.end()) {
         const ImVec2 wanted = ToCanvas(position->second);
         if (placed == canvas.placed.end() || placed->second.x != wanted.x || placed->second.y != wanted.y) {
            ed::SetNodePosition(ToEditorId(node.id), wanted);
            canvas.placed[node.id] = wanted;
         }
      } else if (placed == canvas.placed.end()) {
         const ImVec2 wanted = ToCanvas({-250.0f, unplacedY});
         unplacedY += 120.0f;
         ed::SetNodePosition(ToEditorId(node.id), wanted);
         canvas.placed[node.id] = wanted;
      }
   }
}


std::vector<NodeId> GraphEditor::MakeNodePath(const NodeId node) const {
   std::vector<NodeId> path;
   for (const PathStep& step : m_Path) {
      path.push_back(step.node);
   }
   path.push_back(node);
   return path;
}


// The diagnostics about a node, and about anything inside its child graphs, which the node is
// the only place to show while its child graph is not open.
const NodeDebugState* GraphEditor::FindNodeDebug(const std::span<const NodeDebugState> debug, const NodeId node) const {
   if (debug.empty()) {
      return nullptr;
   }
   const std::vector<NodeId> path = MakeNodePath(node);
   const auto found = std::ranges::find(debug, path, &NodeDebugState::node);
   return found != debug.end() ? &*found : nullptr;
}


std::vector<const Diagnostic*> GraphEditor::FindNodeDiagnostics(const std::span<const Diagnostic> diagnostics, const NodeId node) const {
   const std::vector<NodeId> path = MakeNodePath(node);
   std::vector<const Diagnostic*> found;
   for (const Diagnostic& diagnostic : diagnostics) {
      if (diagnostic.path.size() >= path.size() && std::ranges::equal(path, std::span(diagnostic.path).first(path.size()))) {
         found.push_back(&diagnostic);
      }
   }
   return found;
}


// A node is drawn as its label on a colored title bar, then its inputs on the left and outputs on the right, each
// input with its value beside it while it is not linked, then its other properties. A node with
// problems has a border in the color of the worst. A running graph's live state, if the host gives
// it, goes below the title, and a node not in use is drawn faded.
GraphEditResult GraphEditor::DrawNode(Graph& root, Graph& graph, Node& node, const ChildGraphSlot* slot, const NodeRegistry& registry, const std::span<const Diagnostic> diagnostics, const NodeDebugState* debug) {
   GraphEditResult result;
   const NodeDescription* description = FindDescription(registry, node);
   const std::vector<const Diagnostic*> nodeDiagnostics = FindNodeDiagnostics(diagnostics, node.id);
   const bool hasError = std::ranges::any_of(nodeDiagnostics, [](const Diagnostic* diagnostic) {
      return diagnostic->severity == DiagnosticSeverity::Error;
   });
   int pushedColors = 0;
   if (!nodeDiagnostics.empty()) {
      ed::PushStyleColor(ed::StyleColor_NodeBorder, hasError ? Theme::Error : Theme::Warning);
      ++pushedColors;
   }

   // Faded rather than hidden, so that the node can still be edited.
   const bool isUnused = debug != nullptr && debug->weight && !(*debug->weight > 0.0f);
   if (isUnused) {
      ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ImGui::GetStyle().Alpha * 0.4f);
   }

   ed::BeginNode(ToEditorId(node.id));
   const ScopedId id(static_cast<int>(node.id));

   // The title, on a colored bar drawn behind it once the node's size is known (below).
   ImGui::BeginGroup();
   if (description != nullptr) {
      ImGui::TextUnformatted(GetNodeTitle(node, *description).c_str());
   } else {
      ImGui::Text("%s (unknown)", node.type.c_str());
   }
   if (!node.children.empty()) {
      ImGui::SameLine();
      ImGui::TextDisabled("[open]");
   }
   ImGui::EndGroup();
   const float headerBottom = ImGui::GetItemRectMax().y + ed::GetStyle().NodePadding.y;
   ImGui::Dummy(ImVec2(0.0f, ed::GetStyle().NodePadding.y));

   if (debug != nullptr) {
      if (!debug->text.empty()) {
         const ScopedColor color(ImGuiCol_Text, Theme::AccentHovered);
         ImGui::TextUnformatted(debug->text.c_str());
      }
      if (debug->progress) {
         const float progress = std::clamp(*debug->progress, 0.0f, 1.0f);
         const std::string overlay = std::format("{:.2f}", progress);
         ImGui::ProgressBar(progress, ImVec2(120.0_lp, ImGui::GetTextLineHeight()), overlay.c_str());
      }
   }

   // A graph input node labels its one output with the name of the graph input it reads, rather
   // than giving the name a row of its own.
   const std::string* graphInputName = nullptr;
   if (node.type == GraphInputNodeType && description != nullptr) {
      graphInputName = &std::any_cast<const GraphInputNode&>(node.properties).Input;
   }

   // Which pins are linked: linked inputs show no value, and linked pins are drawn filled.
   const std::vector<DrawnPin> pins = GetDrawnPins(graph, node, slot, registry);
   const auto isLinked = [&](const DrawnPin& pin) {
      return std::ranges::any_of(graph.GetLinks(), [&](const Link& link) {
         const PinRef& end = pin.description.direction == PinDirection::Input ? link.to : link.from;
         return end.node == node.id && end.pin == pin.name;
      });
   };
   void* properties = description != nullptr ? description->GetProperties(node.properties) : nullptr;

   // An element of a pin list is removed once the node is drawn, as its pins are being drawn
   // from the list until then.
   struct ElementRemoval {
      std::string_view field;
      std::size_t index = 0;
   };
   std::optional<ElementRemoval> removal;

   // Properties that are not inputs, drawn under the pins. The graph input node's input is chosen
   // in the properties, from the graph's inputs, and is shown on its output instead. A pin list's
   // elements are shown with their pins.
   const auto isBodyField = [&](const std::size_t index) {
      return node.type != GraphInputNodeType && std::ranges::none_of(description->pins, [index](const PinDescription& pin) {
                return pin.field == index || pin.listField == index;
             });
   };

   // Values line up in one column, right of the widest label that has a value beside it, whether
   // an input's (after its pin icon) or a property's. Inputs count whether or not they are linked,
   // so that linking one does not move the others.
   const float itemSpacing = ImGui::GetStyle().ItemSpacing.x;
   const float contentLeft = ImGui::GetCursorScreenPos().x;
   const float pinIconWidth = ImGui::GetTextLineHeight() * 1.25f + itemSpacing;
   float labelsWidth = 0.0f;
   if (description != nullptr && properties != nullptr) {
      for (const DrawnPin& pin : pins) {
         if (pin.description.direction == PinDirection::Input && (pin.description.field || pin.element)) {
            labelsWidth = std::max(labelsWidth, pinIconWidth + ImGui::CalcTextSize(pin.label.c_str()).x);
         }
      }
      for (std::size_t i = 0; i < description->fields.size(); ++i) {
         if (isBodyField(i)) {
            labelsWidth = std::max(labelsWidth, ImGui::CalcTextSize(description->fields[i].label.c_str()).x);
         }
      }
   }
   const float valueLeft = contentLeft + labelsWidth + itemSpacing;
   const auto moveToValueColumn = [&] {
      ImGui::SameLine();
      ImGui::SetCursorScreenPos(ImVec2(std::max(valueLeft, ImGui::GetCursorScreenPos().x), ImGui::GetCursorScreenPos().y));
   };

   ImGui::BeginGroup();
   for (std::size_t i = 0; i < pins.size(); ++i) {
      const DrawnPin& pin = pins[i];
      if (pin.description.direction != PinDirection::Input) {
         continue;
      }
      const ScopedId pinId(static_cast<int>(i));
      const bool linked = isLinked(pin);
      ImGui::AlignTextToFramePadding();
      ed::BeginPin(MakePinId(node.id, i), ed::PinKind::Input);
      DrawPinIcon(GetPinTypeColor(registry, ResolvePinType(root, node, pin.description)), linked);
      ed::EndPin();
      ImGui::SameLine();
      ImGui::TextUnformatted(pin.label.c_str());
      if (pin.description.field && properties != nullptr && !linked) {
         const FieldDescription& field = description->fields[*pin.description.field];
         moveToValueColumn();
         result |= MakeValueEdit(DrawInlineField(field, properties), MakeNodePath(node.id), field);
      }
      // An element of a pin list has its own fields (a blend space sample's position) drawn
      // beside its pin, whether or not it is linked, and a button to remove it.
      if (pin.element && properties != nullptr) {
         const FieldDescription& list = description->fields[*pin.description.listField];
         void* element = list.GetListElement(properties, *pin.element);
         for (std::size_t f = 0; f < list.elementFields.size(); ++f) {
            const FieldDescription& field = list.elementFields[f];
            if (f == 0) {
               moveToValueColumn();
            } else {
               ImGui::SameLine();
            }
            result |= MakeValueEdit(DrawInlineField(field, element), MakeNodePath(node.id), list);
            // Inline fields have no labels, which a checkbox needs more than a number does.
            ImGui::SetItemTooltip("%s", field.label.c_str());
         }
         ImGui::SameLine();
         if (ImGui::SmallButton("x")) {
            removal = ElementRemoval{.field = list.name, .index = *pin.element};
         }
         ImGui::SetItemTooltip("Remove %s", pin.label.c_str());
      }
   }
   // A button under each pin list to add an element to its end.
   if (description != nullptr && properties != nullptr) {
      for (const PinDescription& pin : GetNodePins(*description, slot)) {
         if (!pin.listField) {
            continue;
         }
         const FieldDescription& list = description->fields[*pin.listField];
         const ScopedId listId(list.name.data());
         if (ImGui::SmallButton(std::format("+ {}", pin.label).c_str())) {
            list.ResizeList(properties, list.GetListSize(properties) + 1);
            result |= MakeStructureEdit(std::format("Add {}", pin.label));
         }
      }
   }
   ImGui::EndGroup();

   ImGui::SameLine(0.0f, 24.0_lp);
   ImGui::BeginGroup();
   for (std::size_t i = 0; i < pins.size(); ++i) {
      const DrawnPin& pin = pins[i];
      if (pin.description.direction != PinDirection::Output) {
         continue;
      }
      ImGui::AlignTextToFramePadding();
      if (graphInputName != nullptr && graphInputName->empty()) {
         ImGui::TextDisabled("(no graph input)");
      } else {
         ImGui::TextUnformatted(graphInputName != nullptr ? graphInputName->c_str() : pin.label.c_str());
      }
      ImGui::SameLine();
      ed::BeginPin(MakePinId(node.id, i), ed::PinKind::Output);
      DrawPinIcon(GetPinTypeColor(registry, ResolvePinType(root, node, pin.description)), isLinked(pin));
      ed::EndPin();
   }
   ImGui::EndGroup();

   if (description != nullptr && properties != nullptr) {
      for (std::size_t i = 0; i < description->fields.size(); ++i) {
         if (!isBodyField(i)) {
            continue;
         }
         const FieldDescription& field = description->fields[i];
         ImGui::AlignTextToFramePadding();
         ImGui::TextUnformatted(field.label.c_str());
         moveToValueColumn();
         // A joint is chosen from a list, in a popup drawn once the node editor is suspended
         // (DrawJointPicker), as no popup can be shown inside a node.
         if (IsJointField(field) && !m_Joints.empty()) {
            const ScopedId fieldId(field.name.data());
            const std::string& joint = field.Get<std::string>(properties);
            const bool isKnown = joint.empty() || IsKnownJoint(joint);
            {
               const ScopedColor color(ImGuiCol_Text, isKnown ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::Warning);
               const ScopedStyle align(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.0f, 0.5f));
               if (ImGui::Button(joint.empty() ? "None" : joint.c_str(), ImVec2(140.0_lp, 0.0f))) {
                  m_JointPick = JointPick{.node = node.id, .field = std::string(field.name)};
                  m_IsJointPickerOpening = true;
               }
            }
            if (!isKnown) {
               ImGui::SetItemTooltip("The graph's skeleton has no joint named '%s'", joint.c_str());
            }
            continue;
         }
         result |= MakeValueEdit(DrawInlineField(field, properties), MakeNodePath(node.id), field);
      }
   }

   ed::EndNode();
   ed::PopStyleColor(pushedColors);

   // The title bar spans the node's full width, which is known only once the node has ended. It
   // is drawn on the node's background draw list, above its background and below its border and
   // contents, and inset by half the border so that the border is drawn over its edge.
   if (ImDrawList* drawList = ed::GetNodeBackgroundDrawList(ToEditorId(node.id))) {
      const ed::Style& style = ed::GetStyle();
      const ImVec2 nodeMin = ed::GetNodePosition(ToEditorId(node.id));
      const ImVec2 nodeSize = ed::GetNodeSize(ToEditorId(node.id));
      const float inset = style.NodeBorderWidth * 0.5f;
      const ImVec2 headerMin(nodeMin.x + inset, nodeMin.y + inset);
      const ImVec2 headerMax(nodeMin.x + nodeSize.x - inset, headerBottom);
      drawList->AddRectFilled(headerMin, headerMax, ImGui::GetColorU32(GetNodeHeaderColor(node, description)), style.NodeRounding, ImDrawFlags_RoundTop);
   }
   if (isUnused) {
      ImGui::PopStyleVar();
   }
   if (removal) {
      if (RemoveListElement(graph, registry, node.id, removal->field, removal->index)) {
         result |= MakeStructureEdit("Remove Element");
      }
   }
   return result;
}


// Dragging from a pin to another asks whether the link may be made, with the same rules as
// validation (CheckNewLink), and shows why not while the mouse is over a pin that will not do.
// Dragging from a pin into empty space opens the palette to create a node linked to it.
GraphEditResult GraphEditor::HandleCreate(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry) {
   GraphEditResult result;
   const auto resolvePin = [&](const ed::PinId id) -> std::optional<std::pair<PinRef, DrawnPin>> {
      const auto [nodeId, index] = SplitPinId(id);
      const Node* node = graph.FindNode(nodeId);
      if (node == nullptr) {
         return std::nullopt;
      }
      std::vector<DrawnPin> pins = GetDrawnPins(graph, *node, slot, registry);
      if (index >= pins.size()) {
         return std::nullopt;
      }
      return std::pair(PinRef{.node = nodeId, .pin = pins[index].name}, std::move(pins[index]));
   };
   const auto showReason = [](const std::string& text, const ImVec4& color) {
      ed::Suspend();
      ImGui::BeginTooltip();
      ImGui::TextColored(color, "%s", text.c_str());
      ImGui::EndTooltip();
      ed::Resume();
   };

   if (ed::BeginCreate(Theme::Text, 2.0f)) {
      ed::PinId startId;
      ed::PinId endId;
      if (ed::QueryNewLink(&startId, &endId) && startId && endId) {
         auto start = resolvePin(startId);
         auto end = resolvePin(endId);
         if (start && end) {
            // Links can be dragged either way; they always run from the output.
            if (start->second.description.direction == PinDirection::Input) {
               std::swap(start, end);
            }
            std::optional<std::string> reason;
            if (start->second.description.direction == end->second.description.direction) {
               reason = "Links run from an output to an input";
            } else {
               reason = CheckNewLink(root, graph, slot, registry, start->first, end->first);
            }
            if (reason) {
               showReason(*reason, Theme::Error);
               ed::RejectNewItem(Theme::Error, 2.0f);
            } else {
               const bool replaces = !end->second.description.allowsManyLinks && !FindLinksTo(graph, end->first).empty();
               if (replaces) {
                  showReason("Replace the input's link", Theme::Warning);
               }
               if (ed::AcceptNewItem(Theme::AxisY, 3.0f)) {
                  if (replaces) {
                     graph.RemoveLinksTo(end->first);
                  }
                  CreateLink(graph, registry, start->first, end->first);
                  result |= MakeStructureEdit(std::format("Link {} to {}", start->second.label, end->second.label));
               }
            }
         }
      }

      ed::PinId pinId;
      if (ed::QueryNewNode(&pinId) && pinId) {
         if (const auto pin = resolvePin(pinId)) {
            showReason("Create a node", Theme::Text);
            if (ed::AcceptNewItem()) {
               const Node& node = *graph.FindNode(pin->first.node);
               m_Palette = std::make_unique<Palette>(Palette{
                  .position = ImGui::GetMousePos(),
                  .pin = pin->first,
                  .pinDirection = pin->second.description.direction,
                  .pinType = std::string(ResolvePinType(root, node, pin->second.description)),
               });
               ed::Suspend();
               ImGui::OpenPopup("Palette");
               ed::Resume();
            }
         }
      }
      ed::EndCreate();
   }
   return result;
}


// imgui-node-editor deletes the selection when Delete is pressed, and nodes and links chosen
// for deletion from their context menus, and asks about each. The interface nodes of a child
// graph belong to its slot, and are kept.
GraphEditResult GraphEditor::HandleDelete(Graph& graph) {
   GraphEditResult result;
   Canvas& canvas = GetCanvas();
   int deletedCount = 0;
   if (ed::BeginDelete()) {
      // Nodes first: the links of a deleted node are then reported in the same frame, and have
      // already gone from the graph with the node.
      ed::NodeId nodeId;
      while (ed::QueryDeletedNode(&nodeId)) {
         const Node* node = graph.FindNode(FromEditorId(nodeId));
         if (node == nullptr || IsInterfaceNode(*node)) {
            ed::RejectDeletedItem();
         } else if (ed::AcceptDeletedItem()) {
            graph.RemoveNode(node->id);
            ++deletedCount;
         }
      }
      ed::LinkId linkId;
      while (ed::QueryDeletedLink(&linkId)) {
         const auto link = canvas.drawnLinks.find(linkId.Get());
         if (ed::AcceptDeletedItem() && link != canvas.drawnLinks.end() && graph.RemoveLink(link->second.first, link->second.second)) {
            ++deletedCount;
         }
      }
      ed::EndDelete();
   }
   if (deletedCount > 0) {
      result = MakeStructureEdit(deletedCount == 1 ? "Delete" : std::format("Delete {} Items", deletedCount));
   }
   return result;
}


// imgui-node-editor reports a drag of nodes once it ends, with where the nodes ended up, which
// becomes their position in the graph's layout: one undo step per drag, however many frames it
// took.
GraphEditResult GraphEditor::HandleEdits(Graph& graph) {
   GraphEditResult result;
   Canvas& canvas = GetCanvas();
   if (ed::BeginEdits()) {
      ed::Edit edit;
      while (ed::QueryEdit(&edit)) {
         if (edit.Type != ed::EditType::Move) {
            continue;
         }
         for (int i = 0; i < edit.NodeCount; ++i) {
            const NodeId id = FromEditorId(edit.NodesAfter[i].Id);
            if (graph.FindNode(id) != nullptr) {
               const ImVec2 position = edit.NodesAfter[i].Position;
               graph.GetLayout().positions[id] = FromCanvas(position);
               canvas.placed[id] = position;
            }
         }
         result |= {.change = GraphChange::Layout, .finishedEdit = edit.NodeCount == 1 ? "Move Node" : "Move Nodes"};
      }
      ed::EndEdits();
   }
   return result;
}


// Context menus and the palette. imgui-node-editor draws its canvas transformed by the zoom, so
// popups are opened and drawn with the editor suspended, in the window's own coordinates.
GraphEditResult GraphEditor::DrawPopups(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry) {
   GraphEditResult result;
   Canvas& canvas = GetCanvas();
   // In canvas coordinates, as the editor is not suspended yet: where a new node goes.
   const ImVec2 mousePosition = ImGui::GetMousePos();

   ed::Suspend();
   ed::NodeId nodeId;
   if (ed::ShowNodeContextMenu(&nodeId)) {
      canvas.contextNode = FromEditorId(nodeId);
      ImGui::OpenPopup("NodeMenu");
   } else if (ed::ShowLinkContextMenu(&canvas.contextLink)) {
      ImGui::OpenPopup("LinkMenu");
   } else if (ed::ShowBackgroundContextMenu()) {
      m_Palette = std::make_unique<Palette>(Palette{.position = mousePosition});
      ImGui::OpenPopup("Palette");
   }

   if (ImGui::BeginPopup("NodeMenu")) {
      if (const Node* node = graph.FindNode(canvas.contextNode)) {
         for (const ChildGraph& child : node->children) {
            if (ImGui::MenuItem(std::format("Open '{}'", child.slot).c_str())) {
               m_Path.push_back({.node = node->id, .slot = child.slot});
            }
         }
         if (ImGui::MenuItem("Delete", nullptr, false, !IsInterfaceNode(*node))) {
            ed::DeleteNode(ToEditorId(node->id));
         }
      }
      ImGui::EndPopup();
   }
   if (ImGui::BeginPopup("LinkMenu")) {
      if (ImGui::MenuItem("Delete")) {
         ed::DeleteLink(canvas.contextLink);
      }
      ImGui::EndPopup();
   }
   result |= DrawPalette(root, graph, slot, registry);
   result |= DrawJointPicker(graph, registry);
   ed::Resume();
   return result;
}


GraphEditResult GraphEditor::DrawJointPicker(Graph& graph, const NodeRegistry& registry) {
   GraphEditResult result;
   if (m_IsJointPickerOpening) {
      ImGui::OpenPopup("JointPicker");
      m_IsJointPickerOpening = false;
   }
   if (!ImGui::BeginPopup("JointPicker")) {
      m_JointPick.reset();
      return result;
   }
   Node* node = m_JointPick ? graph.FindNode(m_JointPick->node) : nullptr;
   const NodeDescription* description = node != nullptr ? FindDescription(registry, *node) : nullptr;
   const auto field = description != nullptr ? std::ranges::find(description->fields, m_JointPick->field, &FieldDescription::name) : std::vector<FieldDescription>::const_iterator();
   void* properties = description != nullptr ? description->GetProperties(node->properties) : nullptr;
   if (properties == nullptr || field == description->fields.end()) {
      ImGui::CloseCurrentPopup();
   } else if (const std::optional<std::string> chosen = DrawJointList(m_Joints, m_JointSearch, field->Get<std::string>(properties))) {
      field->Get<std::string>(properties) = *chosen;
      result |= MakeValueEdit({.isChanged = true, .isStarted = true, .isFinished = true}, MakeNodePath(node->id), *field);
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
   return result;
}


void GraphEditor::SetJoints(std::vector<GraphEditorJoint> joints) {
   m_Joints = std::move(joints);
}


bool GraphEditor::IsKnownJoint(const std::string_view name) const {
   return std::ranges::contains(m_Joints, name, &GraphEditorJoint::name);
}


EditResult GraphEditor::DrawJointRow(const FieldDescription& field, void* object) {
   std::string& joint = field.Get<std::string>(object);
   Widgets::Row(field.label.c_str());
   ImGui::SetNextItemWidth(-FLT_MIN);
   const bool isKnown = joint.empty() || IsKnownJoint(joint);
   EditResult result;
   bool isOpen = false;
   {
      const ScopedColor color(ImGuiCol_Text, isKnown ? ImGui::GetStyleColorVec4(ImGuiCol_Text) : Theme::Warning);
      isOpen = ImGui::BeginCombo("##Joint", joint.empty() ? "None" : joint.c_str(), ImGuiComboFlags_HeightLargest);
   }
   if (!isKnown && !isOpen) {
      ImGui::SetItemTooltip("The graph's skeleton has no joint named '%s'", joint.c_str());
   }
   if (isOpen) {
      if (const std::optional<std::string> chosen = DrawJointList(m_Joints, m_JointSearch, joint)) {
         joint = *chosen;
         result = {.isChanged = true, .isStarted = true, .isFinished = true};
         ImGui::CloseCurrentPopup();
      }
      ImGui::EndCombo();
   }
   return result;
}


// The node palette: the node types allowed in the graph's kind, by category, filtered by what
// is typed. Opened from a pin, it lists only types with a pin that can be linked to it, and
// links the new node.
GraphEditResult GraphEditor::DrawPalette(Graph& root, Graph& graph, const ChildGraphSlot* slot, const NodeRegistry& registry) {
   GraphEditResult result;
   if (!m_Palette || !ImGui::BeginPopup("Palette")) {
      return result;
   }
   Palette& palette = *m_Palette;
   if (!palette.isSearchFocused) {
      ImGui::SetKeyboardFocusHere();
      palette.isSearchFocused = true;
   }
   ImGui::SetNextItemWidth(220_lp);
   const bool isEntered = ImGui::InputTextWithHint("##Search", "Search", &palette.search, ImGuiInputTextFlags_EnterReturnsTrue);

   // The pin of a candidate type that the palette's pin could be linked to.
   const auto findLinkablePin = [&](const NodeDescription& description) -> const PinDescription* {
      for (const PinDescription& pin : description.pins) {
         if (pin.direction != palette.pinDirection && !pin.type.empty() && pin.type == palette.pinType) {
            return &pin;
         }
      }
      return nullptr;
   };

   std::vector<const NodeDescription*> candidates;
   for (const NodeDescription& description : registry.GetNodes()) {
      if (description.type == InterfaceInputNodeType || description.type == InterfaceOutputNodeType || !description.IsAllowedIn(graph.GetKind())) {
         continue;
      }
      if (!ContainsCaseless(description.label, palette.search) && !ContainsCaseless(description.category, palette.search)) {
         continue;
      }
      if (palette.pin && findLinkablePin(description) == nullptr) {
         continue;
      }
      candidates.push_back(&description);
   }
   std::ranges::stable_sort(candidates, {}, &NodeDescription::category);

   const NodeDescription* chosen = nullptr;
   std::string_view category = "\x01"; // matches no category, so the first heading is drawn
   if (ImGui::BeginChild("Types", ImVec2(220_lp, 260_lp))) {
      for (const NodeDescription* description : candidates) {
         if (description->category != category) {
            category = description->category;
            ImGui::SeparatorText(category.empty() ? "General" : category.data());
         }
         if (ImGui::Selectable(description->label.c_str())) {
            chosen = description;
         }
         if (!description->description.empty()) {
            ImGui::SetItemTooltip("%s", description->description.data());
         }
      }
      if (candidates.empty()) {
         ImGui::TextDisabled("No node types match");
      }
   }
   ImGui::EndChild();
   if (isEntered && !candidates.empty()) {
      chosen = candidates.front();
   }

   if (chosen != nullptr) {
      const NodeId id = CreateNode(graph, registry, chosen->type);
      graph.GetLayout().positions[id] = FromCanvas(palette.position);
      if (palette.pin) {
         if (const PinDescription* pin = findLinkablePin(*chosen)) {
            // A pin list is linked through its first element, if the new node has one.
            const PinRef newPin{.node = id, .pin = pin->listField ? MakeListPinName(pin->name, 0) : std::string(pin->name)};
            const PinRef& from = palette.pinDirection == PinDirection::Output ? *palette.pin : newPin;
            const PinRef& to = palette.pinDirection == PinDirection::Output ? newPin : *palette.pin;
            if (!CheckNewLink(root, graph, slot, registry, from, to)) {
               graph.RemoveLinksTo(to);
               CreateLink(graph, registry, from, to);
            }
         }
      }
      result = MakeStructureEdit(std::format("Add {}", chosen->label));
      ImGui::CloseCurrentPopup();
      m_Palette.reset();
   }
   ImGui::EndPopup();
   return result;
}


// A graph input dragged from the inputs list (DrawInputList) and dropped on the canvas becomes a
// graph input node reading it, where it was dropped. ImGui's drag and drop targets are items,
// and the canvas, drawn by imgui-node-editor, is not one, so its rectangle is made a target of
// its own. This is called after imgui-node-editor has finished with the canvas, in screen
// coordinates, so the drop position is turned into the canvas's with ScreenToCanvas.
GraphEditResult GraphEditor::HandleInputDrop(Graph& root, Graph& graph, const NodeRegistry& registry, const ImVec2& canvasMin, const ImVec2& canvasMax) {
   GraphEditResult result;
   // Only this editor's inputs, and only in graphs that may hold graph input nodes. Anything
   // else is not offered a target at all, so the canvas does not light up for it.
   const ImGuiPayload* dragged = ImGui::GetDragDropPayload();
   if (dragged == nullptr || !dragged->IsDataType(s_InputPayloadType) || *static_cast<const GraphEditor* const*>(dragged->Data) != this) {
      return result;
   }
   const NodeDescription* description = registry.FindNode(GraphInputNodeType);
   if (description == nullptr || !description->IsAllowedIn(graph.GetKind())) {
      return result;
   }
   if (!ImGui::BeginDragDropTargetCustom(ImRect(canvasMin, canvasMax), ImGui::GetID("InputDrop"))) {
      return result;
   }
   if (ImGui::AcceptDragDropPayload(s_InputPayloadType) != nullptr && root.FindInput(m_DraggedInput) != nullptr) {
      const NodeId id = CreateNode(graph, registry, GraphInputNodeType);
      std::any_cast<GraphInputNode&>(graph.FindNode(id)->properties).Input = m_DraggedInput;
      graph.GetLayout().positions[id] = FromCanvas(ed::ScreenToCanvas(ImGui::GetMousePos()));
      result = MakeStructureEdit(std::format("Add Graph Input Node '{}'", m_DraggedInput));
   }
   ImGui::EndDragDropTarget();
   return result;
}


// A node's description, and its problems, while the mouse is over it; a pin's type while it is
// over a pin.
void GraphEditor::DrawHoveredTooltip(const Graph& graph, const NodeRegistry& registry, const std::span<const Diagnostic> diagnostics) {
   if (ImGui::IsAnyItemActive() || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId)) {
      return;
   }
   if (const ed::PinId pinId = ed::GetHoveredPin()) {
      const auto [nodeId, index] = SplitPinId(pinId);
      if (const Node* node = graph.FindNode(nodeId)) {
         const std::vector<DrawnPin> pins = GetDrawnPins(graph, *node, nullptr, registry);
         if (index < pins.size() && !pins[index].description.type.empty()) {
            ed::Suspend();
            ImGui::SetTooltip("%s", std::string(pins[index].description.type).c_str());
            ed::Resume();
         }
      }
      return;
   }
   const ed::NodeId hovered = ed::GetHoveredNode();
   const Node* node = hovered ? graph.FindNode(FromEditorId(hovered)) : nullptr;
   if (node == nullptr) {
      return;
   }
   const NodeDescription* description = FindDescription(registry, *node);
   const std::vector<const Diagnostic*> nodeDiagnostics = FindNodeDiagnostics(diagnostics, node->id);
   const bool hasDescription = description != nullptr && !description->description.empty();
   if (!hasDescription && nodeDiagnostics.empty() && node->children.empty()) {
      return;
   }
   const std::size_t depth = MakeNodePath(node->id).size();
   ed::Suspend();
   if (ImGui::BeginTooltip()) {
      ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
      if (hasDescription) {
         ImGui::TextUnformatted(description->description.data(), description->description.data() + description->description.size());
      }
      if (!node->children.empty()) {
         ImGui::TextDisabled("Double-click to open its graph.");
      }
      for (const Diagnostic* diagnostic : nodeDiagnostics) {
         const ScopedColor color(ImGuiCol_Text, diagnostic->severity == DiagnosticSeverity::Error ? Theme::Error : Theme::Warning);
         const char* where = diagnostic->path.size() > depth ? "Inside: " : "";
         if (diagnostic->pin.empty()) {
            ImGui::Text("%s%s", where, diagnostic->message.c_str());
         } else {
            ImGui::Text("%s'%s': %s", where, diagnostic->pin.c_str(), diagnostic->message.c_str());
         }
      }
      ImGui::PopTextWrapPos();
      ImGui::EndTooltip();
   }
   ed::Resume();
}


GraphEditResult GraphEditor::DrawProperties(Graph& root, const NodeRegistry& registry, const AssetDatabase* assets) {
   if (GraphInput* input = m_SelectedInput.empty() ? nullptr : root.FindInput(m_SelectedInput)) {
      return DrawInputProperties(root, *input, registry, assets);
   }
   const ChildGraphSlot* slot = nullptr;
   Graph& graph = FindCurrentGraph(root, registry, slot);
   if (m_SelectedNodes.size() == 1) {
      if (Node* node = graph.FindNode(m_SelectedNodes.front())) {
         return DrawNodeProperties(root, graph, *node, registry, assets);
      }
   } else if (m_SelectedNodes.empty() && m_SelectedLinks.size() == 1) {
      if (Link* link = graph.FindLink(m_SelectedLinks.front().first, m_SelectedLinks.front().second)) {
         return DrawLinkProperties(root, graph, *link, registry);
      }
   } else if (m_SelectedNodes.empty() && m_SelectedLinks.empty()) {
      return DrawGraphProperties(root, registry, assets);
   } else {
      ImGui::TextDisabled("%zu items selected", m_SelectedNodes.size() + m_SelectedLinks.size());
   }
   return {};
}


// With nothing selected, the root graph's own properties, if its kind declares any, such as the
// skeleton an animation graph is authored against. A graph without them yet (see
// Graph::GetProperties) is given its kind's defaults to edit, which is no change to the graph.
GraphEditResult GraphEditor::DrawGraphProperties(Graph& root, const NodeRegistry& registry, const AssetDatabase* assets) {
   GraphEditResult result;
   const GraphKindDescription* kind = registry.FindGraphKind(root.GetKind());
   if (kind == nullptr || kind->createGraphProperties == nullptr) {
      ImGui::TextDisabled("Select a node, link or graph input to see its properties.");
      return result;
   }
   if (!root.GetProperties().has_value()) {
      root.GetProperties() = kind->createGraphProperties();
   }
   ImGui::SeparatorText(std::format("{} Graph", kind->label).c_str());
   void* properties = kind->GetGraphProperties(root.GetProperties());
   if (const PropertyTable table("Graph"); table && properties != nullptr) {
      for (const FieldDescription& field : kind->graphFields) {
         const ScopedId id(field.name.data());
         // Graph properties are not tied to a node, so hosts treat a change as a change to
         // anything, as for link properties.
         GraphEditResult edit = MakeValueEdit(DrawField(field, properties, m_RotationEditor, assets), {}, field);
         edit.field.clear();
         result |= edit;
      }
   }
   ImGui::TextDisabled("Select a node, link or graph input to see its properties.");
   return result;
}


GraphEditResult GraphEditor::DrawNodeProperties(Graph& root, Graph& graph, Node& node, const NodeRegistry& registry, const AssetDatabase* assets) {
   GraphEditResult result;
   const NodeDescription* description = FindDescription(registry, node);
   if (description == nullptr) {
      ImGui::SeparatorText(node.type.c_str());
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", node.unknownData ? "This node could not be read: its type is not registered, or it was saved by a newer version. It is kept as it was saved." : "This node's type is not registered.");
      return result;
   }

   ImGui::SeparatorText(std::format("{} {}", description->label, node.id).c_str());
   if (!description->description.empty()) {
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::TextWrapped("%s", description->description.data());
   }
   void* properties = description->GetProperties(node.properties);
   if (properties == nullptr || description->fields.empty()) {
      return result;
   }

   if (const PropertyTable table("Node"); table) {
      for (const FieldDescription& field : description->fields) {
         const ScopedId id(field.name.data());

         if (IsJointField(field) && !m_Joints.empty()) {
            result |= MakeValueEdit(DrawJointRow(field, properties), MakeNodePath(node.id), field);
            continue;
         }

         // The graph input node's input is chosen from those the graph declares.
         if (node.type == GraphInputNodeType && field.name == "input") {
            std::string& input = field.Get<std::string>(properties);
            std::vector<const char*> names;
            int index = -1;
            for (const GraphInput& declared : root.GetInputs()) {
               if (declared.name == input) {
                  index = static_cast<int>(names.size());
               }
               names.push_back(declared.name.c_str());
            }
            if (Widgets::Combo(field.label.c_str(), index, names) && index >= 0) {
               input = names[static_cast<std::size_t>(index)];
               // A graph input node's output type follows its graph input, so this may change which
               // links are valid: a change of structure.
               result |= MakeStructureEdit("Choose Graph Input");
            }
            continue;
         }

         // An input that is linked takes its value from the link, so its own is not used.
         const auto pin = std::ranges::find_if(description->pins, [&](const PinDescription& candidate) {
            return candidate.field && &description->fields[*candidate.field] == &field;
         });
         const bool isLinked = pin != description->pins.end() && !FindLinksTo(graph, {.node = node.id, .pin = std::string(pin->name)}).empty();
         const ScopedDisabled disabled(isLinked);
         result |= MakeValueEdit(DrawField(field, properties, m_RotationEditor, assets), MakeNodePath(node.id), field);
         if (isLinked) {
            ImGui::SetItemTooltip("Linked: the value comes from the link.");
         }
      }
   }
   return result;
}


// A link is named by the nodes it joins, by their titles, so that a transition reads as "Idle to
// Walk". Its properties are drawn with the generic field widgets, except for two things those
// cannot do on their own. A List field (a transition's conditions) has buttons to add and remove
// elements: a link's list stands for no pins, so it can change length freely, unlike a node's
// pin list. And a String field hinted as naming a graph input is chosen from the root graph's
// inputs, as a graph input node's input is.
GraphEditResult GraphEditor::DrawLinkProperties(const Graph& root, Graph& graph, Link& link, const NodeRegistry& registry) {
   GraphEditResult result;
   const auto describeEnd = [&](const PinRef& end) {
      const Node* node = graph.FindNode(end.node);
      const NodeDescription* description = node != nullptr ? FindDescription(registry, *node) : nullptr;
      return description != nullptr ? GetNodeTitle(*node, *description) : std::format("{}", end.node);
   };
   ImGui::SeparatorText(std::format("Link {} to {}", describeEnd(link.from), describeEnd(link.to)).c_str());
   const GraphKindDescription* kind = registry.FindGraphKind(graph.GetKind());
   void* properties = kind != nullptr ? kind->GetLinkProperties(link.properties) : nullptr;
   if (properties == nullptr) {
      ImGui::TextDisabled("Links in this graph have no properties.");
      return result;
   }

   // Link properties are not tied to a node, so a change cannot be written into a compiled graph
   // as a node's value can: hosts treat it as a change to anything.
   const auto drawField = [&](const FieldDescription& field, void* object, const std::string& label) {
      const ScopedId id(field.name.data());
      FieldDescription labelled = field;
      labelled.label = label;
      GraphEditResult edit;
      if (field.type == FieldType::String && field.settings.hint == FieldHint::GraphInput) {
         std::string& input = field.Get<std::string>(object);
         std::vector<const char*> names;
         int index = -1;
         for (const GraphInput& declared : root.GetInputs()) {
            if (declared.name == input) {
               index = static_cast<int>(names.size());
            }
            names.push_back(declared.name.c_str());
         }
         if (Widgets::Combo(label.c_str(), index, names) && index >= 0) {
            input = names[static_cast<std::size_t>(index)];
            edit = MakeStructureEdit(std::format("Choose {}", field.label));
         }
      } else {
         edit = MakeValueEdit(DrawField(labelled, object, m_RotationEditor), {}, field);
      }
      edit.field.clear();
      result |= edit;
   };

   if (const PropertyTable table("Link"); table) {
      for (const FieldDescription& field : kind->linkFields) {
         if (field.type != FieldType::List) {
            drawField(field, properties, field.label);
            continue;
         }
         const ScopedId listId(field.name.data());
         std::optional<std::size_t> removal;
         for (std::size_t i = 0; i < field.GetListSize(properties); ++i) {
            const ScopedId elementId(static_cast<int>(i));
            void* element = field.GetListElement(properties, i);
            for (const FieldDescription& elementField : field.elementFields) {
               drawField(elementField, element, std::format("{} {}: {}", field.label, i + 1, elementField.label));
            }
            Widgets::Row("");
            if (ImGui::SmallButton(std::format("Remove {} {}", field.label, i + 1).c_str())) {
               removal = i;
            }
         }
         Widgets::Row(field.label.c_str());
         if (ImGui::SmallButton("Add")) {
            field.ResizeList(properties, field.GetListSize(properties) + 1);
            result |= MakeStructureEdit(std::format("Add to {}", field.label));
         }
         if (removal) {
            field.EraseListElement(properties, *removal);
            result |= MakeStructureEdit(std::format("Remove from {}", field.label));
         }
      }
   }
   return result;
}


void GraphEditor::SelectInput(std::string name) {
   m_SelectedInput = std::move(name);
   m_IsCanvasSelectionCleared = true;
   m_SelectedNodes.clear();
   m_SelectedLinks.clear();
}


// The graph inputs belong to the root graph, wherever in it the editor is, so they have a list
// of their own rather than being found on the canvas. Each graph input's name is drawn in its
// type's color, as on the pins that carry it, with a button to remove it. Clicking one selects
// it, for DrawProperties to show, and dragging one onto the canvas makes a node reading it (see
// HandleInputDrop).
GraphEditResult GraphEditor::DrawInputs(Graph& root, const NodeRegistry& registry) {
   const ScopedId id("Inputs");
   GraphEditResult result;

   ImGui::AlignTextToFramePadding();
   ImGui::TextUnformatted("Graph Inputs");
   const char* addLabel = "Add";
   const float addWidth = ImGui::CalcTextSize(addLabel).x + ImGui::GetStyle().FramePadding.x * 2.0f;
   ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - addWidth));
   if (ImGui::Button(addLabel)) {
      ImGui::OpenPopup("AddInput");
   }
   ImGui::SetItemTooltip("Add a graph input");
   if (ImGui::BeginPopup("AddInput")) {
      for (const PinTypeDescription* type : GetInputTypes(root, registry)) {
         const ScopedColor color(ImGuiCol_Text, GetPinTypeColor(registry, type->name));
         if (ImGui::Selectable(type->label.c_str())) {
            std::string name = MakeUniqueInputName(root);
            root.AddInput(CreateGraphInput(registry, name, type->name));
            SelectInput(std::move(name));
            result |= MakeStructureEdit("Add Graph Input");
         }
      }
      ImGui::EndPopup();
   }

   // The list keeps the height it was first given, or was resized to, leaving the rest of the
   // space for the details.
   std::optional<std::string> removeRequest;
   const float initialHeight = std::max(ImGui::GetFrameHeightWithSpacing() * 4.0f, ImGui::GetContentRegionAvail().y * 0.4f);
   if (ImGui::BeginChild("List", ImVec2(0.0f, initialHeight), ImGuiChildFlags_FrameStyle | ImGuiChildFlags_ResizeY)) {
      if (root.GetInputs().empty()) {
         ImGui::TextDisabled("No graph inputs");
      }
      if (ImGui::BeginTable("Inputs", 2)) {
         ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch);
         ImGui::TableSetupColumn("Remove", ImGuiTableColumnFlags_WidthFixed);
         for (const GraphInput& input : root.GetInputs()) {
            const ScopedId inputId(input.name.c_str());
            const ImVec4 typeColor = GetPinTypeColor(registry, input.type);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            {
               // The names are in their types' colors, which the accent used for selection
               // elsewhere would clash with, so the selection is a muted grey here.
               const ScopedColor text(ImGuiCol_Text, typeColor);
               const ScopedColor header(ImGuiCol_Header, Theme::Background4);
               const ScopedColor hovered(ImGuiCol_HeaderHovered, Theme::Background3);
               const ScopedColor active(ImGuiCol_HeaderActive, Theme::Background4);
               if (ImGui::Selectable(input.name.c_str(), input.name == m_SelectedInput)) {
                  SelectInput(input.name);
               }
            }
            // The payload names this editor; the input is remembered here, as a name is not a
            // fixed size, and a drop elsewhere must not find one by the same name.
            if (ImGui::BeginDragDropSource()) {
               const GraphEditor* source = this;
               ImGui::SetDragDropPayload(s_InputPayloadType, &source, sizeof(source));
               m_DraggedInput = input.name;
               ImGui::TextColored(typeColor, "%s", input.name.c_str());
               ImGui::EndDragDropSource();
            } else if (const PinTypeDescription* type = registry.FindPinType(input.type)) {
               ImGui::SetItemTooltip("%s. Drag onto the graph to read it.", type->label.c_str());
            }

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) {
               removeRequest = input.name;
            }
            ImGui::SetItemTooltip("Remove");
         }
         ImGui::EndTable();
      }
   }
   ImGui::EndChild();

   // Graph input nodes reading a removed input are kept, and validation reports them, so that
   // adding the input back, or undoing, makes them work again.
   if (removeRequest) {
      root.RemoveInput(*removeRequest);
      if (m_SelectedInput == *removeRequest) {
         m_SelectedInput.clear();
      }
      result |= MakeStructureEdit("Remove Graph Input");
   }
   return result;
}


// The selected graph input's name, type, default value and, for numbers, the hints for editing
// its values. Renaming a graph input renames it in the graph input nodes that read it. Changing
// its type resets its default value to the new type's, and leaves the links from the nodes that
// read it, which validation reports where they no longer fit.
GraphEditResult GraphEditor::DrawInputProperties(Graph& root, GraphInput& input, const NodeRegistry& registry, const AssetDatabase* assets) {
   GraphEditResult result;
   ImGui::SeparatorText(std::format("Graph Input {}", input.name).c_str());
   const ScopedId id("Input");
   const PropertyTable table("Input");
   if (!table) {
      return result;
   }

   std::string name = input.name;
   const EditResult nameEdit = Widgets::InputText("Name", name);
   if (nameEdit && !name.empty() && root.FindInput(name) == nullptr) {
      RenameInputReferences(root, input.name, name);
      input.name = name;
      m_SelectedInput = name;
      result |= {.change = GraphChange::Structure};
   }
   if (nameEdit.isFinished) {
      result |= {.finishedEdit = "Rename Graph Input"};
   }

   // A graph loaded from a file may have an input of a type the graph's kind does not allow:
   // it is listed too, so that the combo shows it, and can be changed from it.
   const std::vector<const PinTypeDescription*> types = GetInputTypes(root, registry);
   std::vector<const char*> typeLabels;
   int typeIndex = -1;
   for (const PinTypeDescription* type : types) {
      if (type->name == input.type) {
         typeIndex = static_cast<int>(typeLabels.size());
      }
      typeLabels.push_back(type->label.c_str());
   }
   if (typeIndex < 0) {
      typeIndex = static_cast<int>(typeLabels.size());
      typeLabels.push_back(input.type.c_str());
   }
   if (Widgets::Combo("Type", typeIndex, typeLabels) && static_cast<std::size_t>(typeIndex) < types.size() && types[static_cast<std::size_t>(typeIndex)]->name != input.type) {
      input.type = std::string(types[static_cast<std::size_t>(typeIndex)]->name);
      input.defaultValue = CreateGraphInput(registry, input.name, input.type).defaultValue;
      // The graph input nodes reading it now output the new type, which may change which links
      // are valid: a change of structure.
      result |= MakeStructureEdit("Change Graph Input Type");
   }

   GraphEditResult valueEdit;
   if (const std::optional<FieldDescription> field = MakeGraphInputField(registry, input)) {
      valueEdit |= MakeValueEdit(DrawField(*field, &input.defaultValue, m_RotationEditor, assets), {}, *field);
   }
   // Limits and unit, the hints tools use to edit the graph input's values, for numbers.
   if (const PinTypeDescription* type = registry.FindPinType(input.type); type != nullptr && type->fieldType == FieldType::Float) {
      EditResult hints = Widgets::Float("Min", input.min, {.speed = 0.1f});
      hints |= Widgets::Float("Max", input.max, {.speed = 0.1f});
      hints |= Widgets::InputText("Unit", input.unit);
      if (hints) {
         valueEdit |= {.change = GraphChange::Values};
      }
      if (hints.isFinished) {
         valueEdit |= {.finishedEdit = "Edit Graph Input Limits"};
      }
   }
   // Graph inputs are not node values, so hosts treat the change as a change to anything.
   valueEdit.node.clear();
   valueEdit.field.clear();
   result |= valueEdit;
   return result;
}

}
