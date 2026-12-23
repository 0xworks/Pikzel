// PikzelPackager: packages a project as a game that runs on another machine, without the editor.
//
//    PikzelPackager <project directory> <output directory> [--name <name>]
//
// It writes a folder holding the player, the engine's files and the game (see PikzelAssetPipeline/GamePackage.h
// and docs/Player.md), to be zipped up or copied as it is. The game starts by running the
// executable in it, which is the player named after the game.
//
// It does what the editor does before playing, then copies the result:
//
//  1. Compiles the project's assets, as PikzelAssetCompiler does. Any source that fails to compile
//     stops the packaging: a game shipped without one of its assets would fail later, and less
//     clearly.
//  2. Builds the project's scripts, if it has any, in the Release configuration rather than the
//     editor's Debug one, so that the shipped game runs optimised code.
//  3. Copies the player and its engine files from beside this program, and the project's settings,
//     compiled assets and scripts into the package's Game folder, and writes the manifest.
//
// --name is the game's name: its window's title (unless the project gives one) and the
// executable's file name. It is the project folder's name if not given, as when the player plays
// a project.
//
// The player is the one built with this program, so a package runs the engine the packager was
// built from. It exits with 1 if anything fails, so a build script can stop on it.

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/GamePackage.h"
#include "PikzelAssetPipeline/SceneDependencies.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelPackager <project directory> <output directory> [--name <name>]";

// The player's file name, beside this program.
#if defined(_WIN32)
constexpr std::string_view s_PlayerFileName = "PikzelPlayer.exe";
#else
constexpr std::string_view s_PlayerFileName = "PikzelPlayer";
#endif

struct Arguments {
   std::filesystem::path projectDirectory;
   std::filesystem::path outputDirectory;
   std::string name;
};


Arguments
ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--name") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--name needs a name. {}", s_Usage));
         }
         result.name = arguments[++i];
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else if (result.projectDirectory.empty()) {
         // argv is in the system's narrow encoding, which path converts from.
         result.projectDirectory = std::filesystem::path(argument);
      } else if (result.outputDirectory.empty()) {
         result.outputDirectory = std::filesystem::path(argument);
      } else {
         throw std::runtime_error(std::format("Unexpected argument '{}'. {}", argument, s_Usage));
      }
   }
   if (result.outputDirectory.empty()) {
      throw std::runtime_error(std::format("A project and an output directory are needed. {}", s_Usage));
   }
   // Absolute, and without a trailing separator, so that its filename is the project's name.
   result.projectDirectory = std::filesystem::absolute(result.projectDirectory).lexically_normal();
   if (!result.projectDirectory.has_filename()) {
      result.projectDirectory = result.projectDirectory.parent_path();
   }
   if (result.name.empty()) {
      result.name = pk::Filesystem::ToUtf8(result.projectDirectory.filename());
   }
   return result;
}


// Compiles the project's assets, and returns the ids of those to package (see
// CollectPackageAssets). Throws if any source failed to compile.
std::vector<pk::AssetId>
CompileAssets(const std::filesystem::path& projectDirectory, const pk::AssetId startupScene, std::filesystem::path& compiledDirectory) {
   // Before the database, which reads scenes with them to list what they use, and must not
   // outlive them.
   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterAiComponents(components);
   pk::RegisterScriptComponents(components);

   pk::AssetDatabase database(projectDirectory, pk::MakeSceneDependencyReader(components));
   database.Refresh();
   pk::JobPool jobs({.name = "Compile worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   const pk::CompileResult result = database.CompileStale(jobs);

   std::vector<pk::AssetId> assets = pk::CollectPackageAssets(database, startupScene);
   PKZL_LOG_INFO("Compiled {} of {} sources ({} assets)", result.compiledCount, database.GetSources().size(), assets.size());
   compiledDirectory = database.GetCompiledDirectory();
   return assets;
}


void
Package(const Arguments& arguments) {
   // Checked first, as everything else takes a while: the player cannot start a game without it.
   const pk::ProjectSettings settings = pk::LoadProjectSettings(arguments.projectDirectory);
   if (settings.startupScene.IsNull()) {
      throw std::runtime_error(std::format("'{}' has no startup scene. Choose one in the editor (File > Startup Scene, with the scene open).", pk::Filesystem::ToUtf8(arguments.projectDirectory)));
   }

   pk::GamePackageContents contents{
      .name = arguments.name,
      .projectDirectory = arguments.projectDirectory,
      .playerExecutable = pk::Filesystem::GetExecutableDirectory() / s_PlayerFileName,
   };
   contents.assets = CompileAssets(arguments.projectDirectory, settings.startupScene, contents.compiledAssetsDirectory);
   // The .NET the player beside this would run on, to package with it.
   contents.dotnetRuntime = pk::FindDotnetRuntime({.assemblyDirectory = contents.playerExecutable.parent_path() / "Managed"});
   PKZL_LOG_INFO("Packaging the .NET runtime in '{}'", pk::Filesystem::ToUtf8(contents.dotnetRuntime->framework));

   const pk::ScriptBuilder scripts(arguments.projectDirectory);
   if (scripts.HasScripts()) {
      const pk::ScriptBuildResult build = scripts.BuildRelease();
      pk::LogScriptBuildResult(build);
      if (!build.isSuccess) {
         throw std::runtime_error("The scripts failed to build, so the game is not packaged");
      }
      contents.scriptAssembly = build.assemblyPath;
   }

   const pk::GamePackageResult result = pk::WriteGamePackage(contents, arguments.outputDirectory);
   PKZL_LOG_INFO("Packaged '{}': {} files, {:.1f} MB, in '{}'", arguments.name, result.fileCount, static_cast<double>(result.byteCount) / (1024.0 * 1024.0), pk::Filesystem::ToUtf8(std::filesystem::absolute(arguments.outputDirectory)));
   PKZL_LOG_INFO("Start it with '{}'", pk::Filesystem::ToUtf8(std::filesystem::absolute(result.executable)));
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      Package(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))));
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
