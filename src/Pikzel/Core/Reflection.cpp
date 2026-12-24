#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Core/Assert.h"

#include <cctype>

namespace Pikzel {

std::string
MakeDisplayLabel(const std::string_view name) {
   std::string label;
   label.reserve(name.size() + 4);
   for (std::size_t i = 0; i < name.size(); ++i) {
      const unsigned char c = static_cast<unsigned char>(name[i]);
      // A capital letter starts a new word, unless it follows another capital, as in "HDR".
      if (i > 0 && std::isupper(c) && !std::isupper(static_cast<unsigned char>(name[i - 1]))) {
         label += ' ';
      }
      label += static_cast<char>(i == 0 ? std::toupper(c) : c);
   }
   return label;
}


std::string_view
GetFieldTypeName(const FieldType type) {
   switch (type) {
      case FieldType::Bool:
         return "Bool";
      case FieldType::Float:
         return "Float";
      case FieldType::Uint32:
         return "Uint32";
      case FieldType::String:
         return "String";
      case FieldType::Path:
         return "Path";
      case FieldType::Float3:
         return "Float3";
      case FieldType::OptionalFloat:
         return "OptionalFloat";
      case FieldType::Vector3:
         return "Vector3";
      case FieldType::Quaternion:
         return "Quaternion";
      case FieldType::Enum:
         return "Enum";
      case FieldType::Guid:
         return "Guid";
      case FieldType::Id:
         return "Id";
      case FieldType::FloatMap:
         return "FloatMap";
      case FieldType::GuidMap:
         return "GuidMap";
      case FieldType::IdMap:
         return "IdMap";
      case FieldType::Vector3Map:
         return "Vector3Map";
      case FieldType::QuaternionMap:
         return "QuaternionMap";
      case FieldType::List:
         return "List";
      case FieldType::JsonObject:
         return "JsonObject";
   }
   return {};
}


std::size_t
FieldDescription::GetListSize(const void* object) const {
   PKZL_CORE_ASSERT(type == FieldType::List, "GetListSize() on a field that is not a List");
   return getListSize(access(const_cast<void*>(object)));
}


void*
FieldDescription::GetListElement(void* object, const std::size_t index) const {
   PKZL_CORE_ASSERT(type == FieldType::List, "GetListElement() on a field that is not a List");
   PKZL_CORE_ASSERT(index < GetListSize(object), "GetListElement() past the end of the list");
   return getListElement(access(object), index);
}


const void*
FieldDescription::GetListElement(const void* object, const std::size_t index) const {
   return GetListElement(const_cast<void*>(object), index);
}


void
FieldDescription::ResizeList(void* object, const std::size_t size) const {
   PKZL_CORE_ASSERT(type == FieldType::List, "ResizeList() on a field that is not a List");
   resizeList(access(object), size);
}


void
FieldDescription::EraseListElement(void* object, const std::size_t index) const {
   PKZL_CORE_ASSERT(type == FieldType::List, "EraseListElement() on a field that is not a List");
   PKZL_CORE_ASSERT(index < GetListSize(object), "EraseListElement() past the end of the list");
   eraseListElement(access(object), index);
}


int64_t
FieldDescription::GetEnum(const void* object) const {
   PKZL_CORE_ASSERT(type == FieldType::Enum, "GetEnum() on a field that is not an Enum");
   return loadEnum(access(const_cast<void*>(object)));
}


void
FieldDescription::SetEnum(void* object, const int64_t value) const {
   PKZL_CORE_ASSERT(type == FieldType::Enum, "SetEnum() on a field that is not an Enum");
   storeEnum(access(object), value);
}


std::string_view
FieldDescription::GetEnumName(const int64_t value) const {
   for (const EnumValue& enumValue : settings.enumValues) {
      if (enumValue.value == value) {
         return enumValue.name;
      }
   }
   return {};
}


std::optional<int64_t>
FieldDescription::FindEnumValue(const std::string_view enumName) const {
   for (const EnumValue& enumValue : settings.enumValues) {
      if (enumValue.name == enumName) {
         return enumValue.value;
      }
   }
   return std::nullopt;
}

}
