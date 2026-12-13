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
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Renderer/UiRenderer.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/World.h"
#include "Pikzel/UI/UiContext.h"
#include "PikzelPlayer/LoadingScreen.h"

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
   pk::GameSession session(assets, frameJobs, settings, files.scriptAssembly);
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
   // popping in. The scene's own file, and the prefabs in it, are small, and read at once; its
   // meshes, materials and textures load in the background meanwhile, while the loading screen is
   // drawn. The scene's time starts once they are all loaded and the screen has faded out. Returns
   // false if the window was closed meanwhile. Throws, leaving the scene that was playing, if the
   // scene cannot be loaded or read.
   const auto loadScene = [&](const pk::AssetId scene) {
      loadingStart = std::chrono::steady_clock::now();
      session.LoadScene(scene);
      sceneRenderer.RequestAssets(world.GetScene());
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
   if (!loadScene(settings.startupScene)) {
      device.WaitIdle();
      return;
   }
   PKZL_LOG_INFO("Playing '{}' from '{}'", files.name, pk::Filesystem::ToUtf8(files.settingsDirectory));

   // Whether the game had the window last frame: focused, and not minimised. When it gets it back,
   // the input resumes from what is held then, so a key released meanwhile is not still down, and
   // the cursor's jump is not a turn of the camera.
   bool wasActive = true;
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
      world.SetFullscreen(window.IsFullscreen());
      world.Update(window.ConsumeInputFrame(), deltaTime);
      // The game ended itself (Application.Quit). The frame it asked from is not drawn: the window
      // is about to close.
      if (world.IsQuitRequested()) {
         PKZL_LOG_INFO("The game quit");
         break;
      }
      if (world.IsFullscreen() != window.IsFullscreen()) {
         window.SetFullscreen(world.IsFullscreen());
      }
      // The game asked for another scene (Scene.Load). The frame it asked from is not drawn: the
      // loading screen replaces it. A scene that cannot be loaded leaves the game where it was.
      if (const pk::AssetId scene = world.GetRequestedScene(); !scene.IsNull()) {
         try {
            if (!loadScene(scene)) {
               break;
            }
         } catch (const std::exception& e) {
            PKZL_LOG_ERROR("The game asked for scene {}, which could not be loaded: {}", scene, e.what());
            world.RequestScene({});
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

      auto frame = swapChain.BeginFrame();
      if (!frame) {
         continue;
      }
      const pk::Scene& scene = world.GetScene();
      const pk::Entity camera = world.GetCameras().GetActiveCamera(scene);
      if (!camera.IsNull()) {
         // A cut to another camera starts its exposure afresh rather than adapting from the last.
         if (camera != exposedCamera) {
            autoExposure.Reset();
            exposedCamera = camera;
         }
         pk::SceneView view = pk::CreateSceneView(scene.Get<pk::Camera>(camera), scene.Get<pk::WorldTransform>(camera).Matrix);
         view.autoExposure = &autoExposure;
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
      uiRenderer.Render(ui.GetDrawList(), frame->commandList, frame->backBuffer, frame->inFlightIndex);
      swapChain.EndFrame();
   }

   // Frames in flight may still be using GPU objects that the destructors release.
   device.WaitIdle();
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      Run(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))));
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
