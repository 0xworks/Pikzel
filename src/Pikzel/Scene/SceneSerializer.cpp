#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Reflection.h"
#include "Pikzel/Scene/ComponentRegistry.h"

#include <nlohmann/json.hpp>

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <limits>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <stdexcept>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// nlohmann::json configured for scene files:
//  - ordered_map keeps an object's keys in the order they were added, so files list "id",
//    "parent" and "components" in that order rather than alphabetically.
//  - Numbers with a fraction are stored as float rather than double. Everything a scene holds
//    is single precision, and the writer prints the shortest text that reads back as the same
//    value of the number type. With float, 0.1f is written as 0.1; with double, it would be
//    written as 0.10000000149011612, the exact value of the nearest float.
using Json = nlohmann::basic_json<nlohmann::ordered_map, std::vector, std::string, bool, std::int64_t, std::uint64_t, float>;

constexpr std::string_view s_FormatName = "Pikzel Scene";

// Increment when a change to the format means older versions of the engine can no longer
// read files correctly. A loader accepts files of its own version and older.
//  2: MeshInstance refers to its mesh by asset id ("mesh"), rather than by a model file and
//     mesh index ("model", "meshIndex"). Version 1 MeshInstances are skipped on loading.
constexpr int64_t s_FormatVersion = 2;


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


std::string ToScenePath(const std::filesystem::path& path, const std::filesystem::path& baseDirectory) {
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


std::filesystem::path FromScenePath(const std::string_view text, const std::filesystem::path& baseDirectory) {
   const std::filesystem::path path = FromUtf8(text);
   if (path.empty() || path.is_absolute() || baseDirectory.empty()) {
      return path;
   }
   return (baseDirectory / path).lexically_normal();
}


// --- Ids ---
//
// Ids are written as hexadecimal strings rather than JSON numbers. JSON itself puts no limit
// on numbers, but many readers (JavaScript among them, and so most web tooling) hold every
// number as a double, which represents integers exactly only up to 2^53. A random 64-bit Id
// would be silently rounded to a different Id.

std::string ToText(const Id id) {
   return std::format("{}", id);
}


Id ParseId(const Json& value, const std::string_view what) {
   if (!value.is_string()) {
      throw std::runtime_error(std::format("'{}' must be a string of hexadecimal digits", what));
   }
   const std::string& text = value.get_ref<const std::string&>();
   Id id;
   const char* const end = text.data() + text.size();
   const auto [last, error] = std::from_chars(text.data(), end, id.Value, 16);
   if (error != std::errc{} || last != end || text.empty()) {
      throw std::runtime_error(std::format("'{}' is not a valid Id: \"{}\"", what, text));
   }
   if (id.Value == 0) {
      throw std::runtime_error(std::format("'{}' is zero, which is not a valid Id", what));
   }
   return id;
}


// --- Writing values ---

// RTM's getters return proxy objects that convert to float (so that the same call can also
// give a SIMD scalar), hence the casts.
Json WriteVector3(const rtm::vector4f& vector) {
   return Json::array({static_cast<float>(rtm::vector_get_x(vector)), static_cast<float>(rtm::vector_get_y(vector)), static_cast<float>(rtm::vector_get_z(vector))});
}


Json WriteQuaternion(const rtm::quatf& quaternion) {
   return Json::array({static_cast<float>(rtm::quat_get_x(quaternion)), static_cast<float>(rtm::quat_get_y(quaternion)), static_cast<float>(rtm::quat_get_z(quaternion)), static_cast<float>(rtm::quat_get_w(quaternion))});
}


// --- Reading values ---
//
// Each Read function checks the type of what it is given and throws a std::runtime_error
// naming the field, so that a mistake in a hand-edited file produces a message that says
// where it is. nlohmann's own accessors would throw too, but with messages that do not say
// which field was wrong.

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


void RequireObject(const Json& value, const std::string_view what) {
   if (!value.is_object()) {
      throw std::runtime_error(std::format("'{}' must be an object", what));
   }
}


// Unknown fields and components are skipped rather than rejected, so that a file written by
// a newer version of the engine, with things this one does not know, still loads.
void WarnUnknownField(const std::string_view owner, const std::string_view key) {
   PKZL_CORE_LOG_WARN("Scene file: skipped unknown field '{}' of {}", key, owner);
}


// --- Components ---
//
// Components are written and read through their descriptions in the registry (see
// ComponentRegistry.h), with one case per FieldType, so this file knows nothing about any
// particular component.

Json WriteField(const FieldDescription& field, const void* component, const std::filesystem::path& baseDirectory) {
   switch (field.type) {
      case FieldType::Bool:
         return field.Get<bool>(component);
      case FieldType::Float:
         return field.Get<float>(component);
      case FieldType::Uint32:
         return field.Get<uint32_t>(component);
      case FieldType::String:
         return field.Get<std::string>(component);
      case FieldType::Path:
         return ToScenePath(field.Get<std::filesystem::path>(component), baseDirectory);
      case FieldType::Float3:
         return field.Get<std::array<float, 3>>(component);
      case FieldType::OptionalFloat:
         // Only called when the value is present (see WriteComponent).
         return *field.Get<std::optional<float>>(component);
      case FieldType::Vector3:
         return WriteVector3(field.Get<rtm::vector4f>(component));
      case FieldType::Quaternion:
         return WriteQuaternion(field.Get<rtm::quatf>(component));
      case FieldType::Enum: {
         const std::string_view name = field.GetEnumName(field.GetEnum(component));
         assert(!name.empty() && "An Enum field holds a value that has no name");
         return std::string(name);
      }
      case FieldType::AssetId:
         // As 32 hexadecimal digits, for the same reason as entity Ids (see ParseId). A null
         // id, meaning no asset, is written as an empty string.
         if (const AssetId id = field.Get<AssetId>(component); !id.IsNull()) {
            return std::format("{}", id);
         }
         return "";
   }
   return nullptr;
}


// what names the field in error messages, such as "Light.intensity".
void ReadField(const FieldDescription& field, const Json& value, void* component, const std::string_view what, const std::filesystem::path& baseDirectory) {
   switch (field.type) {
      case FieldType::Bool:
         if (!value.is_boolean()) {
            throw std::runtime_error(std::format("'{}' must be true or false", what));
         }
         field.Get<bool>(component) = value.get<bool>();
         return;
      case FieldType::Float:
         field.Get<float>(component) = ReadFloat(value, what);
         return;
      case FieldType::Uint32:
         field.Get<uint32_t>(component) = ReadUint32(value, what);
         return;
      case FieldType::String:
         field.Get<std::string>(component) = ReadString(value, what);
         return;
      case FieldType::Path:
         field.Get<std::filesystem::path>(component) = FromScenePath(ReadString(value, what), baseDirectory);
         return;
      case FieldType::Float3:
         field.Get<std::array<float, 3>>(component) = ReadFloats<3>(value, what);
         return;
      case FieldType::OptionalFloat:
         field.Get<std::optional<float>>(component) = ReadFloat(value, what);
         return;
      case FieldType::Vector3:
         field.Get<rtm::vector4f>(component) = ReadVector3(value, what);
         return;
      case FieldType::Quaternion:
         field.Get<rtm::quatf>(component) = ReadQuaternion(value, what);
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
         field.SetEnum(component, *enumValue);
         return;
      }
      case FieldType::AssetId: {
         const std::string& text = ReadString(value, what);
         if (text.empty()) {
            field.Get<AssetId>(component) = {};
            return;
         }
         const std::optional<AssetId> id = ParseAssetId(text);
         if (!id) {
            throw std::runtime_error(std::format("'{}' must be an asset id of 32 hexadecimal digits, not \"{}\"", what, text));
         }
         field.Get<AssetId>(component) = *id;
         return;
      }
   }
}


