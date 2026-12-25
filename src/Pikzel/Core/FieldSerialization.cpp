#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Id.h"
#include "Pikzel/Core/JsonNumbers.h"
#include "Pikzel/Core/Reflection.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>

namespace Pikzel {

namespace {

// --- Paths ---
//
// JSON text is UTF-8. std::filesystem::path::string() converts to the system's narrow
// encoding, which on Windows is often not UTF-8 and would mangle non-ASCII names, so paths
// go through the char8_t forms instead.

std::string
ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}


std::filesystem::path
FromUtf8(const std::string_view text) {
   return std::filesystem::path(std::u8string(text.begin(), text.end()));
}


std::string
ToSavedPath(const std::filesystem::path& path, const std::filesystem::path& baseDirectory) {
   if (path.empty() || baseDirectory.empty()) {
      return ToUtf8(path);
   }
   // Lexical rather than std::filesystem::relative, which resolves symbolic links and so
   // needs the files to exist. lexically_relative returns an empty path when there is no
   // relative path, such as between drives on Windows.
   const std::filesystem::path absolutePath = std::filesystem::absolute(path).lexically_normal();
   const std::filesystem::path relativePath = absolutePath.lexically_relative(std::filesystem::absolute(baseDirectory).lexically_normal());
   return ToUtf8(relativePath.empty() ? absolutePath : relativePath);
}


std::filesystem::path
FromSavedPath(const std::string_view text, const std::filesystem::path& baseDirectory) {
   const std::filesystem::path path = FromUtf8(text);
   if (path.empty() || path.is_absolute() || baseDirectory.empty()) {
      return path;
   }
   return (baseDirectory / path).lexically_normal();
}


// --- Vectors and quaternions ---

// RTM's getters return proxy objects that convert to float (so that the same call can also
// give a SIMD scalar), hence the casts.
Json
WriteVector3(const rtm::vector4f& vector, bool* isReplaced) {
   return Json::array({WriteFloat(static_cast<float>(rtm::vector_get_x(vector)), isReplaced), WriteFloat(static_cast<float>(rtm::vector_get_y(vector)), isReplaced), WriteFloat(static_cast<float>(rtm::vector_get_z(vector)), isReplaced)});
}


// Whether the quaternion has a direction to normalise to: not for one that is zero, or whose length
// is not finite.
bool
IsRotation(const rtm::quatf& quaternion) {
   const float lengthSquared = rtm::quat_length_squared(quaternion);
   return std::isfinite(lengthSquared) && lengthSquared >= 1e-12f;
}


Json
WriteQuaternion(const rtm::quatf& quaternion, bool* isReplaced) {
   if (!IsRotation(quaternion)) {
      if (isReplaced != nullptr) {
         *isReplaced = true;
      }
      return WriteQuaternion(rtm::quat_identity(), nullptr);
   }
   return Json::array({static_cast<float>(rtm::quat_get_x(quaternion)), static_cast<float>(rtm::quat_get_y(quaternion)), static_cast<float>(rtm::quat_get_z(quaternion)), static_cast<float>(rtm::quat_get_w(quaternion))});
}


template<std::size_t N>
std::array<float, N>
ReadFloats(const Json& value, const std::string_view what) {
   if (!value.is_array() || value.size() != N) {
      throw std::runtime_error(std::format("'{}' must be an array of {} numbers", what, N));
   }
   std::array<float, N> numbers = {};
   for (std::size_t i = 0; i < N; ++i) {
      numbers[i] = ReadFloat(value[i], what);
   }
   return numbers;
}


rtm::vector4f
ReadVector3(const Json& value, const std::string_view what) {
   const auto [x, y, z] = ReadFloats<3>(value, what);
   return rtm::vector_set(x, y, z, 0.0f);
}


rtm::quatf
ReadQuaternion(const Json& value, const std::string_view what) {
   const auto [x, y, z, w] = ReadFloats<4>(value, what);
   const rtm::quatf quaternion = rtm::quat_set(x, y, z, w);
   // Only unit quaternions are rotations, and values typed by hand may not be one, so they
   // are normalised; a zero quaternion has no direction to normalise to. Values that are
   // already unit length, as everything the engine writes is, are kept exactly as they are:
   // normalising them again could change the last bit, and the next save would then differ
   // from the file it was loaded from.
   if (rtm::quat_length_squared(quaternion) < 1e-12f) {
      throw std::runtime_error(std::format("'{}' must not be zero", what));
   }
   return rtm::quat_is_normalized(quaternion) ? quaternion : rtm::quat_normalize(quaternion);
}

}


