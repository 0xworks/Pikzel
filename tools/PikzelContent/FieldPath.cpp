#include "PikzelContent/FieldPath.h"
#include "Pikzel/Core/Reflection.h"
#include "PikzelContent/ContentLookup.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <format>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace Pikzel {

namespace {

std::pair<std::string_view, std::string_view>
SplitAtDot(const std::string_view text) {
   const std::size_t dot = text.find('.');
   return dot == std::string_view::npos ? std::pair(text, std::string_view()) : std::pair(text.substr(0, dot), text.substr(dot + 1));
}


// The type of the values in a map field, or nothing if the field is not a map.
std::optional<FieldType>
GetMapValueType(const FieldType type) {
   switch (type) {
      case FieldType::FloatMap:
         return FieldType::Float;
      case FieldType::GuidMap:
         return FieldType::Guid;
      case FieldType::IdMap:
         return FieldType::Id;
      case FieldType::Vector3Map:
         return FieldType::Vector3;
      case FieldType::QuaternionMap:
         return FieldType::Quaternion;
      default:
         return std::nullopt;
   }
}


std::size_t
ParseIndex(const std::string_view text, const std::string_view what) {
   std::size_t index = 0;
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), index);
   if (error != std::errc() || end != text.data() + text.size()) {
      throw std::runtime_error(std::format("'{}' is a list, so say which element by its index, from 0, not '{}'", what, text));
   }
   return index;
}


const FieldDescription&
FindElementField(const FieldDescription& list, const std::string_view name, const std::string_view what) {
   const auto found = std::ranges::find(list.elementFields, name, &FieldDescription::name);
   if (found == list.elementFields.end()) {
      throw std::runtime_error(std::format("an element of '{}' has no field '{}', only: {}", what, name, ListFieldNames(list.elementFields)));
   }
   return *found;
}


Json ParseValue(FieldType type, const FieldSettings& settings, std::string_view text, std::string_view what, const ValueContext& context);


void ResolveNames(const FieldDescription& field, Json& value, std::string_view what, const ValueContext& context);


// As ResolveNames, in one element of a list field.
void
ResolveElementNames(const FieldDescription& list, Json& element, const std::string_view what, const ValueContext& context) {
   for (const FieldDescription& field : list.elementFields) {
      if (element.is_object() && element.contains(field.name)) {
         ResolveNames(field, element[std::string(field.name)], std::format("{}.{}", what, field.name), context);
      }
   }
}


// Puts ids in the place of the names of assets and entities in value, the JSON of a field that holds
// several values.
void
ResolveNames(const FieldDescription& field, Json& value, const std::string_view what, const ValueContext& context) {
   if (field.type == FieldType::List && value.is_array()) {
      for (std::size_t i = 0; i < value.size(); ++i) {
         ResolveElementNames(field, value[i], std::format("{}[{}]", what, i), context);
      }
      return;
   }
   const FieldType type = GetMapValueType(field.type).value_or(field.type);
   if (type != FieldType::Guid && type != FieldType::Id) {
      return;
   }
   if (value.is_string()) {
      value = ParseValue(type, field.settings, value.get<std::string>(), what, context);
   } else if (value.is_object()) {
      for (const auto& [key, entry] : value.items()) {
         if (entry.is_string()) {
            entry = ParseValue(type, field.settings, entry.get<std::string>(), std::format("{}.{}", what, key), context);
         }
      }
   }
}


Json
ParseValue(const FieldType type, const FieldSettings& settings, const std::string_view text, const std::string_view what, const ValueContext& context) {
   const bool isNone = text.empty() || text == "none";
   switch (type) {
      case FieldType::String:
      case FieldType::Path:
      case FieldType::Enum:
         return std::string(text);
      case FieldType::Guid:
         if (isNone) {
            return "";
         }
         if (settings.hint == FieldHint::Asset) {
            return std::format("{}", ResolveAsset(context.lookup, text, settings.assetType.empty() ? context.assetType : settings.assetType).id);
         }
         return std::string(text);
      case FieldType::Id:
         if (isNone) {
            return "";
         }
         if (settings.hint == FieldHint::Entity && context.resolveEntity) {
            return std::format("{}", context.resolveEntity(text));
         }
         return std::string(text);
      default: {
         Json value = ParseLooseJson(text);
         if (value.is_discarded()) {
            throw std::runtime_error(std::format("'{}' is a {}, which '{}' is not", what, GetFieldTypeName(type), text));
         }
         return value;
      }
   }
}


