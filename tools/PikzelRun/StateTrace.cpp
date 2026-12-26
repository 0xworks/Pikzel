#include "PikzelRun/StateTrace.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scripting/ScriptFields.h"

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <format>
#include <map>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <variant>

namespace Pikzel {

namespace {

using Parts = std::vector<std::string>;

// The names of a vector's or rotation's columns.
constexpr std::array<std::string_view, 4> s_PartNames = {"x", "y", "z", "w"};


Parts
FormatVector(const rtm::vector4f_arg0 vector) {
   return {std::format("{}", static_cast<float>(rtm::vector_get_x(vector))), std::format("{}", static_cast<float>(rtm::vector_get_y(vector))), std::format("{}", static_cast<float>(rtm::vector_get_z(vector)))};
}


Parts
FormatQuaternion(const rtm::quatf_arg0 rotation) {
   Parts parts = FormatVector(rtm::quat_to_vector(rotation));
   parts.push_back(std::format("{}", static_cast<float>(rtm::quat_get_w(rotation))));
   return parts;
}


bool
IsMap(const FieldType type) {
   using enum FieldType;
   return type == FloatMap || type == Vector3Map || type == QuaternionMap || type == GuidMap || type == IdMap;
}


bool
IsTraceable(const FieldType type) {
   using enum FieldType;
   return type != Path && type != List && type != JsonObject;
}


// The value under key in a field that holds values by name, or null.
template<typename T>
const T*
FindInMap(const FieldDescription& field, const void* component, const std::string& key) {
   const auto& map = field.Get<std::map<std::string, T>>(component);
   const auto found = map.find(key);
   return found != map.end() ? &found->second : nullptr;
}


// The parts of a field's value, or none if it has no value: an optional that is not set, or a name
// the field holds nothing under.
Parts
FormatField(const FieldDescription& field, const void* component, const std::string& key) {
   switch (field.type) {
      case FieldType::Bool:
         return {std::format("{}", field.Get<bool>(component))};
      case FieldType::Float:
         return {std::format("{}", field.Get<float>(component))};
      case FieldType::Uint32:
         return {std::format("{}", field.Get<uint32_t>(component))};
      case FieldType::String:
         return {field.Get<std::string>(component)};
      case FieldType::Float3: {
         const auto& value = field.Get<std::array<float, 3>>(component);
         return {std::format("{}", value[0]), std::format("{}", value[1]), std::format("{}", value[2])};
      }
      case FieldType::OptionalFloat: {
         const auto& value = field.Get<std::optional<float>>(component);
         return value ? Parts{std::format("{}", *value)} : Parts{};
      }
      case FieldType::Vector3:
         return FormatVector(field.Get<rtm::vector4f>(component));
      case FieldType::Quaternion:
         return FormatQuaternion(field.Get<rtm::quatf>(component));
      case FieldType::Enum: {
         const int64_t value = field.GetEnum(component);
         const std::string_view name = field.GetEnumName(value);
         return {name.empty() ? std::format("{}", value) : std::string(name)};
      }
      case FieldType::Guid:
         return {std::format("{}", field.Get<Guid>(component))};
      case FieldType::Id:
         return {std::format("{}", field.Get<Id>(component))};
      case FieldType::FloatMap: {
         const float* value = FindInMap<float>(field, component, key);
         return value != nullptr ? Parts{std::format("{}", *value)} : Parts{};
      }
      case FieldType::GuidMap: {
         const Guid* value = FindInMap<Guid>(field, component, key);
         return value != nullptr ? Parts{std::format("{}", *value)} : Parts{};
      }
      case FieldType::IdMap: {
         const Id* value = FindInMap<Id>(field, component, key);
         return value != nullptr ? Parts{std::format("{}", *value)} : Parts{};
      }
      case FieldType::Vector3Map: {
         const rtm::vector4f* value = FindInMap<rtm::vector4f>(field, component, key);
         return value != nullptr ? FormatVector(*value) : Parts{};
      }
      case FieldType::QuaternionMap: {
         const rtm::quatf* value = FindInMap<rtm::quatf>(field, component, key);
         return value != nullptr ? FormatQuaternion(*value) : Parts{};
      }
      // Refused by Add.
      case FieldType::Path:
      case FieldType::List:
      case FieldType::JsonObject:
         break;
   }
   return {};
}


// How many of a script value's four floats its type uses.
std::size_t
GetVectorSize(const ScriptFieldType type) {
   switch (type) {
      case ScriptFieldType::Vector2:
         return 2;
      case ScriptFieldType::Vector3:
         return 3;
      default:
         return 4;
   }
}


Parts
FormatScriptField(const ScriptFieldEntry& entry) {
   // A list may grow and shrink, so it is one cell, as JSON, rather than a changing number of columns.
   if (!entry.value || entry.value->isList) {
      return {entry.text};
   }
   return std::visit(
      [&](const auto& value) -> Parts {
         using T = std::remove_cvref_t<decltype(value)>;
         if constexpr (std::is_same_v<T, std::array<float, 4>>) {
            Parts parts;
            for (const float part : std::span(value).first(GetVectorSize(entry.value->type))) {
               parts.push_back(std::format("{}", part));
            }
            return parts;
         } else if constexpr (std::is_same_v<T, double>) {
            // A C# float is held as a double, but has only a float's digits.
            return {entry.value->type == ScriptFieldType::Float ? std::format("{}", static_cast<float>(value)) : std::format("{}", value)};
         } else {
            return {std::format("{}", value)};
         }
      },
      entry.value->value
   );
}


// Text as a CSV cell: in quotes, with those in it doubled, if it holds anything CSV gives a meaning.
std::string
QuoteCell(const std::string_view text) {
   if (text.find_first_of(",\"\r\n") == std::string_view::npos) {
      return std::string(text);
   }
   std::string quoted = "\"";
   for (const char c : text) {
      if (c == '"') {
         quoted += '"';
      }
      quoted += c;
   }
   quoted += '"';
   return quoted;
}


std::string
ListFieldNames(const ComponentDescription& component) {
   std::string names;
   for (const FieldDescription& field : component.fields) {
      if (IsTraceable(field.type)) {
         names += std::format("{}{}", names.empty() ? "" : ", ", field.name);
      }
   }
   return names;
}

}


StateTrace::StateTrace(const ComponentRegistry& components, ScriptFieldReader readScriptFields)
: m_Components(components)
, m_ReadScriptFields(std::move(readScriptFields)) {
}


void
StateTrace::Add(const std::string_view target) {
   // The last colon, as an entity's name may hold one, and a component's or field's cannot.
   const std::size_t colon = target.rfind(':');
   const std::size_t dot = colon == std::string_view::npos ? colon : target.find('.', colon);
   if (colon == 0 || dot == std::string_view::npos || dot + 1 == target.size()) {
      throw std::runtime_error(std::format("'{}' does not say what to trace, as in Player:Transform.translation", target));
   }
   Target result{.text = std::string(target), .entityName = std::string(target.substr(0, colon))};
   const std::string_view componentName = target.substr(colon + 1, dot - colon - 1);
   const std::string_view fieldName = target.substr(dot + 1);

   // Not in the registry, as it is worked out rather than saved.
   if (componentName == "WorldTransform") {
      if (fieldName == "translation") {
         result.worldPart = WorldPart::Translation;
      } else if (fieldName == "rotation") {
         result.worldPart = WorldPart::Rotation;
      } else if (fieldName == "scale") {
         result.worldPart = WorldPart::Scale;
      } else {
         throw std::runtime_error(std::format("'{}': WorldTransform has no field '{}', only translation, rotation and scale", target, fieldName));
      }
   } else if (componentName == "Script") {
      result.scriptField = fieldName;
   } else {
      result.component = m_Components.Find(componentName);
      if (result.component == nullptr) {
         throw std::runtime_error(std::format("'{}': there is no component '{}'", target, componentName));
      }
      const std::size_t keyDot = fieldName.find('.');
      result.field = result.component->FindField(fieldName.substr(0, keyDot));
      if (result.field == nullptr || !IsTraceable(result.field->type)) {
         throw std::runtime_error(std::format("'{}': {} has no field '{}' that can be traced, only: {}", target, componentName, fieldName.substr(0, keyDot), ListFieldNames(*result.component)));
      }
      if (keyDot != std::string_view::npos) {
         result.key = fieldName.substr(keyDot + 1);
      }
      if (IsMap(result.field->type) == result.key.empty()) {
         throw std::runtime_error(std::format("'{}': {}", target, result.key.empty() ? "the field holds values by name, so say which, as in Player:Animator.inputs.Speed" : "the field is a single value, with nothing inside it to name"));
      }
   }
   m_Targets.push_back(std::move(result));
}


void
StateTrace::Record(const Scene& scene, const int frame, const float time) {
   Row row{.frame = frame, .time = time};
   for (Target& target : m_Targets) {
      FindEntity(scene, target);
      std::vector<std::string> parts = target.entity.IsNull() ? std::vector<std::string>() : Read(scene, target);
      target.columnCount = std::max(target.columnCount, parts.size());
      row.values.push_back(std::move(parts));
   }
   m_Rows.push_back(std::move(row));
}


void
StateTrace::FindEntity(const Scene& scene, Target& target) {
   // A scene loaded in place of the last may reuse a handle, so the name is checked too.
   if (scene.IsValid(target.entity) && scene.Get<const Name>(target.entity).Value == target.entityName) {
      return;
   }
   target.entity = {};

   Id id;
   const char* const end = target.entityName.data() + target.entityName.size();
   if (const auto [last, error] = std::from_chars(target.entityName.data(), end, id.Value, 16); target.entityName.size() == 16 && error == std::errc() && last == end) {
      target.entity = scene.FindEntity(id);
      if (!target.entity.IsNull()) {
         return;
      }
   }

   int count = 0;
   scene.Each<const Name>([&](const Entity entity, const Name& name) {
      if (name.Value == target.entityName) {
         ++count;
         // Each's order is unspecified, so the choice is made by handle, to be the same in every run.
         if (target.entity.IsNull() || entity.GetHandle() < target.entity.GetHandle()) {
            target.entity = entity;
         }
      }
   });
   if (count > 1 && !target.isDuplicateReported) {
      target.isDuplicateReported = true;
      PKZL_LOG_WARN("{} entities are named '{}'. Tracing the one with id {}; give an id in place of the name to trace another.", count, target.entityName, scene.Get<const Id>(target.entity));
   }
}


std::vector<std::string>
StateTrace::Read(const Scene& scene, const Target& target) const {
   if (target.worldPart) {
      const Transform world = TransformFromMatrix(scene.Get<const WorldTransform>(target.entity).Matrix);
      switch (*target.worldPart) {
         case WorldPart::Translation:
            return FormatVector(world.Translation);
         case WorldPart::Rotation:
            return FormatQuaternion(world.Rotation);
         case WorldPart::Scale:
            return FormatVector(world.Scale);
      }
   }
   if (target.field != nullptr) {
      const void* component = target.component->tryGetConst(scene, target.entity);
      return component != nullptr ? FormatField(*target.field, component, target.key) : std::vector<std::string>();
   }
   const std::optional<std::string> fields = m_ReadScriptFields(target.entity);
   if (!fields) {
      return {};
   }
   const std::optional<std::vector<ScriptFieldEntry>> entries = ReadScriptFields(*fields);
   if (!entries) {
      return {};
   }
   const auto found = std::ranges::find(*entries, target.scriptField, &ScriptFieldEntry::name);
   return found != entries->end() ? FormatScriptField(*found) : std::vector<std::string>();
}


std::string
StateTrace::ToCsv() const {
   std::string csv = "frame,time";
   for (const Target& target : m_Targets) {
      if (target.columnCount <= 1) {
         csv += std::format(",{}", QuoteCell(target.text));
      } else {
         for (std::size_t part = 0; part < target.columnCount; ++part) {
            csv += std::format(",{}", QuoteCell(std::format("{}.{}", target.text, s_PartNames[part])));
         }
      }
   }
   csv += '\n';

   for (const Row& row : m_Rows) {
      csv += std::format("{},{:.4f}", row.frame, row.time);
      for (std::size_t i = 0; i < m_Targets.size(); ++i) {
         // A target that never had a value still has a column, so that the table says so.
         for (std::size_t part = 0; part < std::max<std::size_t>(m_Targets[i].columnCount, 1); ++part) {
            csv += ',';
            if (part < row.values[i].size()) {
               csv += QuoteCell(row.values[i][part]);
            }
         }
      }
      csv += '\n';
   }
   return csv;
}


std::vector<std::string>
StateTrace::GetMissingTargets() const {
   std::vector<std::string> missing;
   for (const Target& target : m_Targets) {
      if (target.columnCount == 0) {
         missing.push_back(target.text);
      }
   }
   return missing;
}

}
