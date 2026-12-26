#include "PikzelAssetPipeline/GamePackage.h"

#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/PackFile.h"
#include "Pikzel/Game/GameFiles.h"
#include "Pikzel/Renderer/Shader.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/ExecutableIcon.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <format>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// Whether path is directory or inside it. Both are made absolute and normalised first, and
// resolved through links as far as they exist.
bool
IsSameOrInside(const std::filesystem::path& path, const std::filesystem::path& directory) {
   std::error_code error;
   const std::filesystem::path p = std::filesystem::weakly_canonical(std::filesystem::absolute(path), error);
   const std::filesystem::path d = std::filesystem::weakly_canonical(std::filesystem::absolute(directory), error);
   const std::filesystem::path relative = p.lexically_relative(d);
   return !relative.empty() && *relative.begin() != "..";
}


// Empties outputDirectory if it holds an earlier package, or creates it. Refuses anything else:
// a mistyped path must not delete someone's files.
void
PrepareOutputDirectory(const GamePackageContents& contents, const std::filesystem::path& outputDirectory) {
   // A package cannot be written over what goes into it.
   if (IsSameOrInside(contents.projectDirectory, outputDirectory) || IsSameOrInside(contents.playerExecutable, outputDirectory)) {
      throw std::runtime_error(std::format("'{}' holds the project or the player, so a package cannot be written there", Filesystem::ToUtf8(outputDirectory)));
   }
   std::error_code error;
   if (std::filesystem::exists(outputDirectory, error)) {
      if (!std::filesystem::is_directory(outputDirectory, error)) {
         throw std::runtime_error(std::format("'{}' is a file, not a directory", Filesystem::ToUtf8(outputDirectory)));
      }
      if (!std::filesystem::is_empty(outputDirectory, error)) {
         if (!std::filesystem::exists(outputDirectory / PackagedGameDirectoryName / GameManifestFileName, error)) {
            throw std::runtime_error(std::format("'{}' is not empty, and is not an earlier package. Choose an empty or new directory.", Filesystem::ToUtf8(outputDirectory)));
         }
         for (const auto& entry : std::filesystem::directory_iterator(outputDirectory)) {
            std::filesystem::remove_all(entry.path(), error);
            if (error) {
               throw std::runtime_error(std::format("Failed to remove the earlier package's '{}' (is the game still running?): {}", Filesystem::ToUtf8(entry.path()), error.message()));
            }
         }
      }
   }
   std::filesystem::create_directories(outputDirectory, error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(outputDirectory), error.message()));
   }
}


void
CopyFile(const std::filesystem::path& from, const std::filesystem::path& to, GamePackageResult& result) {
   std::error_code error;
   std::filesystem::create_directories(to.parent_path(), error);
   if (!error) {
      std::filesystem::copy_file(from, to, std::filesystem::copy_options::overwrite_existing, error);
   }
   if (error) {
      throw std::runtime_error(std::format("Failed to copy '{}' to '{}': {}", Filesystem::ToUtf8(from), Filesystem::ToUtf8(to), error.message()));
   }
   ++result.fileCount;
   result.byteCount += std::filesystem::file_size(to, error);
}


// The engine files the player needs, from the list the build writes beside it (see
// PlayerFileListName), relative to the player's directory.
std::vector<std::filesystem::path>
ReadPlayerFileList(const std::filesystem::path& playerDirectory) {
   const std::filesystem::path listPath = playerDirectory / PlayerFileListName;
   std::vector<std::byte> bytes;
   try {
      bytes = Filesystem::ReadBinaryFile(listPath);
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("The list of the player's files could not be read, so it is not known what to copy. The build writes it beside the player: build PikzelPlayer. {}", e.what()));
   }
   const std::string_view text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
   std::vector<std::filesystem::path> files;
   std::size_t start = 0;
   while (start < text.size()) {
      std::size_t end = text.find('\n', start);
      if (end == std::string_view::npos) {
         end = text.size();
      }
      std::string_view line = text.substr(start, end - start);
      start = end + 1;
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
         line.remove_suffix(1);
      }
      if (line.empty()) {
         continue;
      }
      const std::filesystem::path file = Filesystem::FromUtf8(line);
      // The list is the build's, but a path out of the player's directory would copy, and write,
      // outside the package.
      const std::filesystem::path normal = file.lexically_normal();
      if (file.has_root_path() || normal.empty() || *normal.begin() == "..") {
         throw std::runtime_error(std::format("'{}' lists '{}', which is not inside the player's directory", Filesystem::ToUtf8(listPath), line));
      }
      files.push_back(normal);
   }
   if (files.empty()) {
      throw std::runtime_error(std::format("'{}' lists no files", Filesystem::ToUtf8(listPath)));
   }
   return files;
}


