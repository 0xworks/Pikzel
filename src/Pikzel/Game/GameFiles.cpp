#include "Pikzel/Game/GameFiles.h"

#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/FieldSerialization.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JsonText.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scripting/ScriptBuilder.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view s_Format = "Pikzel Game";
constexpr int64_t s_Version = 2;


// Whether path stays inside the directory it is relative to, so that a manifest cannot point the
// player at files outside its game.
bool
IsInsideDirectory(const std::filesystem::path& path) {
   if (path.empty() || path.has_root_path()) {
      return false;
   }
   const std::filesystem::path normal = path.lexically_normal();
   return !normal.empty() && *normal.begin() != "..";
}


// The directory as an absolute path without a trailing separator, so that its filename is its
// name: "MyGame/" would otherwise have an empty one.
std::filesystem::path
NormaliseDirectory(const std::filesystem::path& directory) {
   std::filesystem::path normal = std::filesystem::absolute(directory).lexically_normal();
   if (!normal.has_filename() && normal.has_relative_path()) {
      normal = normal.parent_path();
   }
   return normal;
}


// A packaged game's save directory (see "Saves" in GameFiles.h), or empty, with a warning, if the
// player's data folder cannot be found: the game can still be played without saves.
std::filesystem::path
GetPackagedSaveDirectory(const std::string_view name) {
   try {
      return Filesystem::GetUserDataDirectory() / MakeGameFileName(name) / "Saves";
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("The game cannot save: {}", e.what());
      return {};
   }
}

}


std::filesystem::path
MakeGameFileName(const std::string_view name) {
   // Windows' rules are the strictest, so they serve every platform: no control characters, none
   // of these, and no trailing dots or spaces.
   constexpr std::string_view forbidden = R"(<>:"/\|?*)";
   std::string fileName;
   for (const char c : name) {
      const bool isControl = static_cast<unsigned char>(c) < 0x20 || c == 0x7f;
      fileName += isControl || forbidden.contains(c) ? '_' : c;
   }
   while (!fileName.empty() && (fileName.back() == '.' || fileName.back() == ' ')) {
      fileName.pop_back();
   }
   if (std::ranges::all_of(fileName, [](const char c) {
          return c == '_' || c == ' ';
       })) {
      fileName = "Game";
   }
   return Filesystem::FromUtf8(fileName);
}


std::filesystem::path
GetProjectSaveDirectory(const std::filesystem::path& projectDirectory) {
   return projectDirectory / "Library" / "Saves";
}


GameFiles
FindProjectGameFiles(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path directory = NormaliseDirectory(projectDirectory);
   // Checked here, as reading a project's settings without the file gives the defaults, which
   // would only fail later, for want of a startup scene.
   if (!std::filesystem::is_regular_file(directory / ProjectSettingsFileName)) {
      throw std::runtime_error(std::format("'{}' is not a project or a packaged game: it has no {} or {}", Filesystem::ToUtf8(directory), ProjectSettingsFileName, GameManifestFileName));
   }
   GameFiles files{
      .name = Filesystem::ToUtf8(directory.filename()),
      .settingsDirectory = directory,
      .assetsDirectory = directory / "Library" / "Assets",
      .saveDirectory = GetProjectSaveDirectory(directory),
   };
   const ScriptBuilder builder(directory);
   if (builder.HasScripts()) {
      files.scriptAssembly = builder.GetOutputAssemblyPath();
      if (!std::filesystem::exists(files.scriptAssembly)) {
         throw std::runtime_error(std::format("The project's scripts have not been built ('{}' is missing). Build them by playing the project in the editor, or with \"dotnet build\" in its Scripts folder.", Filesystem::ToUtf8(files.scriptAssembly)));
      }
   }
   return files;
}


GameFiles
FindPackagedGameFiles(const std::filesystem::path& gameDirectory) {
   const std::filesystem::path directory = NormaliseDirectory(gameDirectory);
   const GameManifest manifest = LoadGameManifest(directory);
   GameFiles files{
      .name = manifest.name,
      .settingsDirectory = directory,
      .assetPack = directory / AssetPackFileName,
      .saveDirectory = GetPackagedSaveDirectory(manifest.name),
   };
   if (!std::filesystem::is_regular_file(files.assetPack)) {
      throw std::runtime_error(std::format("The game in '{}' is incomplete: it has no {}.", Filesystem::ToUtf8(directory), AssetPackFileName));
   }
   if (!manifest.scriptAssembly.empty()) {
      files.scriptAssembly = (directory / manifest.scriptAssembly).make_preferred();
      if (!std::filesystem::exists(files.scriptAssembly)) {
         throw std::runtime_error(std::format("The game in '{}' is incomplete: its scripts ('{}') are missing.", Filesystem::ToUtf8(directory), Filesystem::ToUtf8(manifest.scriptAssembly)));
      }
   }
   return files;
}


GameFiles
FindGameFiles(const std::filesystem::path& directory) {
   if (!std::filesystem::is_directory(directory)) {
      throw std::runtime_error(std::format("There is no game in '{}': {}", Filesystem::ToUtf8(directory), std::filesystem::exists(directory) ? "it is a file, not a folder" : "the folder does not exist"));
   }
   if (std::filesystem::exists(directory / GameManifestFileName)) {
      return FindPackagedGameFiles(directory);
   }
   return FindProjectGameFiles(directory);
}


GameManifest
LoadGameManifest(const std::filesystem::path& gameDirectory) {
   const std::filesystem::path path = gameDirectory / GameManifestFileName;
   try {
      const std::vector<std::byte> bytes = Filesystem::ReadBinaryFile(path);
      const Json json = Json::parse(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
      if (json.at("format").get<std::string>() != s_Format) {
         throw std::runtime_error("it is not a game manifest");
      }
      const int64_t version = json.at("version").get<int64_t>();
      if (version == 1) {
         throw std::runtime_error("it was packaged by an earlier version of the engine, which kept the assets in a folder rather than a pack. Package the game again.");
      }
      if (version < 1 || version > s_Version) {
         throw std::runtime_error(std::format("version {} is not supported", version));
      }
      GameManifest manifest{.name = json.at("name").get<std::string>()};
      if (const auto it = json.find("scriptAssembly"); it != json.end()) {
         manifest.scriptAssembly = Filesystem::FromUtf8(it->get<std::string>());
         if (!IsInsideDirectory(manifest.scriptAssembly)) {
            throw std::runtime_error(std::format("scriptAssembly must be a path inside the game's folder, not '{}'", it->get<std::string>()));
         }
      }
      return manifest;
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the game manifest '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


void
SaveGameManifest(const std::filesystem::path& gameDirectory, const GameManifest& manifest) {
   Json json = {
      {"format", s_Format},
      {"version", s_Version},
      {"name", manifest.name},
   };
   if (!manifest.scriptAssembly.empty()) {
      json["scriptAssembly"] = Filesystem::ToUtf8(manifest.scriptAssembly.generic_u8string());
   }
   const std::string text = WriteJsonText(json);
   Filesystem::WriteFile(gameDirectory / GameManifestFileName, std::as_bytes(std::span(text)));
}

}
