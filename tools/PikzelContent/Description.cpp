#include "PikzelContent/Description.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Graph/NodeRegistry.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptFields.h"
#include "PikzelContent/ContentLookup.h"
#include "PikzelContent/MaterialContent.h"

#include <any>
#include <format>
#include <span>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view s_MaterialName = "material";


std::string_view
GetHintName(const FieldHint hint) {
   switch (hint) {
      case FieldHint::None:
         return {};
      case FieldHint::Color:
         return "linear RGB color";
      case FieldHint::Angle:
         return "angle in radians";
      case FieldHint::Asset:
         return "asset";
      case FieldHint::Entity:
         return "entity";
      case FieldHint::GraphInput:
         return "graph input name";
      case FieldHint::Joint:
         return "joint name";
      case FieldHint::CollisionLayer:
         return "collision layer index";
      case FieldHint::ScriptClass:
         return "script class name";
   }
   return {};
}


// owner is the component the fields are of, or empty. object is an instance with its default values.
Json
DescribeFields(const std::span<const FieldDescription> fields, const std::string_view owner, void* object) {
   Json result = Json::array();
   for (const FieldDescription& field : fields) {
      if (!field.settings.isSaved) {
         continue;
      }
      const FieldSettings& settings = field.settings;
      Json json = {{"name", field.name}, {"type", GetFieldTypeName(field.type)}};
      if (settings.isRequired) {
         json["required"] = true;
      } else if (!IsFieldValueAbsent(field, object)) {
         json["default"] = WriteField(field, object, {});
      }
      if (const std::string_view hint = GetHintName(settings.hint); !hint.empty()) {
         json["meaning"] = hint;
      }
      if (const std::string_view assetType = GetWantedAssetType(owner, field); !assetType.empty()) {
         json["assetType"] = assetType;
      }
      if (settings.min != settings.max) {
         json["min"] = settings.min;
         json["max"] = settings.max;
      }
      if (!settings.unit.empty()) {
         json["unit"] = settings.unit;
      }
      if (!settings.enumValues.empty()) {
         Json values = Json::array();
         for (const EnumValue& value : settings.enumValues) {
            values.push_back(value.name);
         }
         json["values"] = std::move(values);
      }
      if (!settings.tooltip.empty()) {
         json["about"] = settings.tooltip;
      }
      if (field.type == FieldType::List) {
         // An element to read the defaults of. The object is the caller's scratch copy.
         field.ResizeList(object, 0);
         field.ResizeList(object, 1);
         json["elementFields"] = DescribeFields(field.elementFields, {}, field.GetListElement(object, 0));
      }
      result.push_back(std::move(json));
   }
   return result;
}


Json
DescribeComponent(const ComponentDescription& component) {
   Scene scratch(1);
   const Entity entity = scratch.CreateEntity();
   void* const object = component.isCore ? component.tryGet(scratch, entity) : component.add(scratch, entity);
   return {{"component", component.name}, {"fields", DescribeFields(component.fields, component.name, object)}};
}


Json
DescribePins(const std::span<const PinDescription> pins, const PinDirection direction) {
   Json result = Json::array();
   for (const PinDescription& pin : pins) {
      if (pin.direction != direction) {
         continue;
      }
      Json json = {{"name", pin.name}, {"type", pin.type}};
      if (pin.isRequired) {
         json["required"] = true;
      }
      if (pin.listField) {
         json["list"] = true;
      }
      result.push_back(std::move(json));
   }
   return result;
}


Json
DescribeNode(const NodeDescription& node) {
   std::any properties = node.create();
   Json json = {{"node", node.type}, {"label", node.label}};
   if (!node.description.empty()) {
      json["about"] = node.description;
   }
   if (!node.graphKinds.empty()) {
      json["graphKinds"] = node.graphKinds;
   }
   json["fields"] = DescribeFields(node.fields, {}, node.GetProperties(properties));
   json["inputs"] = DescribePins(node.pins, PinDirection::Input);
   json["outputs"] = DescribePins(node.pins, PinDirection::Output);
   for (const ChildGraphSlot& slot : node.childGraphs) {
      json["childGraphs"].push_back({{"name", slot.name}, {"kind", slot.kind}});
   }
   return json;
}


