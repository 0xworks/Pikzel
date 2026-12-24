#pragma once

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"

#include <rtm/quatf.h>
#include <rtm/types.h>
#include <rtm/vector4f.h>

#include <array>
#include <concepts>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

// Field reflection: descriptions of a struct's data members, so that code can work with the
// fields of a struct it does not know about.
//
// C++23 has no reflection of its own (static reflection is coming in C++26), so the
// descriptions are written by hand, one line per field:
//
//    MakeField<&Light::Intensity>("intensity", {.min = 0.0f, .unit = "cd"})
//
// Each description records the field's name, its type as one of a small set of FieldTypes,
// some hints for tools (a label, limits, units), and a function that finds the field inside
// an object. Code that handles every field the same way, such as a serializer or a property
// editor, switches on the FieldType, and needs a case for each FieldType rather than for each
// field of each struct.
//
// Why a runtime table rather than compile-time machinery (tuples of member pointers visited
// with generic lambdas)? A table can be stored, searched by name and walked by code that is
// not a template, which is what tools need: an undo command that remembers "Light.intensity",
// a script setting a field by name, a property panel walking whatever component is selected.
// The cost is a switch and an indirect call per field access, which is nothing next to
// parsing JSON or drawing a widget. Code that needs a field fast uses the member directly.
//
// FieldType is a closed set on purpose. Each new type means a case in every tool, so types
// are added when a component needs one, not in advance.
//
// A FieldType says how a value is stored and saved, not what it means: that is what
// FieldHint is for. A Float3 may be a color; a Guid may name an asset, and an Id an entity.
// Keeping meaning in hints keeps reflection, and everything built on it, such as node graphs,
// free of any subsystem above Core: it knows Guids and Ids, not assets and entities.
namespace Pikzel {

enum class FieldType {
   Bool,
   Float,
   Uint32,
   String,
   Path,          // std::filesystem::path, saved relative to the file it is saved in
   Float3,        // std::array<float, 3>
   OptionalFloat, // std::optional<float>, where absent means "not set" (such as "no limit")
   Vector3,       // rtm::vector4f with w unused
   Quaternion,    // rtm::quatf, a rotation
   Enum,          // any enum, with its values named by FieldSettings::enumValues
   Guid,          // Pikzel::Guid, saved as 32 hexadecimal digits; null means none
   Id,            // Pikzel::Id, saved as 16 hexadecimal digits; zero means none
   FloatMap,      // std::map<std::string, float>, numbers by name, such as values for a graph's inputs
   GuidMap,       // std::map<std::string, Guid>, ids by name, such as clips for a graph's clip inputs
   IdMap,         // std::map<std::string, Id>, ids by name, such as entities for a graph's target inputs
   Vector3Map,    // std::map<std::string, rtm::vector4f>, Vector3s by name, such as values for a graph's Vector3 inputs
   QuaternionMap, // std::map<std::string, rtm::quatf>, rotations by name, likewise
   List,          // std::vector of a struct whose own fields are described (FieldDescription::elementFields)
   JsonObject,    // std::string holding the text of a JSON object, saved as the object itself; empty means {}
};

// The FieldType's name as written in its declaration, such as "Float3". Node graphs use these
// as the names of the pin types for values of each FieldType.
std::string_view GetFieldTypeName(FieldType type);

// How tools should present a field, where its type alone does not say.
enum class FieldHint {
   None,
   Color,          // a Float3 holding a linear RGB color
   Angle,          // a Float holding an angle in radians, shown in degrees
   Asset,          // a Guid naming an asset (see Asset/AssetId.h), or a GuidMap of them
   Entity,         // an Id naming an entity in the same scene, or an IdMap of them
   GraphInput,     // a String naming a graph input of the node graph it is in (see Graph/Graph.h)
   Joint,          // a String naming a joint of a skeleton, which tools may know of and list
   CollisionLayer, // a Uint32 naming a collision layer by index, which tools show by its name
   ScriptClass,    // a String naming a script class by its full name, which tools may know of and list
};

// The name of one value of an enum, for saving it as text and choosing it from a list.
struct EnumValue {
   std::string_view name;
   int64_t value = 0;
};

// The optional parts of a field's description. Strings are views, so they must outlive the
// description: normally they are string literals.
struct FieldSettings {
   // Shown in tools. Empty means one made from the field's name: "innerConeAngle" is shown as
   // "Inner Cone Angle".
   std::string_view label;
   // Shown in tools on hovering over the label: what the field means, where its name alone does
   // not say. Empty for none.
   std::string_view tooltip;
   FieldHint hint = FieldHint::None;
   // Limits for editing, in the field's own units (radians for an Angle). min == max means no
   // limits. They guide tools; nothing enforces them on loading or in code.
   float min = 0.0f;
   float max = 0.0f;
   // Change per pixel dragged in the editor. Zero means the editor's default.
   float speed = 0.0f;
   // Appended to the value in tools, such as "m" or "lux".
   std::string_view unit;
   // Whether the editor drags the value on a logarithmic scale, in proportion to the value
   // rather than by a fixed step, for values that span orders of magnitude, such as forces or
   // masses. Needs both limits; speed is then the fraction of the logarithmic range per pixel.
   bool isLogarithmic = false;
   // Whether the field is saved. Runtime-only state, which means nothing in another run of the
   // program, is not.
   bool isSaved = true;
   // Whether tools may change the field. Fields that are not are shown but not edited.
   bool isEditable = true;
   // Whether loading fails when the field is absent. Normally an absent field keeps its default.
   bool isRequired = false;
   // Whether C# scripts see the field, through the component wrappers generated from the
   // registry (see "Component access" in docs/Scripting.md). Off for state that is the engine's
   // own business. Only some field types can be seen at all; this cannot add others.
   bool isScriptVisible = true;
   // For an Enum field: the name of each value. Must outlive the description.
   std::span<const EnumValue> enumValues;
   // For an Asset field: the type of asset it names, as tools name asset types ("skeleton"), for
   // them to offer only assets of that type. A name rather than a type, as Core knows nothing of
   // asset types. Empty for any type.
   std::string_view assetType;
};

// Makes a label for people from a name in camelCase or PascalCase: "meshIndex" becomes
// "Mesh Index", "MeshInstance" becomes "Mesh Instance".
std::string MakeDisplayLabel(std::string_view name);

// One data member of a struct. Build these with MakeField, MakeVector3Field,
// MakeQuaternionField or MakeListField (below), which fill in the type and the access functions
// so they cannot disagree with the member.
struct FieldDescription {
   // The field's name in saved data and when it is looked up by name.
   std::string_view name;
   // The field's name for people: settings.label, or one made from name.
   std::string label;
   FieldType type = FieldType::Float;
   FieldSettings settings;