Json WriteComponent(const ComponentDescription& description, const void* component, const std::filesystem::path& baseDirectory) {
   Json json = Json::object();
   for (const FieldDescription& field : description.fields) {
      if (!field.settings.isSaved) {
         continue;
      }
      // An optional value that is absent is left out of the file, and reads back as absent.
      if (field.type == FieldType::OptionalFloat && !field.Get<std::optional<float>>(component)) {
         continue;
      }
      json[field.name] = WriteField(field, component, baseDirectory);
   }
   return json;
}


// Reads the fields the description knows and warns about the rest. A field that is absent
// keeps the value already in the component: its default, for a component that was just added.
void ReadComponent(const ComponentDescription& description, const Json& json, void* component, const std::filesystem::path& baseDirectory) {
   RequireObject(json, description.name);
   for (const auto& [key, value] : json.items()) {
      const FieldDescription* field = description.FindField(key);
      if (field == nullptr || !field->settings.isSaved) {
         WarnUnknownField(description.name, key);
         continue;
      }
      ReadField(*field, value, component, std::format("{}.{}", description.name, key), baseDirectory);
   }
   // A required field is one without which the component makes no sense, such as the model
   // of a MeshInstance: its absence is almost certainly a mistake in the file.
   for (const FieldDescription& field : description.fields) {
      if (field.settings.isRequired && !json.contains(field.name)) {
         throw std::runtime_error(std::format("'{}.{}' is missing", description.name, field.name));
      }
   }
}