// The images of the project's icon, or none if it has no icon.
std::vector<IconImage>
ReadGameIcon(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path path = projectDirectory / GameIconFileName;
   if (!std::filesystem::exists(path)) {
      return {};
   }
   try {
      return ReadIconImages(Filesystem::ReadBinaryFile(path));
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Failed to read the game's icon, '{}': {}", Filesystem::ToUtf8(path), e.what()));
   }
}


// Packs entries into path, counting it in result.
void
WritePack(const std::filesystem::path& path, std::vector<PackFileEntry> entries, GamePackageResult& result) {
   std::error_code error;
   std::filesystem::create_directories(path.parent_path(), error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(path.parent_path()), error.message()));
   }
   WritePackFile(path, std::move(entries));
   ++result.fileCount;
   result.byteCount += std::filesystem::file_size(path, error);
}


void
CopyDirectory(const std::filesystem::path& from, const std::filesystem::path& to, GamePackageResult& result) {
   if (!std::filesystem::is_directory(from)) {
      throw std::runtime_error(std::format("'{}' is missing", Filesystem::ToUtf8(from)));
   }
   for (const auto& entry : std::filesystem::recursive_directory_iterator(from)) {
      if (entry.is_regular_file()) {
         CopyFile(entry.path(), to / entry.path().lexically_relative(from), result);
      }
   }
}


// Copies the project's extra files, if it has any, to the package's root. Called once the rest of the
// package is there, so that one that would replace part of it is found.
void
CopyExtraFiles(const std::filesystem::path& projectDirectory, const std::filesystem::path& outputDirectory, GamePackageResult& result) {
   const std::filesystem::path from = projectDirectory / GameExtraFilesDirectoryName;
   if (!std::filesystem::is_directory(from)) {
      return;
   }
   for (const auto& entry : std::filesystem::recursive_directory_iterator(from)) {
      if (!entry.is_regular_file()) {
         continue;
      }
      const std::filesystem::path to = outputDirectory / entry.path().lexically_relative(from);
      if (std::filesystem::exists(to)) {
         throw std::runtime_error(std::format("The project's '{}' would replace a file of the package's own. Rename it.", Filesystem::ToUtf8(entry.path())));
      }
      CopyFile(entry.path(), to, result);
   }
}


// Copies the runtime into outputDirectory/dotnet, at the same places under it as under its own
// root, with the runtime's licence and notices, which its MIT licence asks to go with it.
void
CopyDotnetRuntime(const DotnetRuntimeFiles& runtime, const std::filesystem::path& outputDirectory, GamePackageResult& result) {
   const std::filesystem::path dotnetDirectory = outputDirectory / PackagedDotnetDirectoryName;
   for (const auto& path : {runtime.hostfxr, runtime.framework}) {
      if (!IsSameOrInside(path, runtime.dotnetRoot)) {
         throw std::runtime_error(std::format("The .NET runtime's '{}' is not in its root, '{}'", Filesystem::ToUtf8(path), Filesystem::ToUtf8(runtime.dotnetRoot)));
      }
   }
   CopyFile(runtime.hostfxr, dotnetDirectory / runtime.hostfxr.lexically_relative(runtime.dotnetRoot), result);
   CopyDirectory(runtime.framework, dotnetDirectory / runtime.framework.lexically_relative(runtime.dotnetRoot), result);
   for (const std::string_view notice : {"LICENSE.txt", "ThirdPartyNotices.txt"}) {
      const std::filesystem::path path = runtime.dotnetRoot / notice;
      if (std::filesystem::is_regular_file(path)) {
         CopyFile(path, dotnetDirectory / notice, result);
      } else {
         PKZL_LOG_WARN("The .NET runtime's {} was not found in '{}', so the package goes without it", notice, Filesystem::ToUtf8(runtime.dotnetRoot));
      }
   }
}

}


std::vector<AssetId>
CollectPackageAssets(const AssetDatabase& database, const AssetId startupScene) {
   if (startupScene.IsNull()) {
      throw std::runtime_error("The project has no startup scene, which the game would start with. Choose one in the editor (File > Startup Scene, with the scene open).");
   }
   std::vector<AssetId> assets;
   std::size_t failedCount = 0;
   for (const AssetSource& source : database.GetSources()) {
      if (source.state != AssetSourceState::Compiled) {
         ++failedCount;
         PKZL_LOG_ERROR("'{}' is not compiled{}{}", Filesystem::ToUtf8(source.path.generic_u8string()), source.error.empty() ? "" : ": ", source.error);
         continue;
      }
      for (const AssetInfo& info : source.assets) {
         assets.push_back(info.id);
      }
   }
   for (const SourceWithoutId& source : database.GetSourcesWithoutId()) {
      ++failedCount;
      PKZL_LOG_ERROR("'{}' is not compiled, as its .meta file could not be written: {}", Filesystem::ToUtf8(source.path.generic_u8string()), source.error);
   }
   // A game shipped without one of its assets would fail later, and less clearly.
   if (failedCount > 0) {
      throw std::runtime_error(std::format("{} source{} did not compile, so the game is not packaged", failedCount, failedCount == 1 ? "" : "s"));
   }
   if (!std::ranges::contains(assets, startupScene)) {
      throw std::runtime_error("The project's startup scene is not one of its compiled assets. Has it been deleted?");
   }
   return assets;
}


