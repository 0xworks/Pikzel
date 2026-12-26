// PikzelPlayer: plays a game in a window of its own, without the editor.
//
//    PikzelPlayer [project or game directory]
//
// It is what a game ships as: the game's startup scene, run by the same world as the editor's
// Play (see Game/GameSession.h), drawn from the scene's active camera with the game's UI over it,
// and given the keyboard, mouse and gamepads whenever its window has the focus. There is no editor
// UI, and no Dear ImGui.
//
// The game is a project being developed, or a packaged game: a folder with a Game.json manifest
// (see Game/GameFiles.h). With no directory given, it is the packaged game in the Game folder
// beside the executable, which is how a shipped game starts.
//
// It reads what a project compiles to, never its sources: the project's settings (Project.json),
// its compiled assets and its scripts' built assembly. For a project, compile it and build its
// scripts first, with the editor (which does both as it opens the project and plays it), or
// PikzelAssetCompiler and "dotnet build" in the project's Scripts folder.
//
// While the startup scene loads, the window shows a loading screen (see LoadingScreen.h), rather
// than the blank the system fills a window with until something is drawn in it. So it does while
// any scene the game changes to loads (Scene.Load in a script, see "Changing scene" in
// Scene/World.h).
//
// The cursor is the game's: hidden and captured for turning a camera, or shown while the game's
// UI asks for it (a menu; see UI/UiContext.h). Escape is the game's too, for its own pause menu.
// Closing the window ends the game, as does the game itself (Application.Quit in a script).
// Ctrl+Shift+F11 shows the frame rate (see FrameRateCounter.h).
//
// On Windows it is a windowed program, with no console of its own (see CMakeLists.txt), so it
// writes its log to a file in the user's local application data, in a folder named after the
// executable: %LOCALAPPDATA%\<Game>\Player.log for a package, whose executable is named after the
// game. The last run's log is kept as Player-prev.log. Started from a terminal, it writes to the
// terminal too. If the game cannot start, or fails, a message box says why and where the log is,
// as a game started by double-clicking has nowhere else to say it.

#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Audio/AudioDevice.h"
#include "Pikzel/Audio/Mixer.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Game/GameFiles.h"
#include "Pikzel/Game/GameSession.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/AutoExposure.h"
#include "Pikzel/Renderer/Color.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/RenderQuality.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Renderer/UiRenderer.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/UiContext.h"
#include "Pikzel/UI/UiDrawList.h"
#include "PikzelPlayer/FrameRateCounter.h"
#include "PikzelPlayer/LoadingScreen.h"

#if defined(_WIN32)
   #include <windows.h>
#endif

#include <algorithm>
#include <chrono>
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

constexpr std::string_view s_Usage = "Usage: PikzelPlayer [project or game directory]";

// Shown where there is no camera to draw the scene from: dark, so that a game's UI still reads
// over it.
const pk::Color s_NoCameraColor = pk::Color::FromSrgb(0.05f, 0.05f, 0.06f);

// The loading screen stays up for at least this many seconds, so that a game that loads in a
// moment does not flash it up too briefly to read, and fades in and out over the second.
constexpr float s_LoadingScreenMinimumTime = 1.0f;
constexpr float s_LoadingScreenFadeTime = 0.25f;
// How long each frame of the loading screen spends uploading the scene's assets to the GPU, which
// blocks: long enough that uploading is not slowed much by drawing, short enough that the window
// still answers the system and the bar moves.
constexpr auto s_LoadingUploadBudget = std::chrono::milliseconds(20);


// The game's directory: the one given, or the packaged game beside the executable.
std::filesystem::path
ParseArguments(const std::span<char*> arguments) {
   if (arguments.size() > 2 || (arguments.size() == 2 && std::string_view(arguments[1]).starts_with("--"))) {
      throw std::runtime_error(std::string(s_Usage));
   }
   if (arguments.size() == 1) {
      const std::filesystem::path packaged = pk::Filesystem::GetExecutableDirectory() / pk::PackagedGameDirectoryName;
      if (!std::filesystem::exists(packaged / pk::GameManifestFileName)) {
         throw std::runtime_error(std::format("There is no game in '{}'. {}", pk::Filesystem::ToUtf8(packaged), s_Usage));
      }
      return packaged;
   }
   // argv is in the system's narrow encoding, which path converts from.
   return std::filesystem::path(arguments[1]);
}


