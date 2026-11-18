// PikzelRun: plays a project's scene headlessly, with no window or graphics device.
//
//    PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]...
//
// Loads the project's settings (input actions and collision layers), its compiled assets, and
// its built C# scripts, then plays the scene, relative to the project's Assets folder, for N
// frames of 1/60 s (600 by default) as the editor's Play does. Everything the game logs goes to
// the console.
//
// There is no keyboard, so input is scripted: --hold W:0-120 holds the W key down from frame 0 up
// to (not including) frame 120. Key names are those of the project file's bindings ("W", "Space",
// "LeftShift"). It may be given more than once, for several keys or several presses of one.
//
// It is for running a game's logic where there is no display, such as a build machine checking
// that a scene still plays through: it exits with 1 if anything fails to load. The scripts must
// already be built (the editor builds them when it plays, or "dotnet build" in the project's
// Scripts folder does).

#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"

#include <charconv>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]...";
constexpr float s_DeltaTime = 1.0f / 60.0f;

// A key held down over the frames [start, end).
struct KeyHold {
   pk::Key key = pk::Key::A;
   int start = 0;
   int end = 0;
};

struct Arguments {
   std::filesystem::path projectPath;
   std::filesystem::path scenePath;
   int frameCount = 600;
   std::vector<KeyHold> holds;
};


int ParseInteger(const std::string_view text, const std::string_view what) {
   int value = 0;
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
   if (error != std::errc() || end != text.data() + text.size() || value < 0) {
      throw std::runtime_error(std::format("'{}' is not a valid {}. {}", text, what, s_Usage));
   }
   return value;
}


// "W:0-120".
KeyHold ParseHold(const std::string_view text) {
   const std::size_t colon = text.find(':');
   const std::size_t dash = text.find('-', colon);
   if (colon == std::string_view::npos || dash == std::string_view::npos) {
      throw std::runtime_error(std::format("'{}' is not a key hold, such as W:0-120. {}", text, s_Usage));
   }
   const std::string_view keyName = text.substr(0, colon);
   const std::optional<pk::Key> key = pk::ParseKey(keyName);
   if (!key) {
      throw std::runtime_error(std::format("'{}' is not a key name", keyName));
   }
   return {.key = *key, .start = ParseInteger(text.substr(colon + 1, dash - colon - 1), "frame"), .end = ParseInteger(text.substr(dash + 1), "frame")};
}


Arguments ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      const bool hasValue = i + 1 < arguments.size();
      if (argument == "--frames" && hasValue) {
         result.frameCount = ParseInteger(arguments[++i], "frame count");
      } else if (argument == "--hold" && hasValue) {
         result.holds.push_back(ParseHold(arguments[++i]));
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option, or one without its value: '{}'. {}", argument, s_Usage));
      } else if (result.projectPath.empty()) {
         // argv is in the system's narrow encoding, which path converts from.
         result.projectPath = std::filesystem::path(argument);
      } else if (result.scenePath.empty()) {
         result.scenePath = std::filesystem::path(argument);
      } else {
         throw std::runtime_error(std::format("Unexpected argument '{}'. {}", argument, s_Usage));
      }
   }
   if (result.projectPath.empty() || result.scenePath.empty()) {
      throw std::runtime_error(std::format("No project or scene given. {}", s_Usage));
   }
   return result;
}


// Where the editor's script build puts the project's assembly: Library/Scripts/bin/Debug, named
// after the one .csproj in the project's Scripts folder (see PikzelEd/ScriptProject.h).
std::optional<std::filesystem::path> FindScriptAssembly(const std::filesystem::path& projectDirectory) {
   std::error_code error;
   for (const auto& entry : std::filesystem::directory_iterator(projectDirectory / "Scripts", error)) {
      if (entry.path().extension() == ".csproj") {
         return projectDirectory / "Library" / "Scripts" / "bin" / "Debug" / entry.path().stem().concat(".dll");
      }
   }
   return std::nullopt;
}


// The keyboard as the holds have it on frame.
pk::InputFrame MakeInput(const std::vector<KeyHold>& holds, const int frame) {
   pk::InputFrame input;
   for (const KeyHold& hold : holds) {
      const auto key = static_cast<std::size_t>(hold.key);
      if (frame >= hold.start && frame < hold.end) {
         input.keysDown.set(key);
         if (frame == hold.start) {
            input.keysPressed.set(key);
         }
      }
   }
   return input;
}


// Plays the scene, and returns whether everything it needed loaded.
bool Run(const Arguments& arguments) {
   const pk::AssetDatabase database(arguments.projectPath);
   const pk::ProjectSettings settings = pk::LoadProjectSettings(database.GetProjectDirectory());
   pk::AssetManager assets({.directory = database.GetCompiledDirectory()});
   pk::AddPrimitiveAssets(assets);

   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterScriptComponents(components);

   // Before the world, so that it outlives the world's ScriptSystem, which ends the scripts.
   pk::ScriptHost scripts;
   pk::World world(assets, settings.inputActions);
   pk::AddGameplaySystems(world);
   world.GetPhysics().SetCollisionLayers(settings.collisionLayers);

   // As in the editor, scripts run after the engine's own gameplay. A project with no scripts
   // plays without them.
   if (const std::optional<std::filesystem::path> assembly = FindScriptAssembly(database.GetProjectDirectory())) {
      if (!scripts.LoadGameAssembly(*assembly)) {
         return false;
      }
   }
   world.AddGameplaySystem(std::make_unique<pk::ScriptSystem>(scripts));

   world.SetScene(pk::LoadScene(database.GetAssetsDirectory() / arguments.scenePath, components));
   world.SetSimulating(true);
   PKZL_LOG_INFO("Playing '{}' for {} frames", pk::Filesystem::ToUtf8(arguments.scenePath), arguments.frameCount);
   for (int frame = 0; frame < arguments.frameCount; ++frame) {
      world.Update(MakeInput(arguments.holds, frame), s_DeltaTime);
   }
   PKZL_LOG_INFO("Stopped after {} frames ({:.1f} s)", arguments.frameCount, static_cast<float>(arguments.frameCount) * s_DeltaTime);
   return true;
}

}


int main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      if (!Run(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))))) {
         exitCode = 1;
      }
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