// --- Entities ---

Json WriteEntity(const Scene& scene, const ComponentRegistry& registry, const Entity entity, const std::filesystem::path& baseDirectory) {
   Json json = {{"id", ToText(scene.Get<Id>(entity))}};
   if (const Entity parent = scene.GetParent(entity); !parent.IsNull()) {
      json["parent"] = ToText(scene.Get<Id>(parent));
   }

   // In the registry's order. Components of types that are not registered are not saved.
   Json components = Json::object();
   for (const ComponentDescription& description : registry.GetComponents()) {
      if (const void* component = description.tryGetConst(scene, entity)) {
         components[description.name] = WriteComponent(description, component, baseDirectory);
      }
   }
   json["components"] = std::move(components);
   return json;
}


// skippedMeshes counts the version 1 MeshInstances skipped (see s_FormatVersion), which
// are reported once for the whole file rather than once each.
void ReadComponents(Scene& scene, const ComponentRegistry& registry, const Entity entity, const Json& components, const std::filesystem::path& baseDirectory, const int64_t version, uint32_t& skippedMeshes) {
   RequireObject(components, "components");
   for (const auto& [name, value] : components.items()) {
      if (version < 2 && name == "MeshInstance") {
         ++skippedMeshes;
         continue;
      }
      const ComponentDescription* description = registry.Find(name);
      if (description == nullptr) {
         PKZL_CORE_LOG_WARN("Scene file: skipped unknown component '{}'", name);
         continue;
      }
      // Every entity already has its core components, which are read into. Others are added,
      // with their default values, and then read into.
      void* component = description->isCore ? description->tryGet(scene, entity) : description->add(scene, entity);
      ReadComponent(*description, value, component, baseDirectory);
   }
}


// Runs read for each entity of the file, adding the entity's position and Id to any error,
// so that a message says which entity in a long file is wrong.
template<typename Func>
void ForEachEntity(const Json& entities, Func&& read) {
   for (std::size_t i = 0; i < entities.size(); ++i) {
      const Json& entity = entities[i];
      try {
         if (!entity.is_object()) {
            throw std::runtime_error("an entity must be an object");
         }
         read(i, entity);
      } catch (const std::exception& e) {
         std::string label = std::format("entity {}", i);
         if (entity.is_object()) {
            if (const auto id = entity.find("id"); id != entity.end() && id->is_string()) {
               label += std::format(" (id {})", id->get_ref<const std::string&>());
            }
         }
         throw std::runtime_error(std::format("{}: {}", label, e.what()));
      }
   }
}

}


std::string SerializeScene(const Scene& scene, const ComponentRegistry& registry, const std::filesystem::path& baseDirectory) {
   // Roots are sorted by Id because the scene's storage order depends on the order entities
   // were created and destroyed, and loading recreates them in a different order. Sorting
   // makes the file depend only on the scene's contents, so saving an unchanged scene gives
   // an identical file, and version control shows only real changes.
   std::vector<Entity> roots;
   scene.Each<const Hierarchy>([&roots](const Entity entity, const Hierarchy& hierarchy) {
      if (hierarchy.Parent.IsNull()) {
         roots.push_back(entity);
      }
   });
   std::ranges::sort(roots, {}, [&scene](const Entity entity) {
      return scene.Get<Id>(entity).Value;
   });

   // Depth first, so that every parent is written before its children and the children in
   // sibling order. As in InstantiateModel, entities are pushed in reverse so that they come
   // off the stack in order, and an explicit stack keeps deep hierarchies off the call stack.
   Json entities = Json::array();
   std::vector<Entity> stack(roots.rbegin(), roots.rend());
   std::vector<Entity> children;
   while (!stack.empty()) {
      const Entity entity = stack.back();
      stack.pop_back();
      entities.push_back(WriteEntity(scene, registry, entity, baseDirectory));

      children.clear();
      scene.ForEachChild(entity, [&children](const Entity child) {
         children.push_back(child);
      });
      stack.insert(stack.end(), children.rbegin(), children.rend());
   }

   const Json document = {
      {"format", s_FormatName},
      {"version", s_FormatVersion},
      {"entities", std::move(entities)},
   };
   // Three spaces, as in the engine's source. The file ends with a newline, as text files
   // conventionally do.
   return document.dump(3) + "\n";
}