// Sets value, the JSON of a field, or the part of it at path. Null is a field with no value yet.
void
SetJsonAt(const FieldDescription& field, Json& value, const std::string_view path, const std::string_view text, const std::string_view what, const ValueContext& context) {
   if (path.empty()) {
      value = ParseValue(field.type, field.settings, text, what, context);
      if (value.is_array() || value.is_object()) {
         ResolveNames(field, value, what, context);
      }
      return;
   }
   if (const std::optional<FieldType> valueType = GetMapValueType(field.type)) {
      value[std::string(path)] = ParseValue(*valueType, field.settings, text, std::format("{}.{}", what, path), context);
      return;
   }
   if (field.type != FieldType::List) {
      throw std::runtime_error(std::format("'{}' is a {}, with nothing named '{}' in it", what, GetFieldTypeName(field.type), path));
   }
   const auto [indexText, rest] = SplitAtDot(path);
   const std::size_t index = ParseIndex(indexText, what);
   if (value.is_null()) {
      value = Json::array();
   }
   if (index > value.size()) {
      throw std::runtime_error(std::format("'{}' has {} elements, so the next is {}, not {}", what, value.size(), value.size(), index));
   }
   if (index == value.size()) {
      value.push_back(Json::object());
   }
   const std::string elementWhat = std::format("{}[{}]", what, index);
   if (rest.empty()) {
      value[index] = ParseLooseJson(text);
      if (!value[index].is_object()) {
         throw std::runtime_error(std::format("'{}' must be a JSON object, not '{}'", elementWhat, text));
      }
      ResolveElementNames(field, value[index], elementWhat, context);
      return;
   }
   const auto [name, elementPath] = SplitAtDot(rest);
   const FieldDescription& elementField = FindElementField(field, name, what);
   SetJsonAt(elementField, value[index][std::string(name)], elementPath, text, std::format("{}.{}", elementWhat, name), context);
}


std::optional<Json>
ReadJsonAt(const FieldDescription& field, const Json& value, const std::string_view path, const std::string_view what) {
   if (path.empty()) {
      return value;
   }
   if (GetMapValueType(field.type)) {
      const auto found = value.find(std::string(path));
      return found != value.end() ? std::optional(*found) : std::nullopt;
   }
   if (field.type != FieldType::List) {
      throw std::runtime_error(std::format("'{}' is a {}, with nothing named '{}' in it", what, GetFieldTypeName(field.type), path));
   }
   const auto [indexText, rest] = SplitAtDot(path);
   const std::size_t index = ParseIndex(indexText, what);
   if (rest.empty()) {
      return index < value.size() ? std::optional(value[index]) : std::nullopt;
   }
   const auto [name, elementPath] = SplitAtDot(rest);
   const FieldDescription& elementField = FindElementField(field, name, what);
   if (index >= value.size() || !value[index].contains(std::string(name))) {
      return std::nullopt;
   }
   return ReadJsonAt(elementField, value[index][std::string(name)], elementPath, std::format("{}[{}].{}", what, index, name));
}


void
CollectUnknownKeys(const FieldDescription& field, const Json& value, const std::string_view what, std::vector<std::string>& unknown) {
   if (field.type != FieldType::List || !value.is_array()) {
      return;
   }
   for (std::size_t i = 0; i < value.size(); ++i) {
      if (!value[i].is_object()) {
         continue;
      }
      for (const auto& [key, elementValue] : value[i].items()) {
         const std::string elementWhat = std::format("{}[{}].{}", what, i, key);
         const auto elementField = std::ranges::find(field.elementFields, key, &FieldDescription::name);
         if (elementField == field.elementFields.end() || !elementField->settings.isSaved) {
            unknown.push_back(elementWhat);
         } else {
            CollectUnknownKeys(*elementField, elementValue, elementWhat, unknown);
         }
      }
   }
}

}


std::string_view
ContentTarget::GetFirst() const {
   return SplitAtDot(member).first;
}


std::string_view
ContentTarget::GetRest() const {
   return SplitAtDot(member).second;
}


