// PikzelRun: plays a project's scene headlessly, with no window or graphics device.
//
//    PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]... [--watch]
//
// Loads the project's settings (input actions and collision layers), its compiled assets, and
// its built C# scripts, then plays the scene, relative to the project's Assets folder, for N
// frames of 1/60 s (600 by default) as the editor's Play does. Everything the game logs goes to
// the console.
//
// The scene is loaded as a game would load it: as the compiled scene asset, by its id, through the
// asset manager, not from its source file. A scene whose source has changed since it was compiled
// plays as it was compiled, with a warning.
//
// There is no keyboard, so input is scripted: --hold W:0-120 holds the W key down from frame 0 up
// to (not including) frame 120. Key names are those of the project file's bindings ("W", "Space",
// "LeftShift"). It may be given more than once, for several keys or several presses of one.
//
// It is for running a game's logic where there is no display, such as a build machine checking
// that a scene still plays through: it exits with 1 if anything fails to load. The scripts must
// already be built (the editor builds them when it plays, or "dotnet build" in the project's
// Scripts folder does).
//
// --watch runs the frames in real time, 60 a second, and watches the project's scripts as the
// editor does: when a script is saved, they are rebuilt in the background and hot reloaded
// between frames, while the scene plays on (see "Hot reload" in docs/Scripting.md).

#include "Pikzel/Asset/AssetDatabase.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptHost.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/DefaultFont.h"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <unordered_map>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]... [--watch]";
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
   bool isWatching = false;
};


int
ParseInteger(const std::string_view text, const std::string_view what) {
   int value = 0;
   const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
   if (error != std::errc() || end != text.data() + text.size() || value < 0) {
      throw std::runtime_error(std::format("'{}' is not a valid {}. {}", text, what, s_Usage));
   }
   return value;
}


