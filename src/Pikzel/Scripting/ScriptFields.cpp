#include "Pikzel/Scripting/ScriptFields.h"
#include "Pikzel/Asset/AssetTypes.h"

#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

namespace Pikzel {

namespace {

// nlohmann::json as it comes, unlike the scene files' Json (Core/FieldSerialization.h): its
// numbers are doubles, as a C# double field needs, and its objects are sorted by key, so a
// component's Fields are written in the same order whatever order they were set in, and diff
// cleanly.
using Json = nlohmann::json;

struct TypeTag {
   ScriptFieldType type;
   std::string_view tag;
   // For a physics view, the component its entity needs.
   std::string_view component;
};

constexpr std::array s_TypeTags = {
   TypeTag{ScriptFieldType::Bool, "bool", ""},
   TypeTag{ScriptFieldType::Int, "int", ""},
   TypeTag{ScriptFieldType::Uint, "uint", ""},
   TypeTag{ScriptFieldType::Long, "long", ""},
   TypeTag{ScriptFieldType::Ulong, "ulong", ""},
   TypeTag{ScriptFieldType::Float, "float", ""},
   TypeTag{ScriptFieldType::Double, "double", ""},
   TypeTag{ScriptFieldType::String, "string", ""},
   TypeTag{ScriptFieldType::Vector2, "Vector2", ""},
   TypeTag{ScriptFieldType::Vector3, "Vector3", ""},
   TypeTag{ScriptFieldType::Vector4, "Vector4", ""},
   TypeTag{ScriptFieldType::Quaternion, "Quaternion", ""},
   TypeTag{ScriptFieldType::Enum, "enum", ""},
   TypeTag{ScriptFieldType::Entity, "Entity", ""},
   TypeTag{ScriptFieldType::RigidBody, "RigidBody", "RigidBody"},
   TypeTag{ScriptFieldType::CharacterController, "CharacterController", "CharacterController"},
   TypeTag{ScriptFieldType::HingeJoint, "HingeJoint", "HingeJoint"},
   TypeTag{ScriptFieldType::SliderJoint, "SliderJoint", "SliderJoint"},
   TypeTag{ScriptFieldType::BallJoint, "BallJoint", "BallJoint"},
   TypeTag{ScriptFieldType::FixedJoint, "FixedJoint", "FixedJoint"},
   TypeTag{ScriptFieldType::DistanceJoint, "DistanceJoint", "DistanceJoint"},
   TypeTag{ScriptFieldType::WheelJoint, "WheelJoint", "WheelJoint"},
   TypeTag{ScriptFieldType::Prefab, "Prefab", ""},
   TypeTag{ScriptFieldType::Font, "Font", ""},
   TypeTag{ScriptFieldType::Texture, "Texture", ""},
   TypeTag{ScriptFieldType::Scene, "Scene", ""},
   TypeTag{ScriptFieldType::AudioClip, "AudioClip", ""},
   TypeTag{ScriptFieldType::Material, "Material", ""},
};


const TypeTag&
FindTypeTag(const ScriptFieldType type) {
   const auto found = std::ranges::find(s_TypeTags, type, &TypeTag::type);
   return found != s_TypeTags.end() ? *found : s_TypeTags.front();
}


// How many floats a vector type has, or 0 for any other type.
size_t
GetComponentCount(const ScriptFieldType type) {
   switch (type) {
      case ScriptFieldType::Vector2:
         return 2;
      case ScriptFieldType::Vector3:
         return 3;
      case ScriptFieldType::Vector4:
      case ScriptFieldType::Quaternion:
         return 4;
      default:
         return 0;
   }
}


// A number, or one JSON cannot hold, written as C# writes it: "NaN", "Infinity" or "-Infinity".
std::optional<double>
ReadNumber(const Json& value) {
   if (value.is_number()) {
      return value.get<double>();
   }
   if (value.is_string()) {
      const std::string& text = value.get_ref<const std::string&>();
      if (text == "NaN") {
         return std::numeric_limits<double>::quiet_NaN();
      }
      if (text == "Infinity") {
         return std::numeric_limits<double>::infinity();
      }
      if (text == "-Infinity") {
         return -std::numeric_limits<double>::infinity();
      }
   }
   return std::nullopt;
}


// An integer within [min, max], whether nlohmann holds it as signed or unsigned.
template<typename T>
std::optional<T>
ReadInteger(const Json& value) {
   if (value.is_number_unsigned()) {
      const uint64_t number = value.get<uint64_t>();
      if (number <= static_cast<uint64_t>(std::numeric_limits<T>::max())) {
         return static_cast<T>(number);
      }
   } else if (value.is_number_integer()) {
      const int64_t number = value.get<int64_t>();
      if (std::cmp_greater_equal(number, std::numeric_limits<T>::min()) && std::cmp_less_equal(number, std::numeric_limits<T>::max())) {
         return static_cast<T>(number);
      }
   }
   return std::nullopt;
}


// An Id as scene files write them: 16 hexadecimal digits, or "" for none.
std::optional<Id>
ReadId(const Json& value) {
   if (!value.is_string()) {
      return std::nullopt;
   }
   const std::string& text = value.get_ref<const std::string&>();
   Id id;
   if (text.empty()) {
      return id;
   }
   const char* end = text.data() + text.size();
   if (const auto [last, error] = std::from_chars(text.data(), end, id.Value, 16); error != std::errc{} || last != end) {
      return std::nullopt;
   }
   return id;
}


std::optional<ScriptValue>
ReadValue(const ScriptFieldType type, const Json& value) {
   switch (type) {
      case ScriptFieldType::Bool:
         return value.is_boolean() ? std::optional<ScriptValue>(value.get<bool>()) : std::nullopt;
      case ScriptFieldType::Int:
         if (const std::optional<int32_t> number = ReadInteger<int32_t>(value)) {
            return ScriptValue(static_cast<int64_t>(*number));
         }
         return std::nullopt;
      case ScriptFieldType::Uint:
         if (const std::optional<uint32_t> number = ReadInteger<uint32_t>(value)) {
            return ScriptValue(static_cast<uint64_t>(*number));
         }
         return std::nullopt;
      case ScriptFieldType::Long:
         if (const std::optional<int64_t> number = ReadInteger<int64_t>(value)) {
            return ScriptValue(*number);
         }
         return std::nullopt;
      case ScriptFieldType::Ulong:
         if (const std::optional<uint64_t> number = ReadInteger<uint64_t>(value)) {
            return ScriptValue(*number);
         }
         return std::nullopt;
      case ScriptFieldType::Float:
      case ScriptFieldType::Double:
         if (const std::optional<double> number = ReadNumber(value)) {
            return ScriptValue(*number);
         }
         return std::nullopt;
      case ScriptFieldType::String:
         // C# writes a null string as null.
         if (value.is_null()) {
            return ScriptValue(std::string());
         }
         return value.is_string() ? std::optional<ScriptValue>(value.get<std::string>()) : std::nullopt;
      case ScriptFieldType::Enum:
         return value.is_string() ? std::optional<ScriptValue>(value.get<std::string>()) : std::nullopt;
      case ScriptFieldType::Vector2:
      case ScriptFieldType::Vector3:
      case ScriptFieldType::Vector4:
      case ScriptFieldType::Quaternion: {
         const size_t count = GetComponentCount(type);
         if (!value.is_array() || value.size() != count) {
            return std::nullopt;
         }
         std::array<float, 4> components = {};
         for (size_t i = 0; i < count; ++i) {
            const std::optional<double> number = ReadNumber(value[i]);
            if (!number) {
               return std::nullopt;
            }
            components[i] = static_cast<float>(*number);
         }
         return ScriptValue(components);
      }
      case ScriptFieldType::Entity:
      case ScriptFieldType::RigidBody:
      case ScriptFieldType::CharacterController:
      case ScriptFieldType::HingeJoint:
      case ScriptFieldType::SliderJoint:
      case ScriptFieldType::BallJoint:
      case ScriptFieldType::FixedJoint:
      case ScriptFieldType::DistanceJoint:
      case ScriptFieldType::WheelJoint:
         if (const std::optional<Id> id = ReadId(value)) {
            return ScriptValue(*id);
         }
         return std::nullopt;
      case ScriptFieldType::Prefab:
      case ScriptFieldType::Font:
      case ScriptFieldType::Texture:
      case ScriptFieldType::Scene:
      case ScriptFieldType::AudioClip:
      case ScriptFieldType::Material:
         // An asset id as scene files write them: 32 hexadecimal digits, or "" for none.
         if (!value.is_string()) {
            return std::nullopt;
         }
         if (value.get_ref<const std::string&>().empty()) {
            return ScriptValue(Guid{});
         }
         if (const std::optional<Guid> id = ParseGuid(value.get_ref<const std::string&>())) {
            return ScriptValue(*id);
         }
         return std::nullopt;
   }
   return std::nullopt;
}


// A list's elements, every one of which must be of the type. C# writes a null list as null,
// which is read as an empty one.
std::optional<std::vector<ScriptValue>>
ReadItems(const ScriptFieldType type, const Json& value) {
   std::vector<ScriptValue> items;
   if (value.is_null()) {
      return items;
   }
   if (!value.is_array()) {
      return std::nullopt;
   }
   for (const Json& element : value) {
      std::optional<ScriptValue> item = ReadValue(type, element);
      if (!item) {
         return std::nullopt;
      }
      items.push_back(std::move(*item));
   }
   return items;
}


// A value of the tag's type, or a list of them.
std::optional<ScriptFieldValue>
ReadTaggedValue(const ScriptFieldTag& tag, const Json& value) {
   ScriptFieldValue field = MakeDefaultScriptFieldValue(tag.type);
   field.isList = tag.isList;
   if (tag.isList) {
      std::optional<std::vector<ScriptValue>> items = ReadItems(tag.type, value);
      if (!items) {
         return std::nullopt;
      }
      field.items = std::move(*items);
      return field;
   }
   std::optional<ScriptValue> single = ReadValue(tag.type, value);
   if (!single) {
      return std::nullopt;
   }
   field.value = std::move(*single);
   return field;
}


std::optional<ScriptFieldValue>
ReadEntry(const Json& entry) {
   if (!entry.is_object() || !entry.contains("type") || !entry["type"].is_string()) {
      return std::nullopt;
   }
   const std::optional<ScriptFieldTag> tag = ParseScriptFieldTag(entry["type"].get_ref<const std::string&>());
   if (!tag || !entry.contains("value")) {
      return std::nullopt;
   }
   return ReadTaggedValue(*tag, entry["value"]);
}


Json
WriteNonFinite(const double value) {
   return std::isnan(value) ? "NaN" : (value > 0.0 ? "Infinity" : "-Infinity");
}


// A float as the shortest decimal that reads back as the same float, as C# writes it: 0.1f is
// "0.1", where widening it to a double first would write "0.10000000149011612".
Json
WriteFloat(const float value) {
   if (!std::isfinite(value)) {
      return WriteNonFinite(value);
   }
   const std::string text = std::format("{}", value);
   double number = 0.0;
   std::from_chars(text.data(), text.data() + text.size(), number);
   return number;
}


Json
WriteValue(const ScriptFieldType type, const ScriptValue& value) {
   switch (type) {
      case ScriptFieldType::Bool:
         return std::get<bool>(value);
      case ScriptFieldType::Int:
      case ScriptFieldType::Long:
         return std::get<int64_t>(value);
      case ScriptFieldType::Uint:
      case ScriptFieldType::Ulong:
         return std::get<uint64_t>(value);
      case ScriptFieldType::Float:
         return WriteFloat(static_cast<float>(std::get<double>(value)));
      case ScriptFieldType::Double: {
         const double number = std::get<double>(value);
         return std::isfinite(number) ? Json(number) : WriteNonFinite(number);
      }
      case ScriptFieldType::String:
      case ScriptFieldType::Enum:
         return std::get<std::string>(value);
      case ScriptFieldType::Vector2:
      case ScriptFieldType::Vector3:
      case ScriptFieldType::Vector4:
      case ScriptFieldType::Quaternion: {
         const std::array<float, 4>& components = std::get<std::array<float, 4>>(value);
         Json array = Json::array();
         for (size_t i = 0; i < GetComponentCount(type); ++i) {
            array.push_back(WriteFloat(components[i]));
         }
         return array;
      }
      case ScriptFieldType::Entity:
      case ScriptFieldType::RigidBody:
      case ScriptFieldType::CharacterController:
      case ScriptFieldType::HingeJoint:
      case ScriptFieldType::SliderJoint:
      case ScriptFieldType::BallJoint:
      case ScriptFieldType::FixedJoint:
      case ScriptFieldType::DistanceJoint:
      case ScriptFieldType::WheelJoint: {
         const Id id = std::get<Id>(value);
         return id.Value == 0 ? std::string() : std::format("{}", id);
      }
      case ScriptFieldType::Prefab:
      case ScriptFieldType::Font:
      case ScriptFieldType::Texture:
      case ScriptFieldType::Scene:
      case ScriptFieldType::AudioClip:
      case ScriptFieldType::Material: {
         const Guid id = std::get<Guid>(value);
         return id.IsNull() ? std::string() : std::format("{}", id);
      }
   }
   return nullptr;
}


Json
WriteEntry(const ScriptFieldValue& field) {
   Json value;
   if (field.isList) {
      value = Json::array();
      for (const ScriptValue& item : field.items) {
         value.push_back(WriteValue(field.type, item));
      }
   } else {
      value = WriteValue(field.type, field.value);
   }
   return Json{{"type", MakeScriptFieldTag(field.type, field.isList)}, {"value", std::move(value)}};
}


// Fields as an object, or nothing if it is not one.
std::optional<Json>
ParseFields(const std::string_view fields) {
   if (fields.empty()) {
      return Json::object();
   }
   Json json = Json::parse(fields, nullptr, false);
   if (!json.is_object()) {
      return std::nullopt;
   }
   return json;
}


std::string
WriteFields(const Json& fields) {
   return fields.empty() ? std::string() : fields.dump();
}


// A label for a C# field's name: the property's name for an auto-property's hidden field
// ("<Speed>k__BackingField"), without a leading underscore or m_, in words ("Walk Speed").
std::string
MakeFieldLabel(std::string_view name) {
   if (name.starts_with('<')) {
      if (const size_t end = name.find('>'); end != std::string_view::npos) {
         name = name.substr(1, end - 1);
      }
   }
   if (name.starts_with("m_")) {
      name.remove_prefix(2);
   }
   while (name.starts_with('_')) {
      name.remove_prefix(1);
   }
   return MakeDisplayLabel(name);
}

}


std::string_view
GetScriptFieldTag(const ScriptFieldType type) {
   return FindTypeTag(type).tag;
}


std::optional<ScriptFieldType>
FindScriptFieldType(const std::string_view tag) {
   const auto found = std::ranges::find(s_TypeTags, tag, &TypeTag::tag);
   if (found == s_TypeTags.end()) {
      return std::nullopt;
   }
   return found->type;
}


std::string
MakeScriptFieldTag(const ScriptFieldType type, const bool isList) {
   std::string tag(GetScriptFieldTag(type));
   if (isList) {
      tag += "[]";
   }
   return tag;
}


std::optional<ScriptFieldTag>
ParseScriptFieldTag(std::string_view tag) {
   const bool isList = tag.ends_with("[]");
   if (isList) {
      tag.remove_suffix(2);
   }
   const std::optional<ScriptFieldType> type = FindScriptFieldType(tag);
   if (!type) {
      return std::nullopt;
   }
   return ScriptFieldTag{.type = *type, .isList = isList};
}


bool
IsScriptAssetFieldType(const ScriptFieldType type) {
   return type == ScriptFieldType::Prefab || type == ScriptFieldType::Font || type == ScriptFieldType::Texture || type == ScriptFieldType::Scene || type == ScriptFieldType::AudioClip || type == ScriptFieldType::Material;
}


AssetType
GetScriptAssetFieldType(const ScriptFieldType type) {
   switch (type) {
      case ScriptFieldType::Font:
         return AssetType::Font;
      case ScriptFieldType::Texture:
         return AssetType::Texture;
      case ScriptFieldType::Scene:
         return AssetType::Scene;
      case ScriptFieldType::AudioClip:
         return AssetType::AudioClip;
      case ScriptFieldType::Material:
         return AssetType::Material;
      default:
         return AssetType::Prefab;
   }
}


bool
IsScriptEntityType(const ScriptFieldType type) {
   return type == ScriptFieldType::Entity || !GetScriptViewComponent(type).empty();
}


std::string_view
GetScriptViewComponent(const ScriptFieldType type) {
   return FindTypeTag(type).component;
}


ScriptFieldValue
MakeDefaultScriptFieldValue(const ScriptFieldType type) {
   ScriptFieldValue field{.type = type};
   switch (type) {
      case ScriptFieldType::Bool:
         field.value = false;
         break;
      case ScriptFieldType::Int:
      case ScriptFieldType::Long:
         field.value = int64_t{0};
         break;
      case ScriptFieldType::Uint:
      case ScriptFieldType::Ulong:
         field.value = uint64_t{0};
         break;
      case ScriptFieldType::Float:
      case ScriptFieldType::Double:
         field.value = 0.0;
         break;
      case ScriptFieldType::String:
      case ScriptFieldType::Enum:
         field.value = std::string();
         break;
      case ScriptFieldType::Vector2:
      case ScriptFieldType::Vector3:
      case ScriptFieldType::Vector4:
         field.value = std::array<float, 4>{};
         break;
      case ScriptFieldType::Quaternion:
         field.value = std::array<float, 4>{0.0f, 0.0f, 0.0f, 1.0f};
         break;
      case ScriptFieldType::Prefab:
      case ScriptFieldType::Font:
      case ScriptFieldType::Texture:
      case ScriptFieldType::Scene:
      case ScriptFieldType::AudioClip:
      case ScriptFieldType::Material:
         field.value = Guid{};
         break;
      default:
         field.value = Id{};
         break;
   }
   return field;
}


std::optional<std::vector<ScriptFieldEntry>>
ReadScriptFields(const std::string_view fields) {
   const std::optional<Json> json = ParseFields(fields);
   if (!json) {
      return std::nullopt;
   }
   std::vector<ScriptFieldEntry> entries;
   for (const auto& [name, entry] : json->items()) {
      ScriptFieldEntry& read = entries.emplace_back();
      read.name = name;
      if (entry.is_object() && entry.contains("type") && entry["type"].is_string()) {
         read.tag = entry["type"].get<std::string>();
      }
      read.value = ReadEntry(entry);
      read.text = entry.is_object() && entry.contains("value") ? entry["value"].dump() : entry.dump();
   }
   return entries;
}


std::string
WriteScriptFieldValue(const ScriptFieldValue& value) {
   return WriteEntry(value).dump();
}


std::string
SetScriptField(const std::string_view fields, const std::string_view name, const ScriptFieldValue& value) {
   std::optional<Json> json = ParseFields(fields);
   if (!json) {
      return std::string(fields);
   }
   (*json)[std::string(name)] = WriteEntry(value);
   return WriteFields(*json);
}


std::string
RemoveScriptField(const std::string_view fields, const std::string_view name) {
   std::optional<Json> json = ParseFields(fields);
   if (!json) {
      return std::string(fields);
   }
   json->erase(std::string(name));
   return WriteFields(*json);
}


bool
ScriptFieldDescription::Accepts(const ScriptFieldEntry& entry) const {
   if (!entry.value || entry.value->type != type || entry.value->isList != isList) {
      return false;
   }
   if (type != ScriptFieldType::Enum) {
      return true;
   }
   const auto isValue = [this](const ScriptValue& value) {
      return std::ranges::contains(enumValues, std::get<std::string>(value));
   };
   return isList ? std::ranges::all_of(entry.value->items, isValue) : isValue(entry.value->value);
}


const ScriptFieldDescription*
ScriptClassDescription::FindField(const std::string_view fieldName) const {
   const auto found = std::ranges::find(fields, fieldName, &ScriptFieldDescription::name);
   return found != fields.end() ? &*found : nullptr;
}


ScriptClassDescription
ParseScriptClassDescription(std::string className, const std::string_view fields) {
   ScriptClassDescription description{.name = std::move(className)};
   const Json json = Json::parse(fields, nullptr, false);
   if (!json.is_array()) {
      PKZL_CORE_LOG_ERROR("The description of script class {}'s fields is not a JSON array", description.name);
      return description;
   }
   for (const Json& field : json) {
      const bool isNamed = field.is_object() && field.contains("name") && field["name"].is_string();
      const std::optional<ScriptFieldTag> tag = isNamed && field.contains("type") && field["type"].is_string() ? ParseScriptFieldTag(field["type"].get_ref<const std::string&>()) : std::nullopt;
      if (!tag) {
         PKZL_CORE_LOG_ERROR("Script class {} describes a field the engine cannot read: {}", description.name, field.dump());
         continue;
      }
      ScriptFieldDescription& described = description.fields.emplace_back();
      described.name = field["name"].get<std::string>();
      described.label = MakeFieldLabel(described.name);
      described.type = tag->type;
      described.isList = tag->isList;
      described.defaultValue = MakeDefaultScriptFieldValue(tag->type);
      described.defaultValue.isList = tag->isList;
      if (field.contains("default")) {
         if (std::optional<ScriptFieldValue> value = ReadTaggedValue(*tag, field["default"])) {
            described.defaultValue = std::move(*value);
         }
      }
      if (field.contains("enumValues") && field["enumValues"].is_array()) {
         for (const Json& name : field["enumValues"]) {
            if (name.is_string()) {
               described.enumValues.push_back(name.get<std::string>());
            }
         }
      }
      if (field.contains("min") && field.contains("max") && field["min"].is_number() && field["max"].is_number()) {
         described.min = field["min"].get<float>();
         described.max = field["max"].get<float>();
      }
      if (field.contains("units") && field["units"].is_string()) {
         described.units = field["units"].get<std::string>();
      }
      if (field.contains("tooltip") && field["tooltip"].is_string()) {
         described.tooltip = field["tooltip"].get<std::string>();
      }
   }
   return description;
}

}