ContentTarget
ParseTarget(const std::string_view text) {
   const std::size_t colon = text.rfind(':');
   ContentTarget target{.text = std::string(text), .owner = std::string(text.substr(0, colon))};
   if (colon != std::string_view::npos) {
      target.member = text.substr(colon + 1);
   }
   if (target.owner.empty() || (colon != std::string_view::npos && target.member.empty()) || target.member.starts_with('.') || target.member.ends_with('.')) {
      throw std::runtime_error(std::format("'{}' is not a target, such as Player, Player:Light or Player:Light.intensity", text));
   }
   return target;
}


std::optional<Json>
ReadFieldAt(const FieldDescription& field, const void* object, const std::string_view path, const std::string_view what, const std::filesystem::path& baseDirectory) {
   if (IsFieldValueAbsent(field, object)) {
      return std::nullopt;
   }
   return ReadJsonAt(field, WriteField(field, object, baseDirectory), path, what);
}


void
SetFieldAt(const FieldDescription& field, void* object, const std::string_view path, const std::string_view text, const std::string_view what, const ValueContext& context) {
   Json value;
   if (!path.empty() && !IsFieldValueAbsent(field, object)) {
      value = WriteField(field, object, context.baseDirectory);
   }
   SetJsonAt(field, value, path, text, what, context);
   if (const std::vector<std::string> unknown = FindUnknownKeys(field, value, what); !unknown.empty()) {
      throw std::runtime_error(std::format("there is no field '{}'", unknown.front()));
   }
   ReadField(field, value, object, what, context.baseDirectory);
}


void
ResetFieldAt(const FieldDescription& field, void* object, const void* defaults, const std::string_view path, const std::string_view what, const std::filesystem::path& baseDirectory) {
   if (path.empty()) {
      if (!IsFieldValueAbsent(field, defaults)) {
         ReadField(field, WriteField(field, defaults, baseDirectory), object, what, baseDirectory);
      } else if (field.type == FieldType::OptionalFloat) {
         field.Get<std::optional<float>>(object).reset();
      } else {
         field.Get<std::string>(object).clear();
      }
      return;
   }
   if (field.type == FieldType::List) {
      const std::size_t index = ParseIndex(path, what);
      if (index >= field.GetListSize(object)) {
         throw std::runtime_error(std::format("'{}' has no element {}", what, index));
      }
      field.EraseListElement(object, index);
      return;
   }
   Json value = WriteField(field, object, baseDirectory);
   if (!GetMapValueType(field.type) || value.erase(std::string(path)) == 0) {
      throw std::runtime_error(std::format("'{}' has nothing named '{}' in it", what, path));
   }
   ReadField(field, value, object, what, baseDirectory);
}


Json
ParseLooseJson(const std::string_view text) {
   Json value = Json::parse(text, nullptr, false);
   if (value.is_discarded() && text.contains(',')) {
      value = Json::parse(std::format("[{}]", text), nullptr, false);
   }
   return value;
}


std::vector<std::string>
ParseNameList(const std::string_view text) {
   std::vector<std::string> names;
   const Json json = Json::parse(text, nullptr, false);
   if (json.is_array()) {
      for (const Json& name : json) {
         if (!name.is_string()) {
            throw std::runtime_error(std::format("'{}' is not a list of names", text));
         }
         names.push_back(name.get<std::string>());
      }
      return names;
   }
   const auto trim = [](std::string_view name) {
      const std::size_t start = std::min(name.find_first_not_of(" \t\r"), name.size());
      name.remove_prefix(start);
      return name.substr(0, name.find_last_not_of(" \t\r") + 1);
   };
   if (trim(text).empty() || trim(text) == "none") {
      return names;
   }
   for (const auto part : std::views::split(text, ',')) {
      names.emplace_back(trim(std::string_view(part)));
   }
   return names;
}


std::vector<std::string>
FindUnknownKeys(const FieldDescription& field, const Json& value, const std::string_view what) {
   std::vector<std::string> unknown;
   CollectUnknownKeys(field, value, what, unknown);
   return unknown;
}


std::string
ListFieldNames(const std::vector<FieldDescription>& fields) {
   std::string names;
   for (const FieldDescription& field : fields) {
      if (field.settings.isSaved) {
         names += std::format("{}{}", names.empty() ? "" : ", ", field.name);
      }
   }
   return names;
}

}
