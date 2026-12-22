// PikzelRun: plays a project's scene headlessly, with no window or graphics device.
//
//    PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]... [--watch]
//              [--audio out.wav]
//
// Loads the project's settings (input actions and collision layers), its compiled assets, and
// its built C# scripts, then plays the scene, relative to the project's Assets folder, for N
// frames of 1/60 s (600 by default) as the editor's Play does. Everything the game logs goes to
// the console.
//
// The scene is loaded as a game would load it: as the compiled scene asset, by its id, through the
// asset manager, not from its source file. A scene whose source has changed since it was compiled
// plays as it was compiled, with a warning. So is a scene the game changes to (Scene.Load in a
// script), between frames, without counting a frame for it; one that cannot be loaded ends the run
// as a failure.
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
//
// --audio records what the game plays to a WAV file (stereo, 16-bit, at the mixer's rate), as a
// device would hear it: the world plays through a mixer, which is rendered for each frame's 1/60 s
// after the frame. Without it a headless run is silent, and its sounds are only requests. It is
// how a game's sounds can be checked where nobody can listen, or listened to afterwards.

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
#include "Pikzel/Input/InputCodes.h"
#include "Pikzel/Input/InputState.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelRun <project directory> <scene> [--frames N] [--hold Key:start-end]... [--watch] [--audio out.wav]";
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
   // Before the session, whose world plays through it.
   pk::Mixer mixer;
   std::vector<float> recording;

   // The scripts as last built. A project with no scripts plays without them.
   pk::ScriptBuilder builder(database.GetProjectDirectory());
   pk::GameSession session(assets, frameJobs, settings, builder.HasScripts() ? builder.GetOutputAssemblyPath() : std::filesystem::path());
   // A project's own saves, as in the editor (see "Saves" in Game/GameFiles.h).
   session.SetSaveDirectory(pk::GetProjectSaveDirectory(database.GetProjectDirectory()));
   pk::World& world = session.GetWorld();
   if (!arguments.audioPath.empty()) {
      world.GetAudio().SetMixer(&mixer);
   }
   session.LoadScene(FindCompiledScene(database, arguments.scenePath));
   PKZL_LOG_INFO("Playing '{}' for {} frames{}", pk::Filesystem::ToUtf8(arguments.scenePath), arguments.frameCount, arguments.isWatching ? ", in real time, reloading the scripts when they change" : "");
   const auto start = std::chrono::steady_clock::now();
   int frameCount = 0;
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
      world.Update(MakeInput(arguments.holds, frame), s_DeltaTime);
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
      }
   }
   PKZL_LOG_INFO("Stopped after {} frames ({:.1f} s)", frameCount, static_cast<float>(frameCount) * s_DeltaTime);
   if (!arguments.audioPath.empty()) {
      world.GetAudio().SetMixer(nullptr);
      WriteWav(arguments.audioPath, recording);
      PKZL_LOG_INFO("Recorded the sound to '{}'", pk::Filesystem::ToUtf8(arguments.audioPath.u8string()));
   }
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
