// PikzelRun: plays a project's scene with no window, and shows what happened.
//
//    PikzelRun <project directory> <scene> [options]
//
//    --build                       compile the project's assets and scripts first
//    --frames N                    how many frames to play (600)
//    --hold Key:start-end          hold a key down
//    --input script.txt            play the input in a file
//    --trace Entity:Component.field
//    --trace-file out.csv          record values, frame by frame
//    --screenshot frame:out.png    save a picture of a frame
//    --size WxH                    the size of the view (1280x720)
//    --camera x,y,z:x,y,z          take the screenshots from one point, looking at another
//    --audio out.wav               record the sound
//    --watch                       play in real time, reloading the scripts as they change
//
// Loads the project's settings (input actions and collision layers), its compiled assets, and
// its built C# scripts, then plays the scene, relative to the project's Assets folder, for N
// frames of 1/60 s as the editor's Play does. Everything the game logs goes to the console.
//
// It is for running a game's logic where there is no display, or no one to look at it: a build
// machine checking that a scene still plays through, or a script (or an AI agent) that changes a
// game and needs to see what the change did. It exits with 1 if anything asked for could not be
// done. It uses no graphics device unless asked for a screenshot.
//
// The scene is loaded as a game would load it: as the compiled scene asset, by its id, through the
// asset manager, not from its source file. A scene whose source has changed since it was compiled
// plays as it was compiled, with a warning. So is a scene the game changes to (Scene.Load in a
// script), between frames, without counting a frame for it; one that cannot be loaded ends the run
// as a failure.
//
// --build brings the project up to date first, as PikzelAssetCompiler and "dotnet build" in its
// Scripts folder would. Without it, the scripts must already be built. If anything fails to build,
// nothing is played: a run of the version before would look like a run of this one.
//
// There is no keyboard, so input is scripted. --hold W:0-120 holds the W key down from frame 0 up
// to (not including) frame 120. Key names are those of the project file's bindings ("W", "Space",
// "LeftShift"). It may be given more than once, for several keys or several presses of one.
// --input reads a file that can do the same for every key, mouse button, gamepad button and axis
// (see InputScript.h). The two may be used together.
//
// --trace may be given more than once. It records a value after every frame, into a table with a
// row for each (see StateTrace.h for what can be named). --screenshot may too, and its picture is
// of the same moment as its frame's row: after that frame's update. A picture is what the player
// would show, with the game's UI, and needs a GPU (see ScreenshotRenderer.h).
//
// --watch runs the frames in real time, 60 a second, and watches the project's scripts as the
// editor does: when a script is saved, they are rebuilt in the background and hot reloaded
// between frames, while the scene plays on (see "Hot reload" in docs/Scripting.md).
//
// --audio records what the game plays to a WAV file (stereo, 16-bit, at the mixer's rate), as a
// device would hear it: the world plays through a mixer, which is rendered for each frame's 1/60 s
// after the frame. Without it a headless run is silent, and its sounds are only requests. It is
// how a game's sounds can be checked where nobody can listen, or listened to afterwards.

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Game/GameFiles.h"
#include "Pikzel/Game/GameSession.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/UiContext.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/ImageFile.h"
#include "PikzelAssetPipeline/SceneDependencies.h"
#include "PikzelRun/InputScript.h"
#include "PikzelRun/ScreenshotRenderer.h"
#include "PikzelRun/StateTrace.h"

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelRun <project directory> <scene> [--build] [--frames N] [--hold Key:start-end]... [--input script.txt] [--trace Entity:Component.field]... [--trace-file out.csv] [--screenshot frame:out.png]... [--size WxH] [--camera x,y,z:x,y,z] [--audio out.wav] [--watch]";
constexpr float s_DeltaTime = 1.0f / 60.0f;

struct Screenshot {
   int frame = 0;
   std::filesystem::path path;
};

