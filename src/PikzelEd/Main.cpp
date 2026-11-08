// PikzelEd: the Pikzel editor.
//
//    PikzelEd [scene.pkscene | model.gltf | model.glb] [--environment <panorama.hdr>] [--d3d12]
//
// Opens the scene file, or the model in a new scene, if one is given. In the viewport, left drag orbits, right or
// middle drag pans, and the mouse wheel zooms.

#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelEd/Editor.h"

#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelEd [scene.pkscene | model.gltf | model.glb] [--environment <panorama.hdr>] [--d3d12]";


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
      } else {
         settings.modelPath = argument;
      }
   }
   return settings;
}

}


int main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      pk::Editor editor(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))));
      editor.Run();
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
