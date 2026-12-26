#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Guid.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonNumbers.h"
#include "Pikzel/Core/JsonText.h"
#include "Pikzel/Input/InputSerialization.h"

#include <algorithm>
#include <cstddef>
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


// Reads "window" (see ProjectSettings.h). Fields left out keep their defaults.
GameWindowSettings
ReadGameWindow(const Json& json) {
   RequireObject(json, "window");
   GameWindowSettings window;
   if (const auto it = json.find("title"); it != json.end()) {
      window.title = ReadString(*it, "window.title");
   }
   if (const auto it = json.find("width"); it != json.end()) {
      window.width = ReadUint32(*it, "window.width");
   }
   if (const auto it = json.find("height"); it != json.end()) {
      window.height = ReadUint32(*it, "window.height");
   }
   if (const auto it = json.find("isFullscreen"); it != json.end()) {
      if (!it->is_boolean()) {
         throw std::runtime_error("window.isFullscreen must be true or false");
      }
      window.isFullscreen = it->get<bool>();
   }
   if (window.width < 1 || window.width > MaxGameWindowSize || window.height < 1 || window.height > MaxGameWindowSize) {
      throw std::runtime_error(std::format("the window's width and height must be between 1 and {}", MaxGameWindowSize));
   }
   return window;
}


Json
WriteGameWindow(const GameWindowSettings& window) {
   const GameWindowSettings defaults;
   Json json = Json::object();
   if (window.title != defaults.title) {
      json["title"] = window.title;
   }
   if (window.width != defaults.width) {
      json["width"] = window.width;
   }
   if (window.height != defaults.height) {
      json["height"] = window.height;
   }
   if (window.isFullscreen != defaults.isFullscreen) {
      json["isFullscreen"] = window.isFullscreen;
   }
   return json;
}


// Reads "audioBuses" (see ProjectSettings.h). An unknown name is an error, as a misspelt one would
// otherwise leave the bus it meant at full volume.
AudioMix
ReadAudioMix(const Json& json) {
   RequireObject(json, "audioBuses");
   AudioMix mix;
   for (const auto& [name, value] : json.items()) {
      const auto found = std::ranges::find(AudioBusNames, name);
      if (found == AudioBusNames.end()) {
         throw std::runtime_error(std::format("audioBuses has '{}', which is not a bus", name));
      }
      const float volume = ReadFloat(value, std::format("audioBuses.{}", name));
      if (!(volume >= 0.0f && volume <= MaxAudioBusVolume)) {
         throw std::runtime_error(std::format("audioBuses.{} must be between 0 and {}", name, MaxAudioBusVolume));
      }
      mix.volumes[static_cast<std::size_t>(found - AudioBusNames.begin())] = volume;
   }
   return mix;
}


Json
WriteAudioMix(const AudioMix& mix) {
   Json json = Json::object();
   for (std::size_t bus = 0; bus < AudioBusCount; ++bus) {
      if (mix.volumes[bus] != 1.0f) {
         json[std::string(AudioBusNames[bus])] = mix.volumes[bus];
      }
   }
   return json;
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
      if (const auto it = json.find("audioBuses"); it != json.end()) {
         settings.audioMix = ReadAudioMix(*it);
      }
      if (const auto it = json.find("window"); it != json.end()) {
         settings.window = ReadGameWindow(*it);
      }
      return settings;
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the project settings '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings) {
   // The settings to save cannot hold what is in a file that could not be read.
   try {
      LoadProjectSettings(projectDirectory);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("The project settings were not saved, as that would lose what is in their file. {}", e.what()));
   }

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
   if (settings.audioMix != AudioMix{}) {
      json["audioBuses"] = WriteAudioMix(settings.audioMix);
   }
   if (settings.window != GameWindowSettings{}) {
      json["window"] = WriteGameWindow(settings.window);
   }
   WarnReplacedNumbers("Project settings", ReplaceNonFinite(json));
   const std::string text = WriteJsonText(json);
   Filesystem::WriteFile(projectDirectory / ProjectSettingsFileName, std::as_bytes(std::span(text)));
}

}