struct Arguments {
   std::filesystem::path projectPath;
   std::filesystem::path scenePath;
   int frameCount = 600;
   bool isBuilding = false;
   bool isWatching = false;
   pk::InputScript input;
   // What to record, and the file to write it to.
   std::vector<std::string> traces;
   std::filesystem::path tracePath;
   // In order of frame.
   std::vector<Screenshot> screenshots;
   pk::ScreenshotSettings view;
   std::optional<pk::ScreenshotCamera> camera;
   // Where to record the game's sound, or empty for silence.
   std::filesystem::path audioPath;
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


// "120:out.png". The first colon ends the frame, as a Windows path may hold another.
Screenshot
ParseScreenshot(const std::string_view text) {
   const std::size_t colon = text.find(':');
   if (colon == std::string_view::npos || colon + 1 == text.size()) {
      throw std::runtime_error(std::format("'{}' is not a screenshot, such as 120:out.png. {}", text, s_Usage));
   }
   return {.frame = ParseInteger(text.substr(0, colon), "frame"), .path = std::filesystem::path(text.substr(colon + 1))};
}


// "1280x720".
pk::ScreenshotSettings
ParseSize(const std::string_view text) {
   // The largest texture every GPU can be relied on to make.
   constexpr int maxSize = 16384;
   const std::size_t cross = text.find('x');
   if (cross == std::string_view::npos) {
      throw std::runtime_error(std::format("'{}' is not a size, such as 1280x720. {}", text, s_Usage));
   }
   const int width = ParseInteger(text.substr(0, cross), "width");
   const int height = ParseInteger(text.substr(cross + 1), "height");
   if (width < 1 || height < 1 || width > maxSize || height > maxSize) {
      throw std::runtime_error(std::format("The size must be from 1x1 to {0}x{0}", maxSize));
   }
   return {.width = static_cast<uint32_t>(width), .height = static_cast<uint32_t>(height)};
}


// "1,2,3".
rtm::vector4f
ParsePoint(std::string_view text) {
   std::array<float, 3> values = {};
   for (std::size_t i = 0; i < values.size(); ++i) {
      const std::size_t length = i + 1 < values.size() ? text.find(',') : text.size();
      const std::string_view number = text.substr(0, length);
      const auto [end, error] = std::from_chars(number.data(), number.data() + number.size(), values[i]);
      if (length == std::string_view::npos || error != std::errc() || end != number.data() + number.size() || !std::isfinite(values[i])) {
         throw std::runtime_error(std::format("'{}' is not a point, such as 0,1.5,4. {}", text, s_Usage));
      }
      text.remove_prefix(std::min(length + 1, text.size()));
   }
   return rtm::vector_set(values[0], values[1], values[2]);
}


// "0,2,5:0,1,0": where the camera is, and what it looks at.
pk::ScreenshotCamera
ParseCamera(const std::string_view text) {
   const std::size_t colon = text.find(':');
   if (colon == std::string_view::npos) {
      throw std::runtime_error(std::format("'{}' is not a camera, such as 0,2,5:0,1,0. {}", text, s_Usage));
   }
   const pk::ScreenshotCamera camera = {.position = ParsePoint(text.substr(0, colon)), .target = ParsePoint(text.substr(colon + 1))};
   if (rtm::vector_all_near_equal3(camera.position, camera.target, 1.0e-4f)) {
      throw std::runtime_error(std::format("'{}' looks at the point it is at", text));
   }
   return camera;
}


void
ReadInputScript(const std::filesystem::path& path, pk::InputScript& input) {
   const std::vector<std::byte> contents = pk::Filesystem::ReadBinaryFile(path);
   try {
      input.AddLines({reinterpret_cast<const char*>(contents.data()), contents.size()});
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("'{}', {}", pk::Filesystem::ToUtf8(path), e.what()));
   }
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
         result.input.AddKeyHold(arguments[++i]);
      } else if (argument == "--input" && hasValue) {
         ReadInputScript(std::filesystem::path(arguments[++i]), result.input);
      } else if (argument == "--trace" && hasValue) {
         result.traces.emplace_back(arguments[++i]);
      } else if (argument == "--trace-file" && hasValue) {
         result.tracePath = std::filesystem::path(arguments[++i]);
      } else if (argument == "--screenshot" && hasValue) {
         result.screenshots.push_back(ParseScreenshot(arguments[++i]));
      } else if (argument == "--size" && hasValue) {
         result.view = ParseSize(arguments[++i]);
      } else if (argument == "--camera" && hasValue) {
         result.camera = ParseCamera(arguments[++i]);
      } else if (argument == "--build") {
         result.isBuilding = true;
      } else if (argument == "--audio" && hasValue) {
         result.audioPath = std::filesystem::path(arguments[++i]);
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
   if (result.traces.empty() != result.tracePath.empty()) {
      throw std::runtime_error(std::format("--trace and --trace-file are used together: what to record, and where. {}", s_Usage));
   }
   std::ranges::stable_sort(result.screenshots, {}, &Screenshot::frame);
   if (!result.screenshots.empty() && result.screenshots.back().frame >= result.frameCount) {
      throw std::runtime_error(std::format("There is no frame {} to take a screenshot of: {} are played, counted from 0. Play more with --frames.", result.screenshots.back().frame, result.frameCount));
   }
   return result;
}


// Makes the folder a file is to be written in, if there is none.
void
CreateParentDirectory(const std::filesystem::path& path) {
   if (path.has_parent_path()) {
      std::filesystem::create_directories(path.parent_path());
   }
}