   // Returns the address of the field inside an object of the struct it belongs to.
   void* (*access)(void* object) = nullptr;

   // For Enum fields: read and write the field (given its address) as a 64-bit integer, so
   // that enums of any underlying type can be handled the same way.
   int64_t (*loadEnum)(const void* field) = nullptr;
   void (*storeEnum)(void* field, int64_t value) = nullptr;

   // For List fields: the fields of the struct each element is, and functions that work on the
   // std::vector (given its address) without naming its element type, as loadEnum does for an
   // enum. A std::vector may hold a type that is not yet complete, which is what lets a
   // FieldDescription hold the descriptions of its elements' fields.
   std::vector<FieldDescription> elementFields;
   std::size_t (*getListSize)(const void* field) = nullptr;
   void (*resizeList)(void* field, std::size_t size) = nullptr;
   void (*eraseListElement)(void* field, std::size_t index) = nullptr;
   void* (*getListElement)(void* field, std::size_t index) = nullptr;

   // The field's value inside object, as T. T must match the field's type: float for a Float,
   // rtm::vector4f for a Vector3, and so on.
   template<typename T>
   T& Get(void* object) const;

   template<typename T>
   const T& Get(const void* object) const;

   int64_t GetEnum(const void* object) const;
   void SetEnum(void* object, int64_t value) const;

   // For List fields, given the object the list is a field of: the number of elements, an
   // element (an object of the struct elementFields describe), and changing the number of
   // elements. New elements are default-constructed.
   std::size_t GetListSize(const void* object) const;
   void* GetListElement(void* object, std::size_t index) const;
   const void* GetListElement(const void* object, std::size_t index) const;
   void ResizeList(void* object, std::size_t size) const;
   void EraseListElement(void* object, std::size_t index) const;

