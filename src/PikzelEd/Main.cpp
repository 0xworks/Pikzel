// PikzelEd: the Pikzel editor.
//
//    PikzelEd [<project directory> [scene.pkscene]] [--environment <panorama.hdr>] [--d3d12]
//
// Opens the project, a directory with an Assets folder holding its source files, and the scene file if one is
// given. Without a project, a launcher window asks for one: a recent project, a new one, or one browsed for.
// File > Close Project in the editor goes back to the launcher.
// Models from the project's Assets folder are added to the scene by dragging them from the asset browser.
// In the viewport, left drag orbits, middle drag pans, the mouse wheel zooms, and holding the right button flies.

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
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelEd [<project directory> [scene.pkscene]] [--environment <panorama.hdr>] [--d3d12]";


pk::EditorSettings ParseArguments(const std::span<char*> arguments) {
   pk::EditorSettings settings;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--d3d12") {
         settings.api = pk::GraphicsApi::D3D12;
      } else if (argument == "--environment") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--environment needs a file. {}", s_Usage));
         }
         settings.environmentPath = arguments[++i];
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else if (std::filesystem::path(argument).extension() == pk::SceneFileExtension) {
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


int main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      pk::EditorSettings settings = ParseArguments(std::span(argv, static_cast<std::size_t>(argc)));
      pk::RecentProjects recentProjects(pk::Filesystem::GetExecutableDirectory() / "RecentProjects.json");

      // The launcher and the editor take turns, each in a block of its own so that one's window
      // and device are gone before the other creates its own. Closing the launcher without
      // choosing a project, or quitting the editor, ends the program.
      while (true) {
         if (settings.projectPath.empty()) {
            pk::ProjectLauncher launcher(settings.api, recentProjects);
            const std::optional<std::filesystem::path> project = launcher.Run();
            if (!project) {
               break;
            }
            settings.projectPath = *project;
         }

         pk::Editor editor(settings);
         // Only once the project has opened, so the list never offers one that failed to.
         recentProjects.Add(settings.projectPath);
         if (editor.Run() == pk::EditorExit::Quit) {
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