// Plays the game until its window is closed.
void
Run(const std::filesystem::path& gameDirectory) {
   const pk::GameFiles files = pk::FindGameFiles(gameDirectory);
   const pk::ProjectSettings settings = pk::LoadProjectSettings(files.settingsDirectory);
   if (settings.startupScene.IsNull()) {
      throw std::runtime_error(std::format("'{}' has no startup scene. Choose one in the editor (File > Startup Scene, with the scene open).", files.name));
   }

   // Before the world and the asset manager, which run jobs on them.
   pk::JobPool frameJobs({.name = "Frame worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   pk::JobPool backgroundJobs({.name = "Background worker", .threadCount = 2});
   pk::AssetManager assets({.directory = files.assetsDirectory, .pack = files.assetPack}, backgroundJobs);
   // Before the session, so that it outlives the world's audio system, which plays through it.
   pk::Mixer mixer;
   // A packaged player runs on the .NET packaged beside it; one built with the engine has none
   // there, and runs on the installed .NET, as the editor does.
   pk::ScriptHostSettings scriptHost;
   const std::filesystem::path packagedDotnet = pk::Filesystem::GetExecutableDirectory() / pk::PackagedDotnetDirectoryName;
   if (std::filesystem::exists(packagedDotnet)) {
      scriptHost.dotnetRoot = packagedDotnet;
      PKZL_LOG_INFO("Running on the .NET packaged with the game, in '{}'", pk::Filesystem::ToUtf8(packagedDotnet));
   }
   pk::GameSession session(assets, frameJobs, settings, files.scriptAssembly, scriptHost);
   session.SetSaveDirectory(files.saveDirectory);
   pk::World& world = session.GetWorld();

   // As the project asks (see GameWindowSettings). A title left empty is the game's name. Hidden
   // until the loading screen is in it.
   const pk::GameWindowSettings& windowSettings = settings.window;
   const std::string title = windowSettings.title.empty() ? files.name : windowSettings.title;
   pk::Window window({
      .title = title,
      .width = windowSettings.width,
      .height = windowSettings.height,
      .isFullscreen = windowSettings.isFullscreen,
      .isVisible = false,
   });
   pk::GraphicsDevice device;
   pk::SwapChain swapChain(device, window, {.depthFormat = pk::Format::D32Float});
   pk::UiRenderer uiRenderer(device, assets, swapChain.GetFormat(), swapChain.GetFramesInFlight());

   // The loading screen, drawn at opacity, which DrawLoadingScreen works out. Its time starts
   // again with each scene loaded.
   pk::LoadingScreen loadingScreen(assets, title);
   auto loadingStart = std::chrono::steady_clock::now();
   const auto getLoadingTime = [&] {
      return std::chrono::duration<float>(std::chrono::steady_clock::now() - loadingStart).count();
   };
   const auto drawLoadingScreen = [&](const float opacity) {
      auto frame = swapChain.BeginFrame();
      if (!frame) {
         return;
      }
      const pk::FramebufferSize size = window.GetFramebufferSize();
      const pk::UiDrawList& drawList = loadingScreen.Draw(static_cast<float>(size.width), static_cast<float>(size.height), getLoadingTime(), opacity);
      frame->commandList.BeginRendering({.colorTarget = &frame->backBuffer, .clearColor = pk::LoadingScreen::GetBackgroundColor()});
      frame->commandList.EndRendering();
      uiRenderer.Render(drawList, frame->commandList, frame->backBuffer, frame->inFlightIndex);
      swapChain.EndFrame();
   };
   // The screen's background goes into the window before it is shown, and again after, in case
   // the system shows a window that has just appeared blank until it is next presented to.
   drawLoadingScreen(0.0f);
   window.Show();
   drawLoadingScreen(0.0f);

   // Until the scene is loaded, below, the window shows the background, without answering the
   // system: these take a moment, but less than the loading that follows.
   pk::SceneRenderer sceneRenderer(device, assets, swapChain);
   pk::AutoExposure autoExposure(device, swapChain.GetFramesInFlight());
   // After the mixer, so that it stops pulling sound from it first. A game without sound still
   // plays, as in the editor.
   std::unique_ptr<pk::AudioDevice> audioDevice;
   try {
      audioDevice = std::make_unique<pk::AudioDevice>(mixer);
      world.GetAudio().SetMixer(&mixer);
   } catch (const std::exception& e) {
      PKZL_LOG_WARN("Sound is unavailable: {}", e.what());
   }

   // Each scene is fully loaded before its first frame, so the game does not start with its models
   // popping in. The scene's own file, and the prefabs in it, are small, and read at once, by
   // loadScene. Throws, leaving the scene that was playing, if the scene cannot be loaded or read.
   const auto loadScene = [&](const pk::AssetId scene) {
      loadingStart = std::chrono::steady_clock::now();
      session.LoadScene(scene);
   };
   // The scene's meshes, materials and textures load in the background, while the loading screen
   // is drawn. The scene's time starts once they are all loaded and the screen has faded out.
   // Returns false if the window was closed meanwhile.
   //
   // What the last scene had on the GPU is released first, or every scene played would stay there.
   // A scene that is loaded again (a level restarted) uses the same assets, so they are kept. This
   // is called between frames, as it must be: ReleaseAssets waits for those in flight, but not for
   // one still being recorded.
   pk::AssetId rendererScene;
   const auto loadSceneAssets = [&](const pk::AssetId scene) {
      if (scene != rendererScene) {
         sceneRenderer.ReleaseAssets();
         rendererScene = scene;
      }
      sceneRenderer.RequestAssets(world.GetScene());
      sceneRenderer.RequestMaterials(pk::ListScriptMaterials(world.GetScene()));
      std::optional<float> fadeOutStart;
      while (!window.ShouldClose()) {
         pk::Window::PollEvents();
         const float time = getLoadingTime();
         if (!fadeOutStart && !sceneRenderer.ContinueLoadingAssets(s_LoadingUploadBudget) && time >= s_LoadingScreenMinimumTime) {
            fadeOutStart = time;
         }
         float opacity = std::min(time / s_LoadingScreenFadeTime, 1.0f);
         if (fadeOutStart) {
            const float fadeOut = (time - *fadeOutStart) / s_LoadingScreenFadeTime;
            if (fadeOut >= 1.0f) {
               break;
            }
            opacity = std::min(opacity, 1.0f - fadeOut);
         }
         // A minimised window has nothing to draw into, but loading goes on.
         if (!window.IsMinimized()) {
            drawLoadingScreen(opacity);
         }
      }
      if (window.ShouldClose()) {
         return false;
      }
      // Keys and buttons pressed while loading were not the game's.
      window.ConsumeInputFrame();
      world.ResumeInput();
      return true;
   };
   loadScene(settings.startupScene);
   if (!loadSceneAssets(settings.startupScene)) {
      device.WaitIdle();
      return;
   }
   PKZL_LOG_INFO("Playing '{}' from '{}'", files.name, pk::Filesystem::ToUtf8(files.settingsDirectory));

   // Whether the game had the window last frame: focused, and not minimised. When it gets it back,
   // the input resumes from what is held then, so a key released meanwhile is not still down, and
   // the cursor's jump is not a turn of the camera.
   bool wasActive = true;
   // Until the game sets another (see "Quality" in World.h).
   pk::RenderQuality renderQuality = pk::ChooseRenderQuality(device);
   pk::FrameRateCounter frameRateCounter(assets);
   // The game's UI with the counter over it, while the counter is shown: the UI renderer draws one
   // list a frame.
   pk::UiDrawList uiWithCounter;
   pk::Entity exposedCamera;
   bool isMissingCameraReported = false;
   auto lastFrameTime = std::chrono::steady_clock::now();
   while (!window.ShouldClose()) {
      PKZL_PROFILE_FRAME();
      pk::Window::PollEvents();

      if (window.IsMinimized()) {
         wasActive = false;
         pk::Window::WaitEvents();
         continue;
      }
      const bool isActive = window.IsFocused();
      if (isActive && !wasActive) {
         world.ResumeInput();
      }
      wasActive = isActive;

      // The UI is laid out in the framebuffer's pixels, and has the pointer, in the window's
      // screen coordinates, while the cursor is shown.
      pk::UiContext& ui = world.GetUi();
      const pk::FramebufferSize framebufferSize = window.GetFramebufferSize();
      const pk::WindowSize windowSize = window.GetSize();
      ui.SetViewSize(static_cast<float>(framebufferSize.width), static_cast<float>(framebufferSize.height));
      ui.SetViewport({.width = static_cast<float>(windowSize.width), .height = static_cast<float>(windowSize.height), .hasPointer = isActive && ui.IsCursorVisible()});

      const auto now = std::chrono::steady_clock::now();
      const float deltaTime = std::chrono::duration<float>(now - lastFrameTime).count();
      lastFrameTime = now;
      // Gameplay reads whether the window is full screen, and may change it, such as from a
      // settings menu (see "Full screen" in World.h); the window follows after the frame. The swap
      // chain takes the new size at its next frame.
      // The render quality works the same way.
      world.SetFullscreen(window.IsFullscreen());
      world.SetRenderQuality(renderQuality);
      pk::InputFrame input = window.ConsumeInputFrame();
      frameRateCounter.Update(input, deltaTime);
      world.Update(std::move(input), deltaTime);
      sceneRenderer.RequestMaterials(session.GetScriptSystem().GetCreatedMaterials());
      // The game ended itself (Application.Quit). The frame it asked from is not drawn: the window
      // is about to close.
      if (world.IsQuitRequested()) {
         PKZL_LOG_INFO("The game quit");
         break;
      }
      if (world.IsFullscreen() != window.IsFullscreen()) {
         window.SetFullscreen(world.IsFullscreen());
      }
      renderQuality = world.GetRenderQuality();
      // The game asked for another scene (Scene.Load). The frame it asked from is not drawn: the
      // loading screen replaces it. A scene that cannot be loaded leaves the game where it was.
      if (const pk::AssetId scene = world.GetRequestedScene(); !scene.IsNull()) {
         bool isLoaded = false;
         try {
            loadScene(scene);
            isLoaded = true;
         } catch (const std::exception& e) {
            PKZL_LOG_ERROR("The game asked for scene {}, which could not be loaded: {}", scene, e.what());
            world.RequestScene({});
         }
         if (isLoaded && !loadSceneAssets(scene)) {
            break;
         }
         exposedCamera = {};
         isMissingCameraReported = false;
         lastFrameTime = std::chrono::steady_clock::now();
         continue;
      }

      // The game's UI may have asked for the cursor this frame, or given it up.
      const pk::CursorMode cursorMode = ui.IsCursorVisible() || !isActive ? pk::CursorMode::Normal : pk::CursorMode::Captured;
      if (window.GetCursorMode() != cursorMode) {
         window.SetCursorMode(cursorMode);
         // Captured and shown cursors are measured differently, so the change is not a movement.
         world.ResumeInput();
      }

      const pk::RenderQualitySettings qualitySettings = pk::GetRenderQualitySettings(renderQuality);
      sceneRenderer.SetShadowMapSize(qualitySettings.shadowMapSize);
      sceneRenderer.SetTextureAnisotropy(qualitySettings.textureAnisotropy);
      auto frame = swapChain.BeginFrame();
      if (!frame) {
         continue;
      }
      const pk::Scene& scene = world.GetScene();
      const pk::Entity camera = world.GetCameras().GetActiveCamera(scene);
      if (!camera.IsNull()) {
         // A cut to another camera starts its exposure afresh rather than adapting from the last, and
         // its lights' shadows are there at once rather than fading in.
         const bool isCameraCut = camera != exposedCamera;
         if (isCameraCut) {
            autoExposure.Reset();
            exposedCamera = camera;
         }
         pk::SceneView view = pk::CreateSceneView(scene.Get<pk::Camera>(camera), scene.Get<pk::WorldTransform>(camera).Matrix);
         view.autoExposure = &autoExposure;
         view.isCameraCut = isCameraCut;
         pk::ApplyRenderQuality(qualitySettings, view);
         sceneRenderer.BeginFrame(scene, frame->commandList, frame->inFlightIndex);
         sceneRenderer.Render(scene, view, *frame);
      } else {
         if (!isMissingCameraReported) {
            PKZL_LOG_WARN("The scene has no active camera, so nothing of it is drawn. Add an entity with a Camera.");
            isMissingCameraReported = true;
         }
         frame->commandList.BeginRendering({.colorTarget = &frame->backBuffer, .clearColor = s_NoCameraColor});
         frame->commandList.EndRendering();
      }
      const pk::UiDrawList* uiDrawList = &ui.GetDrawList();
      if (frameRateCounter.IsVisible()) {
         uiWithCounter = *uiDrawList;
         frameRateCounter.Draw(uiWithCounter, static_cast<float>(framebufferSize.height));
         uiDrawList = &uiWithCounter;
      }
      uiRenderer.Render(*uiDrawList, frame->commandList, frame->backBuffer, frame->inFlightIndex);
      swapChain.EndFrame();
   }

   // Frames in flight may still be using GPU objects that the destructors release.
   device.WaitIdle();
}

}


namespace {

// A windowed program starts with no console, so its standard output goes nowhere. Started from a
// terminal, it takes that terminal's console for its standard output and error, so that the log
// shows there while a game is developed. The terminal does not wait for a windowed program, so its
// prompt comes back at once and the log prints after it. Output that was redirected, to a file or
// a pipe, is left where it was sent. Must run before logging starts, as the log's console sink
// takes the standard output handle when it is made.
//
// Returns whether standard output goes somewhere someone may read it: a terminal, or wherever it
// was redirected. If not, the game was started from the desktop.
bool
AttachParentConsole() {
#if defined(_WIN32)
   const HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
   if (output != nullptr && output != INVALID_HANDLE_VALUE) {
      return true;
   }
   if (!AttachConsole(ATTACH_PARENT_PROCESS)) {
      return false;
   }
   // The C runtime's streams too, for anything that writes to them rather than through the log.
   FILE* stream = nullptr;
   freopen_s(&stream, "CONOUT$", "w", stdout);
   freopen_s(&stream, "CONOUT$", "w", stderr);
   return true;
#else
   return true;
#endif
}


// Where the log is written: in the user's local application data, under the executable's name,
// which is the game's in a package. Empty, with logging to standard output alone, if that folder
// cannot be found.
std::filesystem::path
GetLogFilePath() {
   try {
      return pk::Filesystem::GetUserDataDirectory() / pk::Filesystem::GetExecutablePath().stem() / "Player.log";
   } catch (const std::exception&) {
      return {};
   }
}


// Tells the player why the game stopped, when it was started from the desktop, with no terminal
// to show the log in: on Windows, with a message box. Started from a terminal or a script, the log
// already says it there, and a box would only hold up a script until someone closed it.
void
ShowFatalError([[maybe_unused]] const std::string_view message, [[maybe_unused]] const std::filesystem::path& logFile) {
#if defined(_WIN32)
   std::string text = std::string(message);
   if (!logFile.empty()) {
      text += std::format("\n\nThe log is in {}", pk::Filesystem::ToUtf8(logFile));
   }
   const std::filesystem::path wideText = pk::Filesystem::FromUtf8(text);
   const std::filesystem::path wideTitle = pk::Filesystem::GetExecutablePath().stem();
   MessageBoxW(nullptr, wideText.c_str(), wideTitle.c_str(), MB_OK | MB_ICONERROR);
#endif
}

}


int
main(const int argc, char* argv[]) {
   const bool hasOutput = AttachParentConsole();
   const std::filesystem::path logFile = GetLogFilePath();
   pk::Log::Init({.file = logFile});

   int exitCode = 0;
   try {
      Run(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))));
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
      // After the log has it, and with the window already gone, so the box is not hidden behind it.
      if (!hasOutput) {
         ShowFatalError(e.what(), logFile);
      }
   }

   pk::Log::Shutdown();
   return exitCode;
}