// Writes interleaved stereo samples, clamped to [-1, 1] by the mixer, as a 16-bit PCM WAV file.
void
WriteWav(const std::filesystem::path& path, const std::vector<float>& samples) {
   std::ofstream file(path, std::ios::binary);
   if (!file) {
      throw std::runtime_error(std::format("Cannot write '{}'", pk::Filesystem::ToUtf8(path.u8string())));
   }
   const auto write = [&file](const auto value) {
      file.write(reinterpret_cast<const char*>(&value), sizeof(value));
   };
   const uint32_t dataSize = static_cast<uint32_t>(samples.size() * sizeof(int16_t));
   file.write("RIFF", 4);
   write(uint32_t{36 + dataSize});
   file.write("WAVEfmt ", 8);
   write(uint32_t{16});                                             // the format chunk's size
   write(uint16_t{1});                                              // PCM
   write(static_cast<uint16_t>(pk::Mixer::ChannelCount));
   write(static_cast<uint32_t>(pk::Mixer::SampleRate));
   write(static_cast<uint32_t>(pk::Mixer::SampleRate * pk::Mixer::ChannelCount * sizeof(int16_t))); // bytes a second
   write(static_cast<uint16_t>(pk::Mixer::ChannelCount * sizeof(int16_t)));                         // bytes a frame
   write(uint16_t{16});                                             // bits a sample
   file.write("data", 4);
   write(dataSize);
   for (const float sample : samples) {
      write(static_cast<int16_t>(sample * 32767.0f));
   }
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


// Compiles what has changed among the project's assets, and builds its scripts. Throws
// std::runtime_error, with the reasons logged, if any of it fails.
void
BuildProject(pk::AssetDatabase& database, pk::ScriptBuilder& builder) {
   {
      // Nothing else runs meanwhile, so the pool uses the whole machine.
      pk::JobPool jobs({.name = "Compile worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
      const pk::CompileResult result = database.CompileStale(jobs);
      PKZL_LOG_INFO("Compiled {} of {} sources", result.compiledCount, database.GetSources().size());
   }
   bool isSuccess = database.GetSourcesWithoutId().empty();
   for (const pk::AssetSource& source : database.GetSources()) {
      if (source.state == pk::AssetSourceState::Failed) {
         PKZL_LOG_ERROR("'{}' failed to compile: {}", pk::Filesystem::ToUtf8(source.path.generic_u8string()), source.error);
         isSuccess = false;
      }
   }
   if (builder.HasScripts()) {
      if (builder.StartBuild()) {
         const pk::ScriptBuildResult result = builder.WaitForResult();
         pk::LogScriptBuildResult(result);
         isSuccess = isSuccess && result.isSuccess;
         if (result.isSuccess) {
            // The run loads the build itself, not the copy made for hot reloading.
            std::error_code error;
            std::filesystem::remove_all(result.assemblyPath.parent_path(), error);
         }
      } else {
         isSuccess = false;
      }
   }
   if (!isSuccess) {
      throw std::runtime_error("The project did not build, so it was not played");
   }
}


// Plays the scene, and returns whether everything asked for was done.
bool
Run(Arguments arguments) {
   // Before the database, which reads scenes with them, and must not outlive them.
   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterAiComponents(components);
   pk::RegisterScriptComponents(components);
   // Refreshed, as the compiler does, to find the scene's id and whether it is compiled.
   pk::AssetDatabase database(arguments.projectPath, pk::MakeSceneDependencyReader(components));
   database.Refresh();
   pk::ScriptBuilder builder(database.GetProjectDirectory());
   if (arguments.isBuilding) {
      BuildProject(database, builder);
   }
   const pk::ProjectSettings settings = pk::LoadProjectSettings(database.GetProjectDirectory());
   // Before the world and the asset manager, which run jobs on them.
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({.directory = database.GetCompiledDirectory()}, backgroundJobs);
   // Before the session, whose world plays through it.
   pk::Mixer mixer;
   std::vector<float> recording;

   // The scripts as last built. A project with no scripts plays without them.
   pk::GameSession session(assets, frameJobs, settings, builder.HasScripts() ? builder.GetOutputAssemblyPath() : std::filesystem::path());
   // A project's own saves, as in the editor (see "Saves" in Game/GameFiles.h).
   session.SetSaveDirectory(pk::GetProjectSaveDirectory(database.GetProjectDirectory()));
   pk::World& world = session.GetWorld();
   if (!arguments.audioPath.empty()) {
      world.GetAudio().SetMixer(&mixer);
   }
   pk::StateTrace trace(components, [&](const pk::Entity entity) {
      return session.GetScriptSystem().GetScriptFields(entity);
   });
   for (const std::string& target : arguments.traces) {
      trace.Add(target);
   }
   std::optional<pk::ScreenshotRenderer> screenshotRenderer;
   if (!arguments.screenshots.empty()) {
      screenshotRenderer.emplace(assets, arguments.view);
   }
   // The view the game's UI is laid out in, whether or not it is ever drawn. The cursor points at it
   // only if the input says where it is: otherwise it would rest on whatever is in the corner.
   const float viewWidth = static_cast<float>(arguments.view.width);
   const float viewHeight = static_cast<float>(arguments.view.height);
   world.GetUi().SetViewSize(viewWidth, viewHeight);

   session.LoadScene(FindCompiledScene(database, arguments.scenePath));
   PKZL_LOG_INFO("Playing '{}' for {} frames{}", pk::Filesystem::ToUtf8(arguments.scenePath), arguments.frameCount, arguments.isWatching ? ", in real time, reloading the scripts when they change" : "");
   const auto start = std::chrono::steady_clock::now();
   int frameCount = 0;
   auto nextScreenshot = arguments.screenshots.begin();
   while (frameCount < arguments.frameCount) {
      const int frame = frameCount;
      if (arguments.isWatching) {
         // Between frames, as a reload must be (see ScriptSystem::ReloadScripts). The first
         // poll's sources count as changed, as nothing has been built yet, so the scripts are
         // built once at the start.
         if (std::optional<pk::ScriptBuildResult> result = builder.TakeResult()) {
            pk::LogScriptBuildResult(*result);
            if (result->isSuccess) {
               if (const auto load = session.GetScriptSystem().ReloadScripts(result->assemblyPath)) {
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
      world.GetUi().SetViewport({.width = viewWidth, .height = viewHeight, .hasPointer = arguments.input.HasCursor() && world.GetUi().IsCursorVisible()});
      world.Update(arguments.input.NextFrame(), s_DeltaTime);
      if (!arguments.traces.empty()) {
         trace.Record(world.GetScene(), frame, static_cast<float>(frame + 1) * s_DeltaTime);
      }
      for (; nextScreenshot != arguments.screenshots.end() && nextScreenshot->frame == frame; ++nextScreenshot) {
         CreateParentDirectory(nextScreenshot->path);
         pk::Filesystem::WriteFile(nextScreenshot->path, pk::EncodePng(screenshotRenderer->Capture(world, arguments.camera)));
         PKZL_LOG_INFO("Saved frame {} to '{}'", frame, pk::Filesystem::ToUtf8(nextScreenshot->path));
      }
      if (!arguments.audioPath.empty()) {
         // The frame's length of sound, rendered as a device would ask for it, in blocks.
         constexpr std::size_t blockFrames = 400; // 1/120 s: two blocks a frame
         for (int block = 0; block < 2; ++block) {
            const std::size_t offset = recording.size();
            recording.resize(offset + blockFrames * pk::Mixer::ChannelCount);
            mixer.Render(std::span(recording).subspan(offset));
         }
      }
      ++frameCount;
      PKZL_PROFILE_FRAME();
      // The game ended itself (Application.Quit), after the frame it asked from.
      if (world.IsQuitRequested()) {
         PKZL_LOG_INFO("The game quit at frame {}", frame);
         break;
      }
      // The game asked for another scene (Scene.Load), after the frame it asked from.
      if (const pk::AssetId scene = world.GetRequestedScene(); !scene.IsNull()) {
         PKZL_LOG_INFO("Loading scene {} at frame {}", scene, frame);
         session.LoadScene(scene);
         if (screenshotRenderer) {
            screenshotRenderer->ReleaseAssets();
         }
      }
   }
   PKZL_LOG_INFO("Stopped after {} frames ({:.1f} s)", frameCount, static_cast<float>(frameCount) * s_DeltaTime);
   if (!arguments.audioPath.empty()) {
      world.GetAudio().SetMixer(nullptr);
      WriteWav(arguments.audioPath, recording);
      PKZL_LOG_INFO("Recorded the sound to '{}'", pk::Filesystem::ToUtf8(arguments.audioPath.u8string()));
   }
   bool isSuccess = true;
   if (!arguments.traces.empty()) {
      const std::string csv = trace.ToCsv();
      CreateParentDirectory(arguments.tracePath);
      pk::Filesystem::WriteFile(arguments.tracePath, std::as_bytes(std::span(csv)));
      PKZL_LOG_INFO("Recorded the trace to '{}'", pk::Filesystem::ToUtf8(arguments.tracePath));
      for (const std::string& target : trace.GetMissingTargets()) {
         PKZL_LOG_ERROR("Nothing was found to trace for '{}' in any frame. There was no such entity, or it had no such component, or its script exposes no such field.", target);
         isSuccess = false;
      }
   }
   for (; nextScreenshot != arguments.screenshots.end(); ++nextScreenshot) {
      PKZL_LOG_ERROR("There is no screenshot of frame {}, as the game ended before it", nextScreenshot->frame);
      isSuccess = false;
   }
   return isSuccess;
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
