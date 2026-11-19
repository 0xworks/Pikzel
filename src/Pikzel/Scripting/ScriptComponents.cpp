#include "Pikzel/Scripting/ScriptComponents.h"

#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"

#include <nlohmann/json.hpp>

#include <format>

namespace Pikzel {

namespace {

using Json = nlohmann::json;

}


std::string GetScriptFieldTypeName(const FieldDescription& field) {
   if (!field.settings.isScriptVisible) {
      return {};
   }
   switch (field.type) {
      case FieldType::Bool:
      case FieldType::Float:
      case FieldType::Uint32:
      case FieldType::Float3:
      case FieldType::Vector3:
      case FieldType::Quaternion:
         return std::string(GetFieldTypeName(field.type));
      case FieldType::Enum: {
         std::string name = "Enum(";
         for (const EnumValue& value : field.settings.enumValues) {
            name += std::format("{}{}={}", name.back() == '(' ? "" : ",", value.name, value.value);
         }
         return name + ")";
      }
      // A Guid or an Id is only a number. Scripts see one when the hint says what it names, and
      // so what C# type to give it.
      case FieldType::Guid:
         return field.settings.hint == FieldHint::Asset ? "Guid(Asset)" : std::string();
      case FieldType::Id:
         return field.settings.hint == FieldHint::Entity ? "Id(Entity)" : std::string();
      // Left out until a script needs them: strings allocate on every read, and the collections
      // need an API of their own (the Animator's hand-written methods are one).
      case FieldType::String:
      case FieldType::Path:
      case FieldType::OptionalFloat:
      case FieldType::FloatMap:
      case FieldType::GuidMap:
      case FieldType::IdMap:
      case FieldType::Vector3Map:
      case FieldType::QuaternionMap:
      case FieldType::List:
      case FieldType::JsonObject:
         return {};
   }
   return {};
}


std::vector<ScriptComponentName> MakeScriptComponentTable(const ComponentRegistry& registry) {
   std::vector<ScriptComponentName> table;
   for (const ComponentDescription& component : registry.GetComponents()) {
      ScriptComponentName entry{.name = std::string(component.name)};
      for (const FieldDescription& field : component.fields) {
         std::string type = GetScriptFieldTypeName(field);
         if (!type.empty()) {
            entry.fields.push_back({.name = std::string(field.name), .type = std::move(type), .isEditable = field.settings.isEditable});
         }
      }
      // A component with nothing to see (Name, whose one field is a string; Script) has no
      // wrapper: it would be a struct with no properties.
      if (!entry.fields.empty()) {
         table.push_back(std::move(entry));
      }
   }
   return table;
}


std::optional<std::vector<ScriptComponentName>> ParseScriptComponentTable(const std::string_view json) {
   const Json root = Json::parse(json, nullptr, false);
   if (!root.is_array()) {
      return std::nullopt;
   }
   std::vector<ScriptComponentName> table;
   for (const Json& component : root) {
      if (!component.is_object() || !component.contains("name") || !component["name"].is_string() || !component.contains("fields") || !component["fields"].is_array()) {
         return std::nullopt;
      }
      ScriptComponentName& entry = table.emplace_back(ScriptComponentName{.name = component["name"].get<std::string>()});
      for (const Json& field : component["fields"]) {
         if (!field.is_object() || !field.contains("name") || !field["name"].is_string() || !field.contains("type") || !field["type"].is_string() || !field.contains("isEditable") || !field["isEditable"].is_boolean()) {
            return std::nullopt;
         }
         entry.fields.push_back({.name = field["name"].get<std::string>(), .type = field["type"].get<std::string>(), .isEditable = field["isEditable"].get<bool>()});
      }
   }
   return table;
}


std::string WriteScriptComponentTable(const std::span<const ScriptComponentName> table) {
   // One field to a line, so that a change to the registry is a readable diff of the generated
   // file. nlohmann's ordered_json keeps the keys in the order written rather than sorting them.
   std::string text = "[\n";
   for (size_t i = 0; i < table.size(); ++i) {
      text += std::format("   {{\"name\": {}, \"fields\": [\n", Json(table[i].name).dump());
      const std::vector<ScriptComponentName::Field>& fields = table[i].fields;
      for (size_t j = 0; j < fields.size(); ++j) {
         const nlohmann::ordered_json field = {{"name", fields[j].name}, {"type", fields[j].type}, {"isEditable", fields[j].isEditable}};
         text += std::format("      {}{}\n", field.dump(), j + 1 < fields.size() ? "," : "");
      }
      text += std::format("   ]}}{}\n", i + 1 < table.size() ? "," : "");
   }
   return text + "]";
}


std::expected<std::vector<ScriptComponentBinding>, std::string> ResolveScriptComponents(const ComponentRegistry& registry, const std::span<const ScriptComponentName> table) {
   std::vector<ScriptComponentBinding> bindings;
   bindings.reserve(table.size());
   std::string mismatches;
   const auto mismatch = [&](const std::string& what) {
      mismatches += std::format("\n   {}", what);
   };

   for (const ScriptComponentName& entry : table) {
      ScriptComponentBinding& binding = bindings.emplace_back(ScriptComponentBinding{.name = entry.name});
      binding.component = registry.Find(entry.name);
      if (binding.component == nullptr) {
         continue;
      }
      for (const ScriptComponentName::Field& field : entry.fields) {
         const FieldDescription* description = binding.component->FindField(field.name);
         binding.fields.push_back(description);
         if (description == nullptr) {
            mismatch(std::format("{}.{}: the component has no such field", entry.name, field.name));
            continue;
         }
         const std::string type = GetScriptFieldTypeName(*description);
         if (type != field.type) {
            mismatch(std::format("{}.{}: the scripts have it as {}, the engine as {}", entry.name, field.name, field.type, type.empty() ? "a field scripts do not see" : type));
         } else if (field.isEditable != description->settings.isEditable) {
            mismatch(std::format("{}.{}: the scripts have it as {}, the engine as {}", entry.name, field.name, field.isEditable ? "editable" : "read-only", description->settings.isEditable ? "editable" : "read-only"));
         }
      }
   }

   if (!mismatches.empty()) {
      return std::unexpected(std::format("Pikzel.Managed's component wrappers do not match the engine's components. They were generated from different components (regenerate Components.g.cs by building the engine):{}", mismatches));
   }
   return bindings;
}

}
