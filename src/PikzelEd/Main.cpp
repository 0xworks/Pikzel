// PikzelEd: the Pikzel editor.
//
//    PikzelEd [<project directory> [scene.pkscene | prefab.pkprefab]] [--d3d12]
//
// Opens the project, a directory with an Assets folder holding its source files, and the scene file if one is
// given. Without a project, a launcher window asks for one: a recent project, a new one, or one browsed for.
// File > Close Project in the editor goes back to the launcher.
// Models from the project's Assets folder are added to the scene by dragging them from the asset browser, and HDR
// panoramas light it through the SkyLight component.
// In the viewport, left drag orbits, middle drag pans, the mouse wheel zooms, and holding the right button flies.
// Clicking selects, and Shift+left drag selects what is in a box; with Ctrl held as well, both add to the selection.

#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelEd/Editor.h"
#include "PikzelEd/ProjectLauncher.h"
#include "PikzelEd/RecentProjects.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelEd [<project directory> [scene.pkscene | prefab.pkprefab]] [--d3d12]";


pk::EditorSettings
ParseArguments(const std::span<char*> arguments) {
   pk::EditorSettings settings;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--d3d12") {
         settings.api = pk::GraphicsApi::D3D12;
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else if (const std::filesystem::path extension = std::filesystem::path(argument).extension(); extension == pk::SceneFileExtension || extension == pk::PrefabFileExtension) {
         settings.scenePath = argument;
      } else if (settings.projectPath.empty()) {
         settings.projectPath = argument;
      } else {
         throw std::runtime_error(std::format("Unexpected argument '{}'. {}", argument, s_Usage));
      }
   }
   if (settings.projectPath.empty() && !settings.scenePath.empty()) {
      throw std::runtime_error(std::format("A scene needs the project it belongs to. {}", s_Usage));
   }
   return settings;
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      pk::EditorSettings settings = ParseArguments(std::span(argv, static_cast<std::size_t>(argc)));
      pk::RecentProjects recentProjects(pk::Filesystem::GetExecutableDirectory() / "RecentProjects.json");

      // The launcher and the editor take turns, each in a block of its own so that one's window
      // and device are gone before the other creates its own. Closing the launcher without
      // choosing a project, or quitting the editor, ends the program.
      std::string openError;
      while (true) {
         const bool isFromLauncher = settings.projectPath.empty();
         if (isFromLauncher) {
            pk::ProjectLauncher launcher(settings.api, recentProjects, std::exchange(openError, {}));
            const std::optional<std::filesystem::path> project = launcher.Run();
            if (!project) {
               break;
            }
            settings.projectPath = *project;
         }

         // A project chosen in the launcher that cannot be opened goes back to it, to say why and
         // choose another. One named on the command line ends the program with the error.
         std::unique_ptr<pk::Editor> editor;
         try {
            editor = std::make_unique<pk::Editor>(settings);
         } catch (const std::exception& e) {
            if (!isFromLauncher) {
               throw;
            }
            PKZL_LOG_ERROR("{}", e.what());
            openError = e.what();
            settings.projectPath.clear();
            continue;
         }
         // Only once the project has opened, so the list never offers one that failed to.
         recentProjects.Add(settings.projectPath);
         if (editor->Run() == pk::EditorExit::Quit) {
            break;
         }

         // The scene from the command line belonged to the project just closed.
         settings.projectPath.clear();
         settings.scenePath.clear();
      }
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
