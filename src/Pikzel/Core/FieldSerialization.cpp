#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Asset/AssetId.h"
#include "Pikzel/Core/Reflection.h"

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <optional>
#include <stdexcept>

namespace Pikzel {

namespace {

// --- Paths ---
//
// JSON text is UTF-8. std::filesystem::path::string() converts to the system's narrow
// encoding, which on Windows is often not UTF-8 and would mangle non-ASCII names, so paths
// go through the char8_t forms instead.

std::string ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.generic_u8string();
   return {text.begin(), text.end()};
}


std::filesystem::path FromUtf8(const std::string_view text) {
   return std::filesystem::path(std::u8string(text.begin(), text.end()));
}


std::string ToSavedPath(const std::filesystem::path& path, const std::filesystem::path& baseDirectory) {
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


std::filesystem::path FromSavedPath(const std::string_view text, const std::filesystem::path& baseDirectory) {
   const std::filesystem::path path = FromUtf8(text);
   if (path.empty() || path.is_absolute() || baseDirectory.empty()) {
      return path;
   }
   return (baseDirectory / path).lexically_normal();
}


// --- Vectors and quaternions ---

// RTM's getters return proxy objects that convert to float (so that the same call can also
// give a SIMD scalar), hence the casts.
Json WriteVector3(const rtm::vector4f& vector) {
   return Json::array({static_cast<float>(rtm::vector_get_x(vector)), static_cast<float>(rtm::vector_get_y(vector)), static_cast<float>(rtm::vector_get_z(vector))});
}


Json WriteQuaternion(const rtm::quatf& quaternion) {
   return Json::array({static_cast<float>(rtm::quat_get_x(quaternion)), static_cast<float>(rtm::quat_get_y(quaternion)), static_cast<float>(rtm::quat_get_z(quaternion)), static_cast<float>(rtm::quat_get_w(quaternion))});
}


template<std::size_t N>
std::array<float, N> ReadFloats(const Json& value, const std::string_view what) {
   if (!value.is_array() || value.size() != N) {
      throw std::runtime_error(std::format("'{}' must be an array of {} numbers", what, N));
   }
   std::array<float, N> numbers = {};
   for (std::size_t i = 0; i < N; ++i) {
      numbers[i] = ReadFloat(value[i], what);
   }
   return numbers;
}


rtm::vector4f ReadVector3(const Json& value, const std::string_view what) {
   const auto [x, y, z] = ReadFloats<3>(value, what);
   return rtm::vector_set(x, y, z, 0.0f);
}


rtm::quatf ReadQuaternion(const Json& value, const std::string_view what) {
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


float ReadFloat(const Json& value, const std::string_view what) {
   if (!value.is_number()) {
      throw std::runtime_error(std::format("'{}' must be a number", what));
   }
   const float number = value.get<float>();
   if (!std::isfinite(number)) {
      throw std::runtime_error(std::format("'{}' is out of range", what));
   }
   return number;
}


uint32_t ReadUint32(const Json& value, const std::string_view what) {
   if (!value.is_number_unsigned() || value.get<uint64_t>() > std::numeric_limits<uint32_t>::max()) {
      throw std::runtime_error(std::format("'{}' must be a whole number from 0 to {}", what, std::numeric_limits<uint32_t>::max()));
   }
   return static_cast<uint32_t>(value.get<uint64_t>());
}


const std::string& ReadString(const Json& value, const std::string_view what) {
   if (!value.is_string()) {
      throw std::runtime_error(std::format("'{}' must be a string", what));
   }
   return value.get_ref<const std::string&>();
}


void RequireObject(const Json& value, const std::string_view what) {
   if (!value.is_object()) {
      throw std::runtime_error(std::format("'{}' must be an object", what));
   }
}


Json WriteField(const FieldDescription& field, const void* object, const std::filesystem::path& baseDirectory) {
   switch (field.type) {
      case FieldType::Bool:
         return field.Get<bool>(object);
      case FieldType::Float:
         return field.Get<float>(object);
      case FieldType::Uint32:
         return field.Get<uint32_t>(object);
      case FieldType::String:
         return field.Get<std::string>(object);
      case FieldType::Path:
         return ToSavedPath(field.Get<std::filesystem::path>(object), baseDirectory);
      case FieldType::Float3:
         return field.Get<std::array<float, 3>>(object);
      case FieldType::OptionalFloat: {
         const std::optional<float>& value = field.Get<std::optional<float>>(object);
         assert(value && "WriteField with an absent OptionalFloat: leave it out of the file instead");
         return *value;
      }
      case FieldType::Vector3:
         return WriteVector3(field.Get<rtm::vector4f>(object));
      case FieldType::Quaternion:
         return WriteQuaternion(field.Get<rtm::quatf>(object));
      case FieldType::Enum: {
         // By name rather than by number, so that an enum's values can be reordered, or new
         // ones added anywhere, without changing what existing files mean.
         const std::string_view name = field.GetEnumName(field.GetEnum(object));
         assert(!name.empty() && "An Enum field holds a value that has no name");
         return std::string(name);
      }
      case FieldType::AssetId:
         // As 32 hexadecimal digits rather than a JSON number. JSON itself puts no limit on
         // numbers, but many readers (JavaScript among them, and so most web tooling) hold
         // every number as a double, which represents integers exactly only up to 2^53. A null
         // id, meaning no asset, is written as an empty string.
         if (const AssetId id = field.Get<AssetId>(object); !id.IsNull()) {
            return std::format("{}", id);
         }
         return "";
   }
   return nullptr;
}


void ReadField(const FieldDescription& field, const Json& value, void* object, const std::string_view what, const std::filesystem::path& baseDirectory) {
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
      case FieldType::AssetId: {
         const std::string& text = ReadString(value, what);
         if (text.empty()) {
            field.Get<AssetId>(object) = {};
            return;
         }
         const std::optional<AssetId> id = ParseAssetId(text);
         if (!id) {
            throw std::runtime_error(std::format("'{}' must be an asset id of 32 hexadecimal digits, not \"{}\"", what, text));
         }
         field.Get<AssetId>(object) = *id;
         return;
      }
   }
}

}