float
ReadFloat(const Json& value, const std::string_view what) {
   if (!value.is_number()) {
      throw std::runtime_error(std::format("'{}' must be a number", what));
   }
   const float number = value.get<float>();
   if (!std::isfinite(number)) {
      throw std::runtime_error(std::format("'{}' is out of range", what));
   }
   return number;
}


uint32_t
ReadUint32(const Json& value, const std::string_view what) {
   if (!value.is_number_unsigned() || value.get<uint64_t>() > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("'{}' must be a whole number from 0 to {}", what, std::numeric_limits<uint32_t>::max()));
   }
   return static_cast<uint32_t>(value.get<uint64_t>());
}


const std::string&
ReadString(const Json& value, const std::string_view what) {
   if (!value.is_string()) {
      throw std::runtime_error(std::format("'{}' must be a string", what));
   }
   return value.get_ref<const std::string&>();
}


// A Guid written as 32 hexadecimal digits, or as an empty string for none.
Guid
ReadGuid(const Json& value, const std::string_view what) {
   const std::string& text = ReadString(value, what);
   if (text.empty()) {
      return {};
   }
   const std::optional<Guid> guid = ParseGuid(text);
   if (!guid) {
      throw std::runtime_error(std::format("'{}' must be an id of 32 hexadecimal digits, not \"{}\"", what, text));
   }
   return *guid;
}


// An Id written as hexadecimal digits, or as an empty string for none.
Id
ReadId(const Json& value, const std::string_view what) {
   const std::string& text = ReadString(value, what);
   Id id;
   const char* const end = text.data() + text.size();
   if (const auto [last, error] = std::from_chars(text.data(), end, id.Value, 16); !text.empty() && (error != std::errc{} || last != end)) {
      throw std::runtime_error(std::format("'{}' must be an id of hexadecimal digits, or empty for none, not \"{}\"", what, text));
   }
   return id;
}


void
RequireObject(const Json& value, const std::string_view what) {
   if (!value.is_object()) {
      throw std::runtime_error(std::format("'{}' must be an object", what));
   }
}


Json
WriteFloat(const float value, bool* isReplaced) {
   return ToFinite(value, isReplaced);
}