Json
DescribeGraphKind(const GraphKindDescription& kind) {
   Json json = {{"graphKind", kind.name}, {"label", kind.label}};
   if (kind.createGraphProperties != nullptr) {
      std::any properties = kind.createGraphProperties();
      json["fields"] = DescribeFields(kind.graphFields, {}, kind.GetGraphProperties(properties));
   }
   if (kind.createLinkProperties != nullptr) {
      std::any properties = kind.createLinkProperties();
      json["linkFields"] = DescribeFields(kind.linkFields, {}, kind.GetLinkProperties(properties));
   }
   if (!kind.inputTypes.empty()) {
      json["inputTypes"] = kind.inputTypes;
   }
   return json;
}


Json
DescribeScriptClass(const ScriptClassDescription& scriptClass) {
   Json fields = Json::array();
   for (const ScriptFieldDescription& field : scriptClass.fields) {
      const Json saved = Json::parse(WriteScriptFieldValue(field.defaultValue), nullptr, false);
      Json json = {{"name", field.name}, {"type", MakeScriptFieldTag(field.type, field.isList)}};
      if (saved.is_object() && saved.contains("value")) {
         json["default"] = saved["value"];
      }
      if (field.min != field.max) {
         json["min"] = field.min;
         json["max"] = field.max;
      }
      if (!field.units.empty()) {
         json["unit"] = field.units;
      }
      if (!field.enumValues.empty()) {
         json["values"] = field.enumValues;
      }
      if (!field.tooltip.empty()) {
         json["about"] = field.tooltip;
      }
      fields.push_back(std::move(json));
   }
   return {{"scriptClass", scriptClass.name}, {"fields", std::move(fields)}};
}

}


std::string
ListDescribed(const ComponentRegistry& components, const NodeRegistry& nodes, const ContentLookup* lookup) {
   std::string list = std::format("files\n   {}\ncomponents\n", s_MaterialName);
   for (const ComponentDescription& component : components.GetComponents()) {
      list += std::format("   {}\n", component.name);
   }
   list += "graph kinds\n";
   for (const GraphKindDescription& kind : nodes.GetGraphKinds()) {
      list += std::format("   {}\n", kind.name);
   }
   list += "nodes\n";
   for (const NodeDescription& node : nodes.GetNodes()) {
      list += std::format("   {}\n", node.type);
   }
   if (const std::vector<ScriptClassDescription>* classes = lookup != nullptr ? lookup->getScriptClasses() : nullptr) {
      list += "script classes\n";
      for (const ScriptClassDescription& scriptClass : *classes) {
         list += std::format("   {}\n", scriptClass.name);
      }
   }
   return list;
}


std::optional<std::string>
Describe(const std::string_view name, const ComponentRegistry& components, const NodeRegistry& nodes, const ContentLookup* lookup) {
   if (name == s_MaterialName) {
      return DescribeMaterial().dump() + "\n";
   }
   if (const ComponentDescription* const component = components.Find(name)) {
      return DescribeComponent(*component).dump() + "\n";
   }
   if (const NodeDescription* const node = nodes.FindNode(name)) {
      return DescribeNode(*node).dump() + "\n";
   }
   if (const GraphKindDescription* const kind = nodes.FindGraphKind(name)) {
      return DescribeGraphKind(*kind).dump() + "\n";
   }
   if (const ScriptClassDescription* const scriptClass = lookup != nullptr ? FindScriptClass(*lookup, name) : nullptr) {
      return DescribeScriptClass(*scriptClass).dump() + "\n";
   }
   return std::nullopt;
}

}