std::filesystem::path
MakeGameExecutableName(const std::string_view name, const std::filesystem::path& playerExecutable) {
   return MakeGameFileName(name).concat(playerExecutable.extension().native());
}


std::filesystem::path
ChoosePackageDirectory(const std::filesystem::path& picked, const std::string_view name) {
   // A folder that cannot be looked in is not taken for an earlier package, and packaging into it
   // reports why it cannot be used.
   std::error_code error;
   if (std::filesystem::exists(picked / PackagedGameDirectoryName / GameManifestFileName, error)) {
      return picked;
   }
   return picked / MakeGameExecutableName(name, {});
}


GamePackageResult
WriteGamePackage(const GamePackageContents& contents, const std::filesystem::path& outputDirectory) {
   if (!std::filesystem::is_regular_file(contents.playerExecutable)) {
      throw std::runtime_error(std::format("The player, '{}', is missing. Build PikzelPlayer.", Filesystem::ToUtf8(contents.playerExecutable)));
   }
   // Read before anything is deleted, so that a build without the list, or a bad icon, leaves an
   // earlier package as it was.
   const std::filesystem::path playerDirectory = contents.playerExecutable.parent_path();
   const std::vector<std::filesystem::path> playerFiles = ReadPlayerFileList(playerDirectory);
   const std::vector<IconImage> icon = ReadGameIcon(contents.projectDirectory);
   PrepareOutputDirectory(contents, outputDirectory);
   GamePackageResult result;

   // The player and the engine's files it reads, from beside it: the shaders packed, the rest as
   // they are.
   result.executable = outputDirectory / MakeGameExecutableName(contents.name, contents.playerExecutable);
   CopyFile(contents.playerExecutable, result.executable, result);
   if (!icon.empty()) {
      const uint64_t copiedSize = std::filesystem::file_size(result.executable);
      SetExecutableIcon(result.executable, icon);
      result.byteCount += std::filesystem::file_size(result.executable) - copiedSize;
   }
   std::vector<PackFileEntry> shaders;
   for (const std::filesystem::path& file : playerFiles) {
      if (*file.begin() == "Shaders") {
         shaders.push_back({.name = Filesystem::ToUtf8(file.lexically_relative("Shaders").generic_u8string()), .file = playerDirectory / file});
      } else {
         CopyFile(playerDirectory / file, outputDirectory / file, result);
      }
   }
   if (!shaders.empty()) {
      WritePack(outputDirectory / ShaderPackFileName, std::move(shaders), result);
   }
   if (contents.dotnetRuntime) {
      CopyDotnetRuntime(*contents.dotnetRuntime, outputDirectory, result);
   }

   // The game. The pack is written even with no assets in it, as the player refuses a game
   // without one.
   const std::filesystem::path gameDirectory = outputDirectory / PackagedGameDirectoryName;
   CopyFile(contents.projectDirectory / "Project.json", gameDirectory / "Project.json", result);
   std::vector<PackFileEntry> assets;
   assets.reserve(contents.assets.size());
   for (const AssetId id : contents.assets) {
      assets.push_back({.name = GetPackedAssetName(id), .file = GetCompiledAssetPath(contents.compiledAssetsDirectory, id)});
   }
   WritePack(gameDirectory / AssetPackFileName, std::move(assets), result);

   GameManifest manifest{.name = contents.name};
   if (!contents.scriptAssembly.empty()) {
      if (!std::filesystem::is_regular_file(contents.scriptAssembly)) {
         throw std::runtime_error(std::format("The scripts' assembly, '{}', is missing", Filesystem::ToUtf8(contents.scriptAssembly)));
      }
      CopyDirectory(contents.scriptAssembly.parent_path(), gameDirectory / "Scripts", result);
      manifest.scriptAssembly = std::filesystem::path("Scripts") / contents.scriptAssembly.filename();
   }
   CopyExtraFiles(contents.projectDirectory, outputDirectory, result);
   // Last, so that a package that failed partway is not mistaken for a whole one.
   SaveGameManifest(gameDirectory, manifest);
   ++result.fileCount;
   return result;
}

}
