// PikzelAssetCompiler: compiles a project's source assets.
//
//    PikzelAssetCompiler <project directory> [--force]
//
// Finds the source files in the project's Assets folder, creates .meta files for new ones, and compiles every source
// that changed since it was last compiled into the project's Library folder, as the editor does when it opens a
// project (see Asset/AssetDatabase.h). --force compiles every source, changed or not.
//
// Sources are imported in parallel, on a worker for each hardware thread but one (the main thread helps), and their
// results logged in the order of their paths, so the output is the same however the work was shared out.
//
// It exits with 1 if any source has failed to compile, including one that failed before and has not changed since,
// so a build script can stop on a broken asset.
//
// Scenes are compiled by reading them with the engine's components, to list the assets they use (see
// SceneDependencyReader in Asset/AssetDatabase.h), so the compiler registers the same components the editor and
// PikzelRun do.

#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string_view>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelAssetCompiler <project directory> [--force]";

struct Arguments {
   std::filesystem::path projectPath;
   bool isForced = false;
};


Arguments
ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--force") {
         result.isForced = true;
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else if (result.projectPath.empty()) {
         // argv is in the system's narrow encoding, which path converts from.
         result.projectPath = std::filesystem::path(argument);
      } else {
         throw std::runtime_error(std::format("Unexpected argument '{}'. {}", argument, s_Usage));
      }
   }
   if (result.projectPath.empty()) {
      throw std::runtime_error(std::format("No project given. {}", s_Usage));
   }
   return result;
}


// Compiles the project, and returns whether every source is compiled.
bool
CompileProject(const Arguments& arguments) {
   // Before the database, which reads scenes with them, and must not outlive them.
   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterScriptComponents(components);

   pk::AssetDatabase database(arguments.projectPath, pk::MakeSceneDependencyReader(components));
   database.Refresh();
   for (const std::filesystem::path& path : database.GetOrphanedMetaFiles()) {
      PKZL_LOG_WARN("'{}' has no source file beside it", pk::Filesystem::ToUtf8(path));
   }

   // Compiling is all this program does, so its pool uses the whole machine.
   pk::JobPool jobs({.name = "Compile worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   const pk::CompileResult result = arguments.isForced ? database.CompileAll(jobs) : database.CompileStale(jobs);

   std::size_t failedCount = 0;
   for (const pk::AssetSource& source : database.GetSources()) {
      if (source.state == pk::AssetSourceState::Failed) {
         ++failedCount;
         PKZL_LOG_ERROR("'{}' failed to compile: {}", pk::Filesystem::ToUtf8(source.path.generic_u8string()), source.error);
      }
   }
   PKZL_LOG_INFO("{} sources: compiled {}, {} up to date, {} failed", database.GetSources().size(), result.compiledCount, database.GetSources().size() - result.compiledCount - failedCount, failedCount);
   return failedCount == 0;
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      if (!CompileProject(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))))) {
         exitCode = 1;
      }
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
