#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Input/InputSerialization.h"

#include <cstdint>
#include <exception>
#include <format>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view s_Format = "Pikzel Project";
// 2: the startup scene by id rather than by path.
constexpr int64_t s_Version = 2;


// Reads "collisionLayers" (see ProjectSettings.h). Names must be unique and non-empty, and each
// name a layer collides with must be one of the layers, since a misspelt name would otherwise
// silently drop a collision.
CollisionLayers
ReadCollisionLayers(const Json& json) {
   if (json.empty() || json.size() > MaxCollisionLayers) {
      throw std::runtime_error(std::format("there must be between 1 and {} collision layers", MaxCollisionLayers));
   }
   CollisionLayers layers;
   for (const Json& layer : json) {
      std::string name = layer.at("name").get<std::string>();
      if (name.empty() || layers.Find(name)) {
         throw std::runtime_error(std::format("collision layer names must be unique and not empty ('{}')", name));
      }
      layers.names.push_back(std::move(name));
   }
   for (uint32_t index = 0; index < layers.GetLayerCount(); ++index) {
      const Json& layer = json[index];
      const auto it = layer.find("collidesWith");
      if (it == layer.end()) {
         continue;
      }
      for (const Json& other : *it) {
         const std::string otherName = other.get<std::string>();
         const std::optional<uint32_t> otherIndex = layers.Find(otherName);
         if (!otherIndex) {
            throw std::runtime_error(std::format("collision layer '{}' collides with '{}', which is not a layer", layers.names[index], otherName));
         }
         layers.SetCollides(index, *otherIndex, true);
      }
   }
   return layers;
}


Json
WriteCollisionLayers(const CollisionLayers& layers) {
   Json json = Json::array();
   for (uint32_t index = 0; index < layers.GetLayerCount(); ++index) {
      Json collidesWith = Json::array();
      for (uint32_t other = 0; other < layers.GetLayerCount(); ++other) {
         if (layers.DoCollide(index, other)) {
            collidesWith.push_back(layers.names[other]);
         }
      }
      json.push_back({{"name", layers.names[index]}, {"collidesWith", std::move(collidesWith)}});
   }
   return json;
}

}


ProjectSettings
LoadProjectSettings(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path path = projectDirectory / ProjectSettingsFileName;
   if (!std::filesystem::exists(path)) {
      return {};
   }

   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      const Json json = Json::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
      if (json.at("format").get<std::string>() != s_Format) {
         throw std::runtime_error("it is not a project settings file");
      }
      const int64_t version = json.at("version").get<int64_t>();
      if (version < 1 || version > s_Version) {
         throw std::runtime_error(std::format("version {} is not supported", version));
      }
      ProjectSettings settings;
      const std::string startupScene = json.value("startupScene", std::string());
      if (version == 1) {
         settings.formerStartupScene = Filesystem::FromUtf8(startupScene).make_preferred();
      } else if (!startupScene.empty()) {
         const std::optional<Guid> id = ParseGuid(startupScene);
         if (!id) {
            throw std::runtime_error(std::format("startupScene must be a scene's id, 32 hexadecimal digits, not '{}'", startupScene));
         }
         settings.startupScene = *id;
      }
      settings.fixedUpdateRate = json.value("fixedUpdateRate", DefaultFixedUpdateRate);
      // Written so that NaN fails too.
      if (!(settings.fixedUpdateRate >= MinFixedUpdateRate && settings.fixedUpdateRate <= MaxFixedUpdateRate)) {
         throw std::runtime_error(std::format("fixedUpdateRate must be between {} and {} steps a second", MinFixedUpdateRate, MaxFixedUpdateRate));
      }
      if (const auto it = json.find("inputActions"); it != json.end()) {
         settings.inputActions = ReadInputActions(*it);
      }
      if (const auto it = json.find("collisionLayers"); it != json.end()) {
         settings.collisionLayers = ReadCollisionLayers(*it);
      }
      return settings;
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the project settings '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings) {
   Json json = {
      {"format", s_Format},
      {"version", s_Version},
   };
   if (!settings.startupScene.IsNull()) {
      json["startupScene"] = std::format("{}", settings.startupScene);
   }
   // Left out when there are none, so that a project that does not use them yet has a file
   // that does not mention them.
   if (settings.fixedUpdateRate != DefaultFixedUpdateRate) {
      json["fixedUpdateRate"] = settings.fixedUpdateRate;
   }
   if (!settings.inputActions.empty()) {
      json["inputActions"] = WriteInputActions(settings.inputActions);
   }
   if (settings.collisionLayers != CollisionLayers::MakeDefault()) {
      json["collisionLayers"] = WriteCollisionLayers(settings.collisionLayers);
   }
   const std::string text = json.dump(3) + "\n";
   Filesystem::WriteFile(projectDirectory / ProjectSettingsFileName, std::as_bytes(std::span(text)));
}

}
