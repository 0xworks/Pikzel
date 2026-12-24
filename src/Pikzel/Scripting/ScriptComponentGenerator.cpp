#include "Pikzel/Scripting/ScriptComponents.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"

#include <cstdint>
#include <format>
#include <limits>
#include <string>
#include <string_view>

// Writes Pikzel.Managed's component wrappers (Generated/Components.g.cs) from a ComponentRegistry.
//
// The output is plain C#, meant to be read: it is checked in, so a change to a component shows
// as a diff of the C# API scripts get. Every wrapper is the same shape, a struct holding the
// Entity with a property per field, each property one call to the engine's native function for
// the field's type (see ComponentAccess in Pikzel.Managed/Components/Component.cs). All of what
// differs between components is data: names, indices and types, which the registry has.
namespace Pikzel {

namespace {

// "isLooping" becomes "IsLooping": C# properties are PascalCase, registry fields camelCase.
std::string
ToPascalCase(const std::string_view name) {
   std::string result(name);
   if (!result.empty() && result[0] >= 'a' && result[0] <= 'z') {
      result[0] = static_cast<char>(result[0] - 'a' + 'A');
   }
   return result;
}


// The enum generated for an enum field: the component's name and the field's, "LightType" for
// Light's type. The registry knows an enum's values but not its C++ name, and two fields could
// share values with different meanings, so each field gets its own.
std::string
GetEnumName(const ComponentDescription& component, const FieldDescription& field) {
   return std::string(component.name) + ToPascalCase(field.name);
}


// The C# type a field is seen as, and the ComponentAccess functions that read and write it.
struct ScriptType {
   std::string csharp;
   std::string_view access;
};


ScriptType
GetScriptType(const ComponentDescription& component, const FieldDescription& field) {
   switch (field.type) {
      case FieldType::Bool:
         return {"bool", "Bool"};
      case FieldType::Float:
         return {"float", "Float"};
      case FieldType::Uint32:
         return {"uint", "Uint32"};
      case FieldType::Float3:
      case FieldType::Vector3:
         return {"Vector3", "Vector3"};
      case FieldType::Quaternion:
         return {"Quaternion", "Quaternion"};
      case FieldType::Enum:
         return {GetEnumName(component, field), "Enum"};
      case FieldType::Guid:
         return {"AssetId", "Asset"};
      case FieldType::Id:
         return {"Entity", "Entity"};
      default:
         PKZL_CORE_ASSERT(false, "a field scripts do not see");
         return {};
   }
}


// What a reader of the C# needs that the type does not say: units, limits, and what a hint
// means. Empty if there is nothing to add.
std::string
DescribeField(const FieldDescription& field) {
   const FieldSettings& settings = field.settings;
   std::string text;
   const auto add = [&](const std::string& part) {
      text += text.empty() ? part : " " + part;
   };
   switch (settings.hint) {
      case FieldHint::Color:
         add("A linear RGB color.");
         break;
      case FieldHint::Angle:
         add("An angle, in radians.");
         break;
      case FieldHint::Asset:
         add(settings.assetType.empty() ? "An asset." : std::format("A {} asset.", settings.assetType));
         break;
      case FieldHint::CollisionLayer:
         add("A collision layer, by its index (see Physics.GetLayer).");
         break;
      default:
         break;
   }
   if (!settings.unit.empty()) {
      add(std::format("In {}.", settings.unit));
   }
   if (settings.min != settings.max) {
      add(std::format("Edited from {} to {}.", settings.min, settings.max));
   }
   if (!settings.isEditable) {
      add("Read only: the engine writes it.");
   }
   return text;
}


void
WriteEnum(std::string& out, const ComponentDescription& component, const FieldDescription& field) {
   out += std::format("// The values of {}.{}.\npublic enum {} {{\n", component.name, field.name, GetEnumName(component, field));
   for (const EnumValue& value : field.settings.enumValues) {
      PKZL_CORE_ASSERT(value.value >= std::numeric_limits<int32_t>::min() && value.value <= std::numeric_limits<int32_t>::max(), "C# enums are generated with int values");
      out += std::format("   {} = {},\n", value.name, value.value);
   }
   out += "}\n\n";
}


void
WriteComponent(std::string& out, const ComponentDescription& component, const ScriptComponentName& entry, const size_t index) {
   const std::string_view name = component.name;
   out += std::format(
      "// The {0} component.\n"
      "public readonly partial struct {0} : IComponent<{0}> {{\n"
      "   private const int ComponentIndex = {1};\n"
      "\n"
      "   internal {0}(Entity entity) {{\n"
      "      Entity = entity;\n"
      "   }}\n"
      "\n"
      "   // The entity whose component this is.\n"
      "   public Entity Entity {{ get; }}\n"
      "\n"
      "   static int IComponent<{0}>.ComponentIndex => ComponentIndex;\n"
      "\n"
      "   static {0} IComponent<{0}>.Create(Entity entity) => new(entity);\n",
      name, index
   );

   for (size_t fieldIndex = 0; fieldIndex < entry.fields.size(); ++fieldIndex) {
      const FieldDescription& field = *component.FindField(entry.fields[fieldIndex].name);
      const ScriptType type = GetScriptType(component, field);
      // Enums cross as their value, a long.
      const bool isEnum = field.type == FieldType::Enum;
      const std::string get = std::format("ComponentAccess.Get{}(Entity, ComponentIndex, {})", type.access, fieldIndex);
      out += "\n";
      if (const std::string description = DescribeField(field); !description.empty()) {
         out += std::format("   // {}\n", description);
      }
      out += std::format("   public {} {} {{\n", type.csharp, ToPascalCase(field.name));
      out += std::format("      get => {}{};\n", isEnum ? "(" + type.csharp + ")" : "", get);
      if (field.settings.isEditable) {
         out += std::format("      set => ComponentAccess.Set{}(Entity, ComponentIndex, {}, {});\n", type.access, fieldIndex, isEnum ? "(long)value" : "value");
      }
      out += "   }\n";
   }
   out += "}\n\n";
}

}


std::string
GenerateScriptComponents(const ComponentRegistry& registry) {
   const std::vector<ScriptComponentName> table = MakeScriptComponentTable(registry);

   std::string out =
      "// <auto-generated>\n"
      "// Pikzel.Managed's typed access to components, generated from the engine's ComponentRegistry\n"
      "// by GenerateScriptComponents (src/Pikzel/Scripting/ScriptComponentGenerator.cpp), which the\n"
      "// build runs through tools/PikzelScriptComponents whenever the engine changes. Do not edit it:\n"
      "// add behaviour in a hand-written partial struct beside it, as Components/Animator.cs does.\n"
      "// See \"Component access\" in docs/Scripting.md.\n"
      "// </auto-generated>\n"
      "\n"
      "using System.Numerics;\n"
      "\n"
      "using Pikzel.Interop;\n"
      "\n"
      "namespace Pikzel {\n"
      "\n";

   for (size_t index = 0; index < table.size(); ++index) {
      const ComponentDescription& component = *registry.Find(table[index].name);
      for (const ScriptComponentName::Field& entry : table[index].fields) {
         if (const FieldDescription& field = *component.FindField(entry.name); field.type == FieldType::Enum) {
            WriteEnum(out, component, field);
         }
      }
      WriteComponent(out, component, table[index], index);
   }

   // A raw string literal: its lines are taken as they are, less the indentation of the closing
   // quotes.
   std::string json;
   for (const char c : WriteScriptComponentTable(table)) {
      json += c;
      if (c == '\n') {
         json += "      ";
      }
   }
   out += std::format(
      "// The component and field each index above stands for, by name, which the engine checks\n"
      "// against its own components before it runs any script (see ScriptComponents.h).\n"
      "internal static class ComponentTable {{\n"
      "   internal const string Json = \"\"\"\n"
      "      {}\n"
      "      \"\"\";\n"
      "}}\n"
      "\n"
      "}}\n",
      json
   );
   return out;
}

}