Json
WriteField(const FieldDescription& field, const void* object, const std::filesystem::path& baseDirectory, bool* isReplaced) {
   switch (field.type) {
      case FieldType::Bool:
         return field.Get<bool>(object);
      case FieldType::Float:
         return WriteFloat(field.Get<float>(object), isReplaced);
      case FieldType::Uint32:
         return field.Get<uint32_t>(object);
      case FieldType::String:
         return field.Get<std::string>(object);
      case FieldType::Path:
         return ToSavedPath(field.Get<std::filesystem::path>(object), baseDirectory);
      case FieldType::Float3: {
         const auto& [x, y, z] = field.Get<std::array<float, 3>>(object);
         return Json::array({WriteFloat(x, isReplaced), WriteFloat(y, isReplaced), WriteFloat(z, isReplaced)});
      }
      case FieldType::OptionalFloat: {
         const std::optional<float>& value = field.Get<std::optional<float>>(object);
         PKZL_CORE_ASSERT(value, "WriteField with an absent OptionalFloat: leave it out of the file instead");
         return WriteFloat(*value, isReplaced);
      }
      case FieldType::Vector3:
         return WriteVector3(field.Get<rtm::vector4f>(object), isReplaced);
      case FieldType::Quaternion:
         return WriteQuaternion(field.Get<rtm::quatf>(object), isReplaced);
      case FieldType::Enum: {
         // By name rather than by number, so that an enum's values can be reordered, or new
         // ones added anywhere, without changing what existing files mean.
         const std::string_view name = field.GetEnumName(field.GetEnum(object));
         PKZL_CORE_ASSERT(!name.empty(), "An Enum field holds a value that has no name");
         return std::string(name);
      }
      case FieldType::Guid:
         // As 32 hexadecimal digits rather than a JSON number. JSON itself puts no limit on
         // numbers, but many readers (JavaScript among them, and so most web tooling) hold
         // every number as a double, which represents integers exactly only up to 2^53. A null
         // Guid, meaning none, is written as an empty string.
         if (const Guid guid = field.Get<Guid>(object); !guid.IsNull()) {
            return std::format("{}", guid);
         }
         return "";
      case FieldType::Id:
         // As 16 hexadecimal digits, as a scene file writes each entity's own Id, and for the
         // same reason as Guids. A zero Id, meaning none, is written as an empty string. The Id
         // is saved as it is: whether whatever it names exists is for whoever follows the
         // reference to decide, since it may be in a part of the file not loaded yet.
         if (const Id id = field.Get<Id>(object); id.Value != 0) {
            return std::format("{}", id);
         }
         return "";
      case FieldType::FloatMap: {
         // As a JSON object, name to number. std::map keeps the names sorted, so the same
         // values are always written in the same order, and files diff cleanly.
         Json json = Json::object();
         for (const auto& [name, number] : field.Get<std::map<std::string, float>>(object)) {
            json[name] = WriteFloat(number, isReplaced);
         }
         return json;
      }
      case FieldType::GuidMap: {
         // As a JSON object, name to id, each id written as a Guid field's is.
         Json json = Json::object();
         for (const auto& [name, guid] : field.Get<std::map<std::string, Guid>>(object)) {
            json[name] = guid.IsNull() ? std::string() : std::format("{}", guid);
         }
         return json;
      }
      case FieldType::IdMap: {
         // As a JSON object, name to id, each id written as an Id field's is.
         Json json = Json::object();
         for (const auto& [name, id] : field.Get<std::map<std::string, Id>>(object)) {
            json[name] = id.Value == 0 ? std::string() : std::format("{}", id);
         }
         return json;
      }
      case FieldType::Vector3Map: {
         // As a JSON object, name to vector, each written as a Vector3 field's is.
         Json json = Json::object();
         for (const auto& [name, vector] : field.Get<std::map<std::string, rtm::vector4f>>(object)) {
            json[name] = WriteVector3(vector, isReplaced);
         }
         return json;
      }
      case FieldType::QuaternionMap: {
         Json json = Json::object();
         for (const auto& [name, rotation] : field.Get<std::map<std::string, rtm::quatf>>(object)) {
            json[name] = WriteQuaternion(rotation, isReplaced);
         }
         return json;
      }
      case FieldType::List: {
         // As a JSON array, one object per element, holding the element's saved fields by name,
         // as a struct's fields are saved anywhere else. An absent value is left out.
         Json json = Json::array();
         for (std::size_t i = 0; i < field.GetListSize(object); ++i) {
            const void* element = field.GetListElement(object, i);
            Json elementJson = Json::object();
            for (const FieldDescription& elementField : field.elementFields) {
               if (!elementField.settings.isSaved || IsFieldValueAbsent(elementField, element)) {
                  continue;
               }
               elementJson[elementField.name] = WriteField(elementField, element, baseDirectory, isReplaced);
            }
            json.push_back(std::move(elementJson));
         }
         return json;
      }
      case FieldType::JsonObject: {
         // The object itself, parsed from the text, so that the file holds JSON rather than a
         // string of escaped JSON. Text that is not an object is a bug in whatever wrote it, and
         // fails the save rather than losing the data.
         const std::string& text = field.Get<std::string>(object);
         if (text.empty()) {
            return Json::object();
         }
         Json json = Json::parse(text, nullptr, false);
         if (json.is_discarded()) {
            // Json holds floats, and refuses the whole text over one number too large for a float, as
            // a script's double can be. Read with doubles, such numbers can be replaced.
            nlohmann::ordered_json document = nlohmann::ordered_json::parse(text, nullptr, false);
            if (!ReplaceNonFinite(document).empty()) {
               json = Json(document);
               if (isReplaced != nullptr) {
                  *isReplaced = true;
               }
            }
         }
         if (!json.is_object()) {
            throw std::runtime_error(std::format("'{}' holds text that is not a JSON object: {}", field.name, text));
         }
         return json;
      }
   }
   return nullptr;
}