// "W:0-120".
KeyHold
ParseHold(const std::string_view text) {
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


Arguments
ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      const bool hasValue = i + 1 < arguments.size();
      if (argument == "--frames" && hasValue) {
         result.frameCount = ParseInteger(arguments[++i], "frame count");
      } else if (argument == "--hold" && hasValue) {
         result.holds.push_back(ParseHold(arguments[++i]));
      } else if (argument == "--watch") {
         result.isWatching = true;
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


// The keyboard as the holds have it on frame.
pk::InputFrame
MakeInput(const std::vector<KeyHold>& holds, const int frame) {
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


// Finds the compiled scene asset of the scene source at scenePath, relative to the Assets folder.
// Throws std::runtime_error if there is no such source, or it has never compiled.
pk::AssetId
FindCompiledScene(const pk::AssetDatabase& database, const std::filesystem::path& scenePath) {
   const std::string name = pk::Filesystem::ToUtf8(scenePath.generic_u8string());
   const pk::AssetSource* source = database.FindSource(scenePath);
   if (source == nullptr || source->importer != pk::AssetImporter::Scene) {
      throw std::runtime_error(std::format("'{}' is not a scene in the project", name));
   }
   if (source->assets.empty()) {
      throw std::runtime_error(std::format("'{}' has not been compiled{}. Compile the project with the editor or PikzelAssetCompiler.", name, source->error.empty() ? "" : std::format(" ({})", source->error)));
   }
   if (source->state != pk::AssetSourceState::Compiled) {
      PKZL_LOG_WARN("'{}' has {} since it was compiled, so it plays as it was then. Compile the project to play it as it is.", name, source->state == pk::AssetSourceState::Failed ? "failed to compile" : "changed");
   }
   return source->assets.front().id;
}


// Brings the scene's prefab instances up to date with their compiled prefabs (see Scene/Prefab.h),
// as the editor does when it opens a scene: a scene saved before its prefabs last changed still
// plays with the change. An instance whose prefab cannot be loaded plays as it was saved.
void
UpdatePrefabInstances(pk::Scene& scene, const pk::ComponentRegistry& components, pk::AssetManager& assets) {
   std::unordered_map<pk::AssetId, pk::Scene> prefabs;
   const std::size_t updatedCount = pk::UpdatePrefabInstances(scene, components, [&](const pk::AssetId id) -> const pk::Scene* {
      try {
         const pk::AssetHandle<pk::PrefabAsset> prefab = assets.Load<pk::PrefabAsset>(id);
         return &prefabs.emplace(id, pk::DeserializeScene(prefab.Wait().text, components, {})).first->second;
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Prefab {} could not be loaded, so its instances play as they were saved: {}", id, e.what());
         return nullptr;
      }
   });
   if (updatedCount > 0) {
      scene.UpdateWorldTransforms();
   }
}


// Plays the scene, and returns whether everything it needed loaded.
bool
Run(const Arguments& arguments) {
   // Refreshed, as the compiler does, to find the scene's id and whether it is compiled; nothing is
   // compiled here.
   pk::AssetDatabase database(arguments.projectPath);
   database.Refresh();
   const pk::ProjectSettings settings = pk::LoadProjectSettings(database.GetProjectDirectory());
   // Before the world and the asset manager, which run jobs on them.
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   pk::AddPrimitiveAssets(assets);
   // Nothing is drawn here, but the UI still lays text out (Ui.MeasureText, wrapping), which needs
   // the font. Without it the game still runs, so a missing font is logged rather than fatal, as
   // in the editor.
   try {
      pk::AddDefaultFont(assets);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("The UI's default font could not be loaded, so text without a font of its own will not be laid out: {}", e.what());
   }

   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterScriptComponents(components);

   // Before the world, so that it outlives the world's ScriptSystem, which ends the scripts.
   pk::ScriptHost scripts;
   pk::World world(assets, frameJobs, settings.inputActions);
   pk::AddGameplaySystems(world);
   world.GetPhysics().SetCollisionLayers(settings.collisionLayers);
   world.SetFixedDeltaTime(1.0f / settings.fixedUpdateRate);

   // As in the editor, scripts run after the engine's own gameplay. A project with no scripts
   // plays without them.
   pk::ScriptBuilder builder(database.GetProjectDirectory());
   if (builder.HasScripts()) {
      if (!scripts.LoadGameAssembly(builder.GetOutputAssemblyPath())) {
         return false;
      }
   }
   auto scriptSystem = std::make_unique<pk::ScriptSystem>(scripts, components, assets);
   pk::ScriptSystem& scriptRunner = *scriptSystem;
   world.AddGameplaySystem(std::move(scriptSystem));

   // A scene asset holds its file's text (see SceneAsset), read here as the file would be. Paths in
   // it would be relative to the file, which a compiled asset has no notion of; no component of the
   // engine's holds one.
   const pk::AssetHandle<pk::SceneAsset> sceneAsset = assets.Load<pk::SceneAsset>(FindCompiledScene(database, arguments.scenePath));
   pk::Scene scene = pk::DeserializeScene(sceneAsset.Wait().text, components, {});
   UpdatePrefabInstances(scene, components, assets);
   world.SetScene(std::move(scene));
   world.SetSimulating(true);
   PKZL_LOG_INFO("Playing '{}' for {} frames{}", pk::Filesystem::ToUtf8(arguments.scenePath), arguments.frameCount, arguments.isWatching ? ", in real time, reloading the scripts when they change" : "");
   const auto start = std::chrono::steady_clock::now();
   for (int frame = 0; frame < arguments.frameCount; ++frame) {
      if (arguments.isWatching) {
         // Between frames, as a reload must be (see ScriptSystem::ReloadScripts). The first
         // poll's sources count as changed, as nothing has been built yet, so the scripts are
         // built once at the start.
         if (std::optional<pk::ScriptBuildResult> result = builder.TakeResult()) {
            pk::LogScriptBuildResult(*result);
            if (result->isSuccess) {
               if (const auto load = scriptRunner.ReloadScripts(result->assemblyPath)) {
                  PKZL_LOG_INFO("Reloaded scripts at frame {}: {} carried over, {} new, {} missing their class, {} failed; previous build {}", frame, load->restoredCount, load->createdCount, load->missingCount, load->failedCount, load->isPreviousUnloaded ? "unloaded" : "still in memory");
                  if (load->isPreviousUnloaded) {
                     builder.RemoveUnusedCopies(result->assemblyPath);
                  }
               }
            }
         }
         if (!builder.IsBuilding() && builder.PollForChanges()) {
            builder.StartBuild();
         }
         std::this_thread::sleep_until(start + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(static_cast<float>(frame) * s_DeltaTime)));
      }
      world.Update(MakeInput(arguments.holds, frame), s_DeltaTime);
      PKZL_PROFILE_FRAME();
   }
   PKZL_LOG_INFO("Stopped after {} frames ({:.1f} s)", arguments.frameCount, static_cast<float>(arguments.frameCount) * s_DeltaTime);
   return true;
}

}


int
main(const int argc, char* argv[]) {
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
