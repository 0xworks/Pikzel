#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"

#include <nlohmann/json.hpp>

#include <rtm/quatf.h>
#include <rtm/scalarf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <limits>
#include <ranges>
#include <span>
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
constexpr int64_t s_FormatVersion = 1;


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
// One pair of functions per component type. Once components have metadata (reflection),
// these will be generated from it instead, and subsystems will be able to save their own
// components without this file knowing about them.

constexpr std::string_view ToText(const LightType type) {
   switch (type) {
      case LightType::Directional:
         return "Directional";
      case LightType::Point:
         return "Point";
      case LightType::Spot:
         return "Spot";
   }
   return "Point";
}


LightType ParseLightType(const Json& value) {
   const std::string& text = ReadString(value, "Light.type");
   for (const LightType type : {LightType::Directional, LightType::Point, LightType::Spot}) {
      if (text == ToText(type)) {
         return type;
      }
   }
   throw std::runtime_error(std::format("'Light.type' must be Directional, Point or Spot, not \"{}\"", text));
}


// Each Read function takes the fields it knows and warns about the rest. A field that is
// absent keeps the component's default.

Json WriteName(const Name& name) {
   return Json{{"value", name.Value}};
}


Name ReadName(const Json& json) {
   RequireObject(json, "Name");
   Name name;
   for (const auto& [key, value] : json.items()) {
      if (key == "value") {
         name.Value = ReadString(value, "Name.value");
      } else {
         WarnUnknownField("Name", key);
      }
   }
   return name;
}


Json WriteTransform(const Transform& transform) {
   return Json{
      {"translation", WriteVector3(transform.Translation)},
      {"rotation", WriteQuaternion(transform.Rotation)},
      {"scale", WriteVector3(transform.Scale)},
   };
}


void ReadTransform(const Json& json, Transform& transform) {
   RequireObject(json, "Transform");
   for (const auto& [key, value] : json.items()) {
      if (key == "translation") {
         transform.Translation = ReadVector3(value, "Transform.translation");
      } else if (key == "rotation") {
         transform.Rotation = ReadQuaternion(value, "Transform.rotation");
      } else if (key == "scale") {
         transform.Scale = ReadVector3(value, "Transform.scale");
      } else {
         WarnUnknownField("Transform", key);
      }
   }
}


Json WriteLight(const Light& light) {
   Json json = {
      {"type", ToText(light.Type)},
      {"color", light.Color},
      {"intensity", light.Intensity},
   };
   // Absent means no range: the light reaches indefinitely, falling off with distance.
   if (light.Range) {
      json["range"] = *light.Range;
   }
   // Written for every type of light, although only spot lights use them, so that changing
   // a light's type and back does not lose them.
   json["innerConeAngle"] = light.InnerConeAngle;
   json["outerConeAngle"] = light.OuterConeAngle;
   return json;
}


Light ReadLight(const Json& json) {
   RequireObject(json, "Light");
   Light light;
   for (const auto& [key, value] : json.items()) {
      if (key == "type") {
         light.Type = ParseLightType(value);
      } else if (key == "color") {
         light.Color = ReadFloats<3>(value, "Light.color");
      } else if (key == "intensity") {
         light.Intensity = ReadFloat(value, "Light.intensity");
      } else if (key == "range") {
         light.Range = ReadFloat(value, "Light.range");
      } else if (key == "innerConeAngle") {
         light.InnerConeAngle = ReadFloat(value, "Light.innerConeAngle");
      } else if (key == "outerConeAngle") {
         light.OuterConeAngle = ReadFloat(value, "Light.outerConeAngle");
      } else {
         WarnUnknownField("Light", key);
      }
   }
   return light;
}


Json WriteMeshInstance(const MeshInstance& instance, const std::filesystem::path& baseDirectory) {
   return Json{
      {"model", ToScenePath(instance.Source.Model, baseDirectory)},
      {"meshIndex", instance.Source.Index},
   };
}