void
ReadField(const FieldDescription& field, const Json& value, void* object, const std::string_view what, const std::filesystem::path& baseDirectory) {
   switch (field.type) {
      case FieldType::Bool:
         if (!value.is_boolean()) {
            throw std::runtime_error(std::format("'{}' must be true or false", what));
         }
         field.Get<bool>(object) = value.get<bool>();
         return;
      case FieldType::Float:
         field.Get<float>(object) = ReadFloat(value, what);
         return;
      case FieldType::Uint32:
         field.Get<uint32_t>(object) = ReadUint32(value, what);
         return;
      case FieldType::String:
         field.Get<std::string>(object) = ReadString(value, what);
         return;
      case FieldType::Path:
         field.Get<std::filesystem::path>(object) = FromSavedPath(ReadString(value, what), baseDirectory);
         return;
      case FieldType::Float3:
         field.Get<std::array<float, 3>>(object) = ReadFloats<3>(value, what);
         return;
      case FieldType::OptionalFloat:
         field.Get<std::optional<float>>(object) = ReadFloat(value, what);
         return;
      case FieldType::Vector3:
         field.Get<rtm::vector4f>(object) = ReadVector3(value, what);
         return;
      case FieldType::Quaternion:
         field.Get<rtm::quatf>(object) = ReadQuaternion(value, what);
         return;
      case FieldType::Enum: {
         const std::string& text = ReadString(value, what);
         const std::optional<int64_t> enumValue = field.FindEnumValue(text);
         if (!enumValue) {
            std::string names;
            for (const EnumValue& enumName : field.settings.enumValues) {
               names += std::format("{}{}", names.empty() ? "" : ", ", enumName.name);
            }
            throw std::runtime_error(std::format("'{}' must be one of {}, not \"{}\"", what, names, text));
         }
         field.SetEnum(object, *enumValue);
         return;
      }
      case FieldType::Guid:
         field.Get<Guid>(object) = ReadGuid(value, what);
         return;
      case FieldType::Id:
         field.Get<Id>(object) = ReadId(value, what);
         return;
      case FieldType::FloatMap: {
         if (!value.is_object()) {
            throw std::runtime_error(std::format("'{}' must be an object of names and numbers", what));
         }
         std::map<std::string, float> numbers;
         for (const auto& [name, number] : value.items()) {
            numbers[name] = ReadFloat(number, std::format("{}.{}", what, name));
         }
         field.Get<std::map<std::string, float>>(object) = std::move(numbers);
         return;
      }
      case FieldType::GuidMap: {
         if (!value.is_object()) {
            throw std::runtime_error(std::format("'{}' must be an object of names and ids", what));
         }
         std::map<std::string, Guid> ids;
         for (const auto& [name, id] : value.items()) {
            ids[name] = ReadGuid(id, std::format("{}.{}", what, name));
         }
         field.Get<std::map<std::string, Guid>>(object) = std::move(ids);
         return;
      }
      case FieldType::IdMap: {
         if (!value.is_object()) {
            throw std::runtime_error(std::format("'{}' must be an object of names and ids", what));
         }
         std::map<std::string, Id> ids;
         for (const auto& [name, id] : value.items()) {
            ids[name] = ReadId(id, std::format("{}.{}", what, name));
         }
         field.Get<std::map<std::string, Id>>(object) = std::move(ids);
         return;
      }
      case FieldType::Vector3Map: {
         if (!value.is_object()) {
            throw std::runtime_error(std::format("'{}' must be an object of names and vectors", what));
         }
         std::map<std::string, rtm::vector4f> vectors;
         for (const auto& [name, vector] : value.items()) {
            vectors[name] = ReadVector3(vector, std::format("{}.{}", what, name));
         }
         field.Get<std::map<std::string, rtm::vector4f>>(object) = std::move(vectors);
         return;
      }
      case FieldType::QuaternionMap: {
         if (!value.is_object()) {
            throw std::runtime_error(std::format("'{}' must be an object of names and rotations", what));
         }
         std::map<std::string, rtm::quatf> rotations;
         for (const auto& [name, rotation] : value.items()) {
            rotations[name] = ReadQuaternion(rotation, std::format("{}.{}", what, name));
         }
         field.Get<std::map<std::string, rtm::quatf>>(object) = std::move(rotations);
         return;
      }
      case FieldType::List: {
         // Each element starts default-constructed, so a field absent from it keeps its default,
         // as an absent field of a struct does. Keys the element's fields do not know are
         // ignored: a list has no owner to report them on, and a field removed from the
         // element's struct should not stop older files loading.
         if (!value.is_array()) {
            throw std::runtime_error(std::format("'{}' must be an array", what));
         }
         field.ResizeList(object, 0);
         field.ResizeList(object, value.size());
         for (std::size_t i = 0; i < value.size(); ++i) {
            const std::string elementWhat = std::format("{}[{}]", what, i);
            RequireObject(value[i], elementWhat);
            void* element = field.GetListElement(object, i);
            for (const FieldDescription& elementField : field.elementFields) {
               const auto elementValue = value[i].find(elementField.name);
               if (elementValue == value[i].end() || !elementField.settings.isSaved) {
                  if (elementField.settings.isRequired) {
                     throw std::runtime_error(std::format("'{}' has no '{}'", elementWhat, elementField.name));
                  }
                  continue;
               }
               ReadField(elementField, *elementValue, element, std::format("{}.{}", elementWhat, elementField.name), baseDirectory);
            }
         }
         return;
      }
      case FieldType::JsonObject:
         // Whatever the object holds is kept, as text: its meaning is for the field's owner.
         RequireObject(value, what);
         field.Get<std::string>(object) = value.empty() ? std::string() : value.dump();
         return;
   }
}


bool
IsFieldValueAbsent(const FieldDescription& field, const void* object) {
   switch (field.type) {
      case FieldType::OptionalFloat:
         return !field.Get<std::optional<float>>(object).has_value();
      case FieldType::JsonObject: {
         const std::string& text = field.Get<std::string>(object);
         return text.empty() || text == "{}";
      }
      default:
         return false;
   }
}

}