   // The name of an enum value, or an empty view if the value has none.
   std::string_view GetEnumName(int64_t value) const;
   std::optional<int64_t> FindEnumValue(std::string_view enumName) const;
};

namespace Detail {

template<typename T>
struct MemberPointerTraits;

template<typename Class, typename Member>
struct MemberPointerTraits<Member Class::*> {
   using ClassType = Class;
};

// The struct that a chain of member pointers starts from: for &Camera::Settings,
// &CameraSettings::FieldOfView, that is Camera. (A struct does the work, because an alias template
// cannot split a pack into its first element and the rest.)
template<auto First, auto... Rest>
struct FirstMember {
   using OwnerType = MemberPointerTraits<decltype(First)>::ClassType;
};

template<auto... Members>
using OwnerOf = FirstMember<Members...>::OwnerType;

// Follows a chain of member pointers from object: (object.*First).*Second, and so on. A chain
// of more than one member describes a field of a nested struct, such as a MeshInstance's
// Source.Model, which saves as a field of MeshInstance itself.
//
// This is a fold expression over the .* operator, one of the operators C++ allows in folds.
template<auto... Members>
auto&
FollowMembers(OwnerOf<Members...>& object) {
   return (object.*....*Members);
}

template<auto... Members>
using FieldValueType = std::remove_reference_t<decltype(FollowMembers<Members...>(std::declval<OwnerOf<Members...>&>()))>;

template<auto... Members>
void*
AccessField(void* object) {
   return std::addressof(FollowMembers<Members...>(*static_cast<OwnerOf<Members...>*>(object)));
}

template<typename T>
inline constexpr bool s_IsVector = false;

template<typename T, typename Allocator>
inline constexpr bool s_IsVector<std::vector<T, Allocator>> = true;

template<typename List>
std::size_t
GetListSize(const void* field) {
   return static_cast<const List*>(field)->size();
}

template<typename List>
void
ResizeList(void* field, const std::size_t size) {
   static_cast<List*>(field)->resize(size);
}

template<typename List>
void
EraseListElement(void* field, const std::size_t index) {
   List& list = *static_cast<List*>(field);
   list.erase(list.begin() + static_cast<std::ptrdiff_t>(index));
}

template<typename List>
void*
GetListElement(void* field, const std::size_t index) {
   return std::addressof((*static_cast<List*>(field))[index]);
}

template<typename E>
int64_t
LoadEnum(const void* field) {
   return static_cast<int64_t>(*static_cast<const E*>(field));
}

template<typename E>
void
StoreEnum(void* field, const int64_t value) {
   *static_cast<E*>(field) = static_cast<E>(value);
}

template<typename T>
inline constexpr bool s_IsRtmType = std::same_as<T, rtm::vector4f> || std::same_as<T, rtm::quatf> || std::same_as<T, std::map<std::string, rtm::vector4f>> || std::same_as<T, std::map<std::string, rtm::quatf>>;

// The FieldType for a member of type T.
//
// RTM's vector and quaternion types are not deduced, nor maps of them. With SIMD enabled,
// rtm::vector4f and rtm::quatf can be the same type (__m128), so the C++ type cannot tell a
// position from a rotation; those fields say which they are by using MakeVector3Field,
// MakeQuaternionField, MakeVector3MapField or MakeQuaternionMapField.
template<typename T>
consteval FieldType
DeduceFieldType() {
   static_assert(!s_IsRtmType<T>, "RTM vectors and quaternions can be the same C++ type: use MakeVector3Field, MakeQuaternionField, MakeVector3MapField or MakeQuaternionMapField");
   if constexpr (std::same_as<T, bool>) {
      return FieldType::Bool;
   } else if constexpr (std::same_as<T, float>) {
      return FieldType::Float;
   } else if constexpr (std::same_as<T, uint32_t>) {
      return FieldType::Uint32;
   } else if constexpr (std::same_as<T, std::string>) {
      return FieldType::String;
   } else if constexpr (std::same_as<T, std::filesystem::path>) {
      return FieldType::Path;
   } else if constexpr (std::same_as<T, std::array<float, 3>>) {
      return FieldType::Float3;
   } else if constexpr (std::same_as<T, std::optional<float>>) {
      return FieldType::OptionalFloat;
   } else if constexpr (std::is_enum_v<T>) {
      return FieldType::Enum;
   } else if constexpr (std::same_as<T, Guid>) {
      return FieldType::Guid;
   } else if constexpr (std::same_as<T, Id>) {
      return FieldType::Id;
   } else if constexpr (std::same_as<T, std::map<std::string, float>>) {
      return FieldType::FloatMap;
   } else if constexpr (std::same_as<T, std::map<std::string, Guid>>) {
      return FieldType::GuidMap;
   } else if constexpr (std::same_as<T, std::map<std::string, Id>>) {
      return FieldType::IdMap;
   } else if constexpr (s_IsVector<T>) {
      static_assert(sizeof(T) == 0, "A std::vector member is a List field: describe its elements' fields with MakeListField");
   } else {
      static_assert(sizeof(T) == 0, "This member's type has no FieldType. Add one if a component needs it.");
   }
}

// Whether T is the C++ type that fields of the given type hold.
template<typename T>
constexpr bool
IsValueTypeOf(const FieldType type) {
   switch (type) {
      case FieldType::Bool:
         return std::same_as<T, bool>;
      case FieldType::Float:
         return std::same_as<T, float>;
      case FieldType::Uint32:
         return std::same_as<T, uint32_t>;
      case FieldType::String:
         return std::same_as<T, std::string>;
      case FieldType::Path:
         return std::same_as<T, std::filesystem::path>;
      case FieldType::Float3:
         return std::same_as<T, std::array<float, 3>>;
      case FieldType::OptionalFloat:
         return std::same_as<T, std::optional<float>>;
      case FieldType::Vector3:
         return std::same_as<T, rtm::vector4f>;
      case FieldType::Quaternion:
         return std::same_as<T, rtm::quatf>;
      case FieldType::Enum:
         return std::is_enum_v<T>;
      case FieldType::Guid:
         return std::same_as<T, Guid>;
      case FieldType::Id:
         return std::same_as<T, Id>;
      case FieldType::FloatMap:
         return std::same_as<T, std::map<std::string, float>>;
      case FieldType::GuidMap:
         return std::same_as<T, std::map<std::string, Guid>>;
      case FieldType::IdMap:
         return std::same_as<T, std::map<std::string, Id>>;
      case FieldType::Vector3Map:
         return std::same_as<T, std::map<std::string, rtm::vector4f>>;
      case FieldType::QuaternionMap:
         return std::same_as<T, std::map<std::string, rtm::quatf>>;
      case FieldType::List:
         return s_IsVector<T>;
      case FieldType::JsonObject:
         return std::same_as<T, std::string>;
   }
   return false;
}

template<auto... Members>
FieldDescription
MakeFieldDescription(const std::string_view name, const FieldType type, const FieldSettings& settings) {
   using Value = FieldValueType<Members...>;
   FieldDescription field;
   field.name = name;
   field.label = settings.label.empty() ? MakeDisplayLabel(name) : std::string(settings.label);
   field.type = type;
   field.settings = settings;
   field.access = &AccessField<Members...>;
   PKZL_CORE_ASSERT(settings.hint != FieldHint::Asset || type == FieldType::Guid || type == FieldType::GuidMap, "FieldHint::Asset is for Guid and GuidMap fields");
   PKZL_CORE_ASSERT(settings.hint != FieldHint::Entity || type == FieldType::Id || type == FieldType::IdMap, "FieldHint::Entity is for Id and IdMap fields");
   if constexpr (std::is_enum_v<Value>) {
      PKZL_CORE_ASSERT(!settings.enumValues.empty(), "An Enum field needs its values' names in FieldSettings::enumValues");
      field.loadEnum = &LoadEnum<Value>;
      field.storeEnum = &StoreEnum<Value>;
   }
   return field;
}

}

// Describes the member reached through Members (one member pointer, or a chain of them for a
// member of a nested struct), with its FieldType worked out from the member's type.
template<auto... Members>
FieldDescription
MakeField(const std::string_view name, const FieldSettings& settings = {}) {
   return Detail::MakeFieldDescription<Members...>(name, Detail::DeduceFieldType<Detail::FieldValueType<Members...>>(), settings);
}

// Describes an rtm::vector4f member that holds a 3D vector (w unused).
template<auto... Members>
FieldDescription
MakeVector3Field(const std::string_view name, const FieldSettings& settings = {}) {
   static_assert(std::same_as<Detail::FieldValueType<Members...>, rtm::vector4f>, "A Vector3 field must be an rtm::vector4f");
   return Detail::MakeFieldDescription<Members...>(name, FieldType::Vector3, settings);
}

// Describes an rtm::quatf member that holds a rotation.
template<auto... Members>
FieldDescription
MakeQuaternionField(const std::string_view name, const FieldSettings& settings = {}) {
   static_assert(std::same_as<Detail::FieldValueType<Members...>, rtm::quatf>, "A Quaternion field must be an rtm::quatf");
   return Detail::MakeFieldDescription<Members...>(name, FieldType::Quaternion, settings);
}

// Describes a std::map<std::string, rtm::vector4f> member that holds 3D vectors by name.
template<auto... Members>
FieldDescription
MakeVector3MapField(const std::string_view name, const FieldSettings& settings = {}) {
   static_assert(std::same_as<Detail::FieldValueType<Members...>, std::map<std::string, rtm::vector4f>>, "A Vector3Map field must be a std::map<std::string, rtm::vector4f>");
   return Detail::MakeFieldDescription<Members...>(name, FieldType::Vector3Map, settings);
}

// Describes a std::map<std::string, rtm::quatf> member that holds rotations by name.
template<auto... Members>
FieldDescription
MakeQuaternionMapField(const std::string_view name, const FieldSettings& settings = {}) {
   static_assert(std::same_as<Detail::FieldValueType<Members...>, std::map<std::string, rtm::quatf>>, "A QuaternionMap field must be a std::map<std::string, rtm::quatf>");
   return Detail::MakeFieldDescription<Members...>(name, FieldType::QuaternionMap, settings);
}

// Describes a std::string member that holds the text of a JSON object, for data whose shape is
// decided by something other than the engine's C++ types, such as a C# script's fields (see
// Scripting/ScriptFields.h). Files hold the object itself, not a string containing it, so they
// stay readable and diff cleanly; an empty string is an empty object.
template<auto... Members>
FieldDescription
MakeJsonObjectField(const std::string_view name, const FieldSettings& settings = {}) {
   static_assert(std::same_as<Detail::FieldValueType<Members...>, std::string>, "A JsonObject field must be a std::string");
   return Detail::MakeFieldDescription<Members...>(name, FieldType::JsonObject, settings);
}

// Describes a std::vector member whose elements are a struct, with the fields of that struct:
//
//    MakeListField<&BlendSpace1DNode::Samples>("samples", {MakeField<&BlendSpace1DSample::X>("x")})
//
// Elements are described as a struct, even one of a single field, rather than the list being of
// floats or of Guids, so that one FieldType covers lists of anything, and an element can be given
// another field later without changing how the list is saved.
template<auto... Members>
FieldDescription
MakeListField(const std::string_view name, std::vector<FieldDescription> elementFields, const FieldSettings& settings = {}) {
   using List = Detail::FieldValueType<Members...>;
   static_assert(Detail::s_IsVector<List>, "A List field must be a std::vector");
   static_assert(std::is_class_v<typename List::value_type>, "A List field's elements must be a struct, whose fields are described");
   FieldDescription field = Detail::MakeFieldDescription<Members...>(name, FieldType::List, settings);
   field.elementFields = std::move(elementFields);
   field.getListSize = &Detail::GetListSize<List>;
   field.resizeList = &Detail::ResizeList<List>;
   field.eraseListElement = &Detail::EraseListElement<List>;
   field.getListElement = &Detail::GetListElement<List>;
   return field;
}


template<typename T>
T&
FieldDescription::Get(void* object) const {
   PKZL_CORE_ASSERT(Detail::IsValueTypeOf<T>(type), "Get<T>() with the wrong type for this field");
   return *static_cast<T*>(access(object));
}


template<typename T>
const T&
FieldDescription::Get(const void* object) const {
   PKZL_CORE_ASSERT(Detail::IsValueTypeOf<T>(type), "Get<T>() with the wrong type for this field");
   // access only computes an address, so it is safe to give it a const object.
   return *static_cast<const T*>(access(const_cast<void*>(object)));
}

}
