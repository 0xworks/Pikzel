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

#include <chrono>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelPlayer [project or game directory]";

// Shown where there is no camera to draw the scene from: dark, so that a game's UI still reads
// over it.
const pk::Color s_NoCameraColor = pk::Color::FromSrgb(0.05f, 0.05f, 0.06f);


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

   // As the project asks (see GameWindowSettings). A title left empty is the game's name.
   const pk::GameWindowSettings& windowSettings = settings.window;
   pk::Window window({
      .title = windowSettings.title.empty() ? files.name : windowSettings.title,
      .width = windowSettings.width,
      .height = windowSettings.height,
      .isFullscreen = windowSettings.isFullscreen,
   });
   pk::GraphicsDevice device;
   pk::SwapChain swapChain(device, window, {.depthFormat = pk::Format::D32Float});
   pk::SceneRenderer sceneRenderer(device, assets, swapChain);
   pk::UiRenderer uiRenderer(device, assets, swapChain.GetFormat(), swapChain.GetFramesInFlight());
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

   // Fully loaded before the first frame, so the game does not start with its models popping in.
   session.LoadScene(settings.startupScene);
   sceneRenderer.LoadAssets(world.GetScene());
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
      world.Update(window.ConsumeInputFrame(), deltaTime);
      // The game ended itself (Application.Quit). The frame it asked from is not drawn: the window
      // is about to close.
      if (world.IsQuitRequested()) {
         PKZL_LOG_INFO("The game quit");
         break;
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
