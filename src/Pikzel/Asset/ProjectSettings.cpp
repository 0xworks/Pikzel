#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Input/InputSerialization.h"

#include <cstdint>
#include <exception>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view s_Format = "Pikzel Project";
constexpr int64_t s_Version = 1;

}


ProjectSettings LoadProjectSettings(const std::filesystem::path& projectDirectory) {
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
      if (const int64_t version = json.at("version").get<int64_t>(); version != s_Version) {
         throw std::runtime_error(std::format("version {} is not supported", version));
      }
      ProjectSettings settings;
      settings.startupScene = Filesystem::FromUtf8(json.value("startupScene", std::string())).make_preferred();
      if (const auto it = json.find("inputActions"); it != json.end()) {
         settings.inputActions = ReadInputActions(*it);
      }
      return settings;
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the project settings '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void SaveProjectSettings(const std::filesystem::path& projectDirectory, const ProjectSettings& settings) {
   Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"startupScene", Filesystem::ToUtf8(settings.startupScene.generic_u8string())},
   };
   // Left out when there are none, so that a project that does not use them yet has a file
   // that does not mention them.
   if (!settings.inputActions.empty()) {
      json["inputActions"] = WriteInputActions(settings.inputActions);
   }
   const std::string text = json.dump(3) + "\n";
   Filesystem::WriteFile(projectDirectory / ProjectSettingsFileName, std::as_bytes(std::span(text)));
}

}