MeshInstance ReadMeshInstance(const Json& json, const std::filesystem::path& baseDirectory) {
   RequireObject(json, "MeshInstance");
   MeshInstance instance;
   bool hasModel = false;
   for (const auto& [key, value] : json.items()) {
      if (key == "model") {
         instance.Source.Model = FromScenePath(ReadString(value, "MeshInstance.model"), baseDirectory);
         hasModel = true;
      } else if (key == "meshIndex") {
         instance.Source.Index = ReadUint32(value, "MeshInstance.meshIndex");
      } else {
         WarnUnknownField("MeshInstance", key);
      }
   }
   // A mesh instance without a model refers to nothing, and is almost certainly a mistake.
   if (!hasModel) {
      throw std::runtime_error("'MeshInstance.model' is missing");
   }
   return instance;
}


// --- Entities ---

Json WriteEntity(const Scene& scene, const Entity entity, const std::filesystem::path& baseDirectory) {
   Json json = {{"id", ToText(scene.Get<Id>(entity))}};
   if (const Entity parent = scene.GetParent(entity); !parent.IsNull()) {
      json["parent"] = ToText(scene.Get<Id>(parent));
   }

   Json components = Json::object();
   if (const Name* name = scene.TryGet<Name>(entity)) {
      components["Name"] = WriteName(*name);
   }
   components["Transform"] = WriteTransform(scene.Get<Transform>(entity));
   if (const Light* light = scene.TryGet<Light>(entity)) {
      components["Light"] = WriteLight(*light);
   }
   if (const MeshInstance* instance = scene.TryGet<MeshInstance>(entity)) {
      components["MeshInstance"] = WriteMeshInstance(*instance, baseDirectory);
   }
   json["components"] = std::move(components);
   return json;
}


void ReadComponents(Scene& scene, const Entity entity, const Json& components, const std::filesystem::path& baseDirectory) {
   RequireObject(components, "components");
   for (const auto& [type, value] : components.items()) {
      if (type == "Name") {
         scene.Add<Name>(entity, ReadName(value));
      } else if (type == "Transform") {
         ReadTransform(value, scene.Get<Transform>(entity));
      } else if (type == "Light") {
         scene.Add<Light>(entity, ReadLight(value));
      } else if (type == "MeshInstance") {
         scene.Add<MeshInstance>(entity, ReadMeshInstance(value, baseDirectory));
      } else {
         PKZL_CORE_LOG_WARN("Scene file: skipped unknown component '{}'", type);
      }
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


std::string SerializeScene(const Scene& scene, const std::filesystem::path& baseDirectory) {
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
      entities.push_back(WriteEntity(scene, entity, baseDirectory));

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


Scene DeserializeScene(const std::string_view text, const std::filesystem::path& baseDirectory) {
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

   ForEachEntity(*entitiesJson, [&](const std::size_t index, const Json& json) {
      for (const auto& [key, value] : json.items()) {
         if (key == "components") {
            ReadComponents(scene, entities[index], value, baseDirectory);
         } else if (key != "id" && key != "parent") {
            PKZL_CORE_LOG_WARN("Scene file: skipped unknown entity field '{}'", key);
         }
      }
   });

   scene.UpdateWorldTransforms();
   return scene;
}


void SaveScene(const Scene& scene, const std::filesystem::path& path) {
   const std::string text = SerializeScene(scene, path.parent_path());
   Filesystem::WriteFile(path, std::as_bytes(std::span(text)));
}


Scene LoadScene(const std::filesystem::path& path) {
   const std::vector<std::byte> contents = Filesystem::ReadBinaryFile(path);
   const std::string_view text(reinterpret_cast<const char*>(contents.data()), contents.size());
   try {
      return DeserializeScene(text, path.parent_path());
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to load scene '{}': {}", path.string(), e.what()));
   }
}

}