Scene DeserializeScene(const std::string_view text, const ComponentRegistry& registry, const std::filesystem::path& baseDirectory) {
   Json document;
   try {
      document = Json::parse(text);
   } catch (const Json::parse_error& e) {
      // nlohmann's message includes the line and column of the error.
      throw std::runtime_error(std::format("not valid JSON: {}", e.what()));
   }

   const auto format = document.is_object() ? document.find("format") : document.end();
   if (format == document.end() || !format->is_string() || format->get_ref<const std::string&>() != s_FormatName) {
      throw std::runtime_error(std::format("not a scene file (expected \"format\": \"{}\")", s_FormatName));
   }
   const auto version = document.find("version");
   if (version == document.end() || !version->is_number_integer() || version->get<int64_t>() < 1) {
      throw std::runtime_error("'version' must be a whole number of at least 1");
   }
   if (version->get<int64_t>() > s_FormatVersion) {
      throw std::runtime_error(std::format("the file is version {}, but this version of the engine reads scene files up to version {}", version->get<int64_t>(), s_FormatVersion));
   }
   const auto entitiesJson = document.find("entities");
   if (entitiesJson == document.end() || !entitiesJson->is_array()) {
      throw std::runtime_error("'entities' must be an array");
   }

   // Loading takes three passes over the entities, because a parent may come later in the
   // file than its child (the engine never writes files that way, but a hand-edited or
   // merged file might), and components will later refer to other entities by Id too.
   //  1. Create every entity, with its saved Id, as a root.
   //  2. Set parents, translating the parent Ids into handles.
   //  3. Read the components.
   // Each entity is appended to its parent's children as its parent is set, so taking the
   // entities in file order in the second pass recreates the saved sibling order.
   //
   // The scene is built locally and returned only if everything succeeds. If the file is
   // invalid, the exception leaves nothing half-loaded behind.
   Scene scene;
   std::vector<Entity> entities;
   entities.reserve(entitiesJson->size());

   ForEachEntity(*entitiesJson, [&](std::size_t, const Json& json) {
      const auto id = json.find("id");
      if (id == json.end()) {
         throw std::runtime_error("'id' is missing");
      }
      const Id entityId = ParseId(*id, "id");
      if (!scene.FindEntity(entityId).IsNull()) {
         throw std::runtime_error(std::format("the Id {} is used by more than one entity", entityId));
      }
      entities.push_back(scene.CreateEntityWithId(entityId));
   });

   ForEachEntity(*entitiesJson, [&](const std::size_t index, const Json& json) {
      const auto parentId = json.find("parent");
      if (parentId == json.end()) {
         return;
      }
      const Entity entity = entities[index];
      const Entity parent = scene.FindEntity(ParseId(*parentId, "parent"));
      if (parent.IsNull()) {
         throw std::runtime_error(std::format("the parent {} is not in the file", parentId->get_ref<const std::string&>()));
      }
      // Scene::SetParent asserts against cycles, since in code they are programmer errors. In
      // a file they are data errors, so they are checked here and reported.
      if (parent == entity || scene.IsAncestorOf(entity, parent)) {
         throw std::runtime_error("the parent links form a cycle");
      }
      scene.SetParent(entity, parent);
   });

   uint32_t skippedMeshes = 0;
   ForEachEntity(*entitiesJson, [&](const std::size_t index, const Json& json) {
      for (const auto& [key, value] : json.items()) {
         if (key == "components") {
            ReadComponents(scene, registry, entities[index], value, baseDirectory, version->get<int64_t>(), skippedMeshes);
         } else if (key != "id" && key != "parent") {
            PKZL_CORE_LOG_WARN("Scene file: skipped unknown entity field '{}'", key);
         }
      }
   });

   // Version 1 referred to meshes by model file and index. Turning those into asset ids
   // would need the project's asset database, which a runtime loading a scene does not
   // have, so they are dropped: reimport the models into the scene.
   if (skippedMeshes > 0) {
      PKZL_CORE_LOG_WARN("Scene file: skipped {} MeshInstance components saved by an older version of the engine, which referred to model files rather than assets. Add the models to the scene again from the project's assets.", skippedMeshes);
   }

   scene.UpdateWorldTransforms();
   return scene;
}


void SaveScene(const Scene& scene, const ComponentRegistry& registry, const std::filesystem::path& path) {
   const std::string text = SerializeScene(scene, registry, path.parent_path());
   Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}


Scene LoadScene(const std::filesystem::path& path, const ComponentRegistry& registry) {
   const std::vector<std::byte> contents = Filesystem::ReadBinaryFile(path);
   const std::string_view text(reinterpret_cast<const char*>(contents.data()), contents.size());
   try {
      return DeserializeScene(text, registry, path.parent_path());
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load scene '{}': {}", path.string(), e.what()));
   }
}

}
