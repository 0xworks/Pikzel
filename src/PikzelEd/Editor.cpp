#include "PikzelEd/Editor.h"
#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Game/GameFiles.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Graph/GraphSerializer.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Platform/Process.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "Pikzel/UI/DefaultFont.h"
#include "PikzelAssetPipeline/SceneDependencies.h"
#include "PikzelEd/EntityCommandControls.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/FileChangeControls.h"
#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "PikzelEd/Panels/BoneMaskEditorPanel.h"
#include "PikzelEd/Panels/ClipViewerPanel.h"
#include "PikzelEd/Panels/CollisionLayersPanel.h"
#include "PikzelEd/Panels/ConsolePanel.h"
#include "PikzelEd/Panels/GraphPanel.h"
#include "PikzelEd/Panels/HierarchyPanel.h"
#include "PikzelEd/Panels/InputPanel.h"
#include "PikzelEd/Panels/MixerPanel.h"
#include "PikzelEd/Panels/AssetViewerPanel.h"
#include "PikzelEd/Panels/MaterialEditorPanel.h"
#include "PikzelEd/Panels/PrefabEditorPanel.h"
#include "PikzelEd/Panels/PropertiesPanel.h"
#include "PikzelEd/Panels/RagdollEditorPanel.h"
#include "PikzelEd/Panels/ScriptsPanel.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/SunLight.h"
#include "PikzelEd/TransformGizmo.h"
#include "PikzelEd/ViewportDebugLines.h"
#include "PikzelImGui/Branding.h"
#include "PikzelImGui/DuotoneIcons.h"
#include "PikzelImGui/Icons.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"
#include "PikzelImGui/Widgets.h"

// The dock builder, which lays out the default arrangement of panels, is part of ImGui's
// internal API: stable in practice, and the documented way to do this, but not covered by
// ImGui's compatibility promises.
#include <imgui_internal.h>
#include <imgui_stdlib.h>

#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <iterator>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The graphs the graph panel's New menu makes.
constexpr std::array s_NewGraphKinds = {
   NewGraphKind{.label = "Animation Graph", .kind = AnimationGraphKind},
};


// Adds the sky: a SkyLight with its defaults, a simple sky to go with the sun, which the
// user can give a panorama.
void
AddSky(Scene& scene) {
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"));
}


std::filesystem::path
ToAbsolute(const std::filesystem::path& path) {
   return std::filesystem::absolute(path).lexically_normal();
}


// Scenes are kept in the project's Assets folder. They refer to the project's assets by id, so
// a scene from anywhere else would refer to assets this project does not have, and neither the
// project's settings (the startup scene) nor its version control would see it.
void
CheckSceneIsInProject(const AssetDatabase& database, const std::filesystem::path& path) {
   if (!database.GetAssetsRelativePath(path)) {
      throw std::runtime_error(std::format("'{}' is not in this project. Scenes must be kept in the project's Assets folder, '{}'", Filesystem::ToUtf8(ToAbsolute(path)), Filesystem::ToUtf8(database.GetAssetsDirectory())));
   }
}

}


namespace {

// The height of the menu bar, which is the window's title bar too where the editor draws it (see
// CustomTitleBar.h): about as tall as other applications' title bars, and taller than ImGui's
// menu bar, which is the height of a frame.
float
GetMenuBarHeight() {
   return 32_lp;
}


// ImGui makes the main menu bar a frame tall, so the bar is made taller by the frame padding
// in effect when it begins.
ImVec2
GetMenuBarFramePadding() {
   return {ImGui::GetStyle().FramePadding.x, std::max(0.0f, std::floor(0.5f * (GetMenuBarHeight() - ImGui::GetFontSize())))};
}


// Begins one of the menus in the menu bar. ImGui places a menu's popup under the bar using the
// frame padding in effect as the menu begins, so the bar's own padding is put back for that, or
// the popup would leave a gap below the taller bar. What the menu holds has the usual padding.
bool
BeginMenuBarMenu(const char* label) {
   const ScopedStyle padding(ImGuiStyleVar_FramePadding, GetMenuBarFramePadding());
   return ImGui::BeginMenu(label);
}


TitleBarRect
ToTitleBarRect(const ImVec2 min, const ImVec2 max) {
   return {min.x, min.y, max.x, max.y};
}

}


template<typename Action>
void
Editor::TryFileAction(Action&& action) {
   try {
      action();
   } catch (const std::exception& e) {
      m_Toasts.Show(e.what(), ToastKind::Error);
   }
}


Editor::Editor(const EditorSettings& settings)
: m_Window({.title = "PikzelEd", .width = 1440, .height = 810, .isMaximized = true})
, m_TitleBar(m_Window)
, m_Device({.api = settings.api})
, m_SwapChain(m_Device, m_Window)
, m_ImGui(m_Window, m_Device, m_SwapChain, Filesystem::GetExecutableDirectory() / "PikzelEd.ini")
, m_FrameJobs({.name = "Frame worker", .threadCount = JobPool::GetFrameThreadCount()})
, m_BackgroundJobs({.name = "Background worker", .threadCount = 2})
// The components are registered in the body, before anything is compiled.
, m_AssetDatabase(settings.projectPath, MakeSceneDependencyReader(m_Components))
, m_ProjectSettings(LoadProjectSettings(m_AssetDatabase.GetProjectDirectory()))
, m_AssetManager({.directory = m_AssetDatabase.GetCompiledDirectory()}, m_BackgroundJobs)
, m_SceneRenderer(m_Device, m_AssetManager, {.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_SwapChain.GetFramesInFlight()})
, m_UiRenderer(m_Device, m_AssetManager, ViewportPanel::ColorFormat, m_SwapChain.GetFramesInFlight())
, m_ThumbnailCapture(m_Device, m_SceneRenderer, m_Toasts, m_AssetDatabase.GetProjectDirectory())
, m_ScriptProject(m_AssetDatabase.GetProjectDirectory())
, m_Services{.assetManager = m_AssetManager, .frameJobs = m_FrameJobs, .components = m_Components, .clipboard = m_Clipboard, .assetDatabase = m_AssetDatabase, .collisionLayers = m_ProjectSettings.collisionLayers, .scriptClasses = m_ScriptClasses, .scriptClassDescriptions = m_ScriptClassDescriptions}
, m_SceneDocument(m_Services, m_ProjectSettings.inputActions)
, m_Autosave(m_AssetDatabase.GetProjectDirectory())
, m_SceneAutosave(m_Autosave, SceneFileExtension)
, m_FileDialogs(m_Window) {
   AddPrimitiveAssets(m_AssetManager);
   // Without it the game's text is not drawn, but nothing else is wrong, so the editor goes on.
   try {
      AddDefaultFont(m_AssetManager);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("The UI's default font could not be loaded, so text without a font of its own will not be drawn: {}", e.what());
   }
   RegisterSceneComponents(m_Components);
   RegisterPhysicsComponents(m_Components);
   RegisterGameplayComponents(m_Components);
   RegisterAiComponents(m_Components);
   RegisterScriptComponents(m_Components);
   AddAiSystems(m_SceneDocument.world);
   AddGameplaySystems(m_SceneDocument.world);
   m_SceneDocument.world.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
   m_SceneDocument.world.SetFixedDeltaTime(1.0f / m_ProjectSettings.fixedUpdateRate);
   m_SceneDocument.world.GetAudio().SetMix(m_ProjectSettings.audioMix);
   try {
      m_AudioDevice = std::make_unique<AudioDevice>(m_Mixer);
      m_SceneDocument.world.GetAudio().SetMixer(&m_Mixer);
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Sound is unavailable: {}", e.what()), ToastKind::Warning);
   }
   // The graphs edited here are those the engine runs: animation graphs, so far. The scene
   // document previews its scene while it is edited, and simulates it only while playing.
   RegisterAnimationNodes(m_GraphNodes);

   auto viewport = std::make_unique<ViewportPanel>(m_Device, m_ImGui.GetRenderer(), m_SceneRenderer, m_SceneDocument.world.GetCameras(), m_SceneDocument.world.GetJiggle(), m_SwapChain.GetFramesInFlight());
   m_Viewport = viewport.get();
   m_Viewport->SetToasts(&m_Toasts);
   m_Panels.push_back(std::move(viewport));
   m_Panels.push_back(std::make_unique<HierarchyPanel>());
   m_Panels.push_back(std::make_unique<PropertiesPanel>(m_SceneDocument.world.GetAnimation(), [this](const std::string& className) {
      OpenScriptClass(className);
   }));
   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      m_ScenePanels.push_back(panel.get());
   }
   // Before compiling and loading, so the console shows what they log.
   m_Panels.push_back(std::make_unique<ConsolePanel>([this](const SourceLocation& location) {
      OpenInCodeEditor(location);
   }));
   // After the console, so that it shows why, if .NET cannot be started. Scripts run after the
   // engine's own gameplay, as a game's systems do.
   try {
      m_ScriptHost = std::make_unique<ScriptHost>();
      // The project's own saves, not a packaged copy's (see "Saves" in Game/GameFiles.h).
      m_ScriptHost->SetSaveDirectory(GetProjectSaveDirectory(m_AssetDatabase.GetProjectDirectory()));
      auto scriptSystem = std::make_unique<ScriptSystem>(*m_ScriptHost, m_Components, m_AssetManager);
      m_ScriptSystem = scriptSystem.get();
      m_SceneDocument.context.scriptSystem = m_ScriptSystem;
      m_SceneDocument.world.AddGameplaySystem(std::move(scriptSystem));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("C# scripting is unavailable: {}", e.what()), ToastKind::Error);
   }
   m_Panels.push_back(std::make_unique<InputPanel>(m_SceneDocument.world));
   m_Panels.push_back(std::make_unique<CollisionLayersPanel>([this](const CollisionLayers& layers) {
      SetCollisionLayers(layers);
   }));
   m_Panels.push_back(std::make_unique<MixerPanel>(m_SceneDocument.world.GetAudio(), m_Mixer, m_ProjectSettings.audioMix, [this](const AudioMix& mix, const bool isFinished) {
      SetAudioMix(mix, isFinished);
   }));
   // A saved graph is a changed source: compiling it reloads it into the scene.
   auto graphPanel = std::make_unique<GraphPanel>(m_GraphNodes, s_NewGraphKinds, m_AssetDatabase, m_SceneDocument.world.GetAnimation(), m_FileDialogs, m_Autosave, m_Toasts, [this] {
      CompileChangedAssets();
   });
   GraphPanel* graphs = graphPanel.get();
   m_GraphPanel = graphs;
   auto clipViewer = std::make_unique<ClipViewerPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_FrameJobs, m_AssetDatabase, m_SwapChain.GetFramesInFlight(), m_Toasts, [this](const AssetId source) {
      CompileAssets({&source, 1});
   });
   m_ClipViewer = clipViewer.get();
   // Applying in the material, ragdoll and bone mask editors writes a deleted file again, which only a
   // refresh finds.
   auto materialEditor = std::make_unique<MaterialEditorPanel>(
      m_Device,
      m_ImGui.GetRenderer(),
      m_AssetManager,
      m_AssetDatabase,
      m_SwapChain.GetFramesInFlight(),
      m_Toasts,
      [this](const AssetId source) {
         CompileChangedAssets();
         CompileAssets({&source, 1});
      }
   );
   m_MaterialEditor = materialEditor.get();
   auto ragdollEditor = std::make_unique<RagdollEditorPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_AssetDatabase, m_SceneDocument.world.GetAnimation(), m_SwapChain.GetFramesInFlight(), m_Toasts, [this](const AssetId source) {
      CompileChangedAssets();
      CompileAssets({&source, 1});
   });
   m_RagdollEditor = ragdollEditor.get();
   auto boneMaskEditor = std::make_unique<BoneMaskEditorPanel>(m_AssetDatabase, m_Toasts, [this](const AssetId source) {
      CompileChangedAssets();
      CompileAssets({&source, 1});
   });
   m_BoneMaskEditor = boneMaskEditor.get();
   m_AssetEditors = {m_ClipViewer, m_MaterialEditor, m_RagdollEditor, m_BoneMaskEditor};
   auto assetViewer = std::make_unique<AssetViewerPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_AssetDatabase, m_SwapChain.GetFramesInFlight());
   m_AssetViewer = assetViewer.get();
   // A saved prefab is a changed source: compiling it updates the scene's instances.
   auto prefabEditor = std::make_unique<PrefabEditorPanel>(
      m_Device,
      m_ImGui.GetRenderer(),
      m_Services,
      m_SwapChain.GetFramesInFlight(),
      m_Autosave,
      m_Toasts,
      PrefabEditorPanel::Callbacks{
         .onSaved = [this](const AssetId source) {
            CompileChangedAssets();
            CompileAssets({&source, 1});
         },
         .onEditScript = [this](const std::string& className) {
            OpenScriptClass(className);
         },
      }
   );
   m_PrefabEditor = prefabEditor.get();
   auto assetBrowser = std::make_unique<AssetBrowserPanel>(
      m_Device,
      m_ImGui.GetRenderer(),
      m_AssetManager,
      m_AssetDatabase,
      m_GraphNodes,
      s_NewGraphKinds,
      m_Components,
      m_SwapChain.GetFramesInFlight(),
      m_Toasts,
      AssetBrowserPanel::Callbacks{
         .onRefresh = [this] {
            CompileChangedAssets();
         },
         .onCompile = [this](const std::span<const AssetId> sources) {
            CompileAssets(sources);
         },
         .onOpenGraph = [graphs](const std::filesystem::path& path) {
            graphs->Open(path);
         },
         // Opened between frames (see RunFileAction), not while the panels are being drawn.
         .onOpenScene = [this](const std::filesystem::path& path) {
            m_SceneOpenRequest = path;
         },
         .onOpenClip = [this](const AssetId clip) {
            m_ClipViewer->Open(clip);
         },
         .onOpenMaterial = [this](const AssetId material) {
            m_MaterialEditor->Open(material);
         },
         .onOpenRagdoll = [this](const AssetId ragdoll) {
            m_RagdollEditor->Open(ragdoll);
         },
         .onOpenBoneMask = [this](const AssetId mask) {
            m_BoneMaskEditor->Open(mask);
         },
         .onOpenAsset = [this](const AssetId id, const AssetType type) {
            m_AssetViewer->Open(id, type);
         },
         .onRenamed = [this, graphs](const std::filesystem::path& from, const std::filesystem::path& to) {
            graphs->RenameFile(from, to);
            OnAssetFileRenamed(from, to);
         },
      }
   );
   m_AssetBrowser = assetBrowser.get();
   m_Panels.push_back(std::move(assetBrowser));
   m_Panels.push_back(std::move(graphPanel));
   m_Panels.push_back(std::move(clipViewer));
   m_Panels.push_back(std::move(materialEditor));
   m_Panels.push_back(std::move(ragdollEditor));
   m_Panels.push_back(std::move(boneMaskEditor));
   m_Panels.push_back(std::move(assetViewer));
   m_Panels.push_back(std::move(prefabEditor));
   auto scriptsPanel = std::make_unique<ScriptsPanel>(
      m_ScriptProject,
      ScriptsPanel::Callbacks{
         .onOpen = [this](const SourceLocation& location) {
            OpenInCodeEditor(location);
         },
         .onOpenProject = [this] {
            OpenScriptProject();
         },
         .onBuild = [this] {
            StartScriptBuild();
         },
         // A new script opens for editing. Watching the Scripts folder notices the new file, and
         // builds it, so that its class can be chosen.
         .onCreated = [this](const std::filesystem::path& path) {
            PKZL_LOG_INFO("Created script '{}'", Filesystem::ToUtf8(path));
            OpenInCodeEditor({.file = path});
         },
      }
   );
   m_ScriptsPanel = scriptsPanel.get();
   m_Panels.push_back(std::move(scriptsPanel));
   AddPanelSettingsHandler();
   AddCodeEditorSettingsHandler();
   AddViewportSettingsHandler();

   // Compiles whatever changed since the project was last open (everything, the first time,
   // or after Library has been deleted), before a scene needs it. The one compile the editor
   // waits for (see "Compiling assets" in Editor.h).
   PKZL_LOG_INFO("Opened project '{}'", Filesystem::ToUtf8(m_AssetDatabase.GetProjectDirectory()));
   if (!CompileAssetsAtStartup()) {
      // Closed while compiling: Run returns at once, and nothing else is worth starting.
      return;
   }
   StartScriptBuild();
   ConvertFormerStartupScene();

   // Failing to open what was asked for on the command line ends the program, rather than
   // leaving the user looking at an empty scene they might mistake for theirs. A startup
   // scene that fails to open (moved, renamed or broken) is only reported: ending the program
   // would leave no way to open the project and fix it.
   //
   // With no scene asked for, the scene being worked on when the editor last stopped without
   // closing normally comes first: it has the newest recovery file, and opening it recovers it
   // (see "Auto-save" in Editor.h). A scene since deleted is passed over.
   const std::vector<AssetId> sceneAutosaves = m_Autosave.Find(SceneFileExtension);
   const std::optional<AssetId> latestAutosave = settings.scenePath.empty() && !sceneAutosaves.empty() ? std::optional(sceneAutosaves.front()) : std::nullopt;
   const AssetSource* autosavedScene = latestAutosave && !latestAutosave->IsNull() ? m_AssetDatabase.FindSource(*latestAutosave) : nullptr;
   if (!settings.scenePath.empty()) {
      // A prefab opens in the prefab editor, beside a new scene.
      if (settings.scenePath.extension() == PrefabFileExtension) {
         NewScene();
      }
      OpenScene(settings.scenePath);
   } else if (latestAutosave && latestAutosave->IsNull()) {
      NewScene();
      RecoverAutosave();
   } else if (autosavedScene != nullptr) {
      try {
         OpenScene(m_AssetDatabase.GetAssetsDirectory() / autosavedScene->path);
      } catch (const std::exception& e) {
         m_Toasts.Show(std::format("The scene with unsaved changes could not be opened. {}", e.what()), ToastKind::Error);
         NewScene();
      }
   } else if (!m_ProjectSettings.startupScene.IsNull()) {
      try {
         const AssetSource* startupScene = m_AssetDatabase.FindSource(m_ProjectSettings.startupScene);
         if (startupScene == nullptr) {
            throw std::runtime_error(std::format("There is no scene with id {} in the project: it may have been deleted, or moved without its .meta file.", m_ProjectSettings.startupScene));
         }
         OpenScene(m_AssetDatabase.GetAssetsDirectory() / startupScene->path);
      } catch (const std::exception& e) {
         m_Toasts.Show(std::format("The project's startup scene could not be opened, so this is a new scene. {}", e.what()), ToastKind::Error);
         NewScene();
      }
   } else {
      NewScene();
   }
   RecoverOtherDocuments();

   // Exposed for the sun, as a photographer with an incident light meter would. Scenes lit by
   // their own lights may need the exposure adjusting in the viewport. Only a default: an
   // exposure saved from an earlier run replaces it (see AddViewportSettingsHandler).
   m_SavedViewportExposure.ev100 = ComputeMeteredEv100(SunIlluminance);
   m_Viewport->SetExposure(m_SavedViewportExposure);
}


Editor::~Editor() {
   // Frames in flight may still be using GPU objects that the members' destructors release.
   m_Device.WaitIdle();
   m_ThumbnailCapture.SavePending();
}


EditorExit
Editor::Run() {
   while (!m_ExitRequest) {
      // Each pass round the loop is a frame, minimised ones included (see docs/Profiling.md).
      PKZL_PROFILE_FRAME();
      Window::PollEvents();

      // Closing the window is File > Exit: with unsaved changes the window stays open, and is
      // brought back if minimised, to ask about them.
      if (m_Window.ShouldClose()) {
         m_Window.CancelClose();
         if (GetUnsavedDocuments(LeaveSceneRequest::Kind::Quit).empty()) {
            break;
         }
         RequestLeaveScene(LeaveSceneRequest::Kind::Quit);
         if (m_Window.IsMinimized()) {
            m_Window.Restore();
         }
      }

      // Sources may have been changed by other programs while the editor was in the
      // background. Checking only when it comes back keeps the check off every frame.
      const bool isFocused = m_Window.IsFocused();
      if (isFocused && !m_WasFocused) {
         ReloadProjectSettings();
         CompileChangedAssets();
         m_IsOutsideChangeQueued = true;
         m_IsFileCheckQueued = true;
      }
      m_WasFocused = isFocused;
      // Here, between frames, as a reload must be: no panel is drawing the database's sources,
      // and no script is running.
      UpdateAssetCompile();
      UpdateOpenFiles();
      UpdateScripts();
      UpdatePackaging();
      UpdateAutosave();

      if (m_Window.IsMinimized()) {
         if (m_SceneDocument.context.isInputCaptured) {
            ReleaseInput();
         }
         // Not indefinitely: the compiles, script builds and packaging that go on in the
         // background send no events as they finish, and are looked at above.
         Window::WaitEvents(s_MinimizedUpdateInterval);
         continue;
      }

      // Read every frame, even when the game is not given it, so that presses made while the
      // editor has the input do not reach the game later.
      InputFrame windowInput = m_Window.ConsumeInputFrame();

      // Alt+M gives the input back to the editor, and Alt+C switches cameras (see DrawMenuBar).
      // Alt combinations rather than single keys such as Escape or F8, which a game may well want.
      const bool isAltDown = windowInput.keysDown[static_cast<size_t>(Key::LeftAlt)] || windowInput.keysDown[static_cast<size_t>(Key::RightAlt)];
      const bool isReleasePressed = isAltDown && windowInput.keysPressed[static_cast<size_t>(Key::M)];
      // Looking around with the editor camera, a click selects, as it does while editing.
      m_Viewport->SetCapturesOnClick(IsPlaying() && !m_SceneDocument.world.IsPaused() && !m_SceneDocument.context.isInputCaptured && m_Viewport->IsGameCameraEnabled());
      m_ImGui.BeginFrame();
      DrawUi();
      UpdateTitle();
      UpdateInputCapture(isReleasePressed, windowInput);
      // With Alt held, C and M belong to the editor, so the game does not also act on them.
      // Alt itself, and C and M on their own, still reach the game.
      if (isAltDown) {
         for (const Key key : {Key::C, Key::M}) {
            windowInput.keysDown[static_cast<size_t>(key)] = false;
            windowInput.keysPressed[static_cast<size_t>(key)] = false;
         }
      }

      const auto now = std::chrono::steady_clock::now();
      const float deltaTime = std::chrono::duration<float>(now - m_LastFrameTime).count();
      m_LastFrameTime = now;
      // After the UI, which decides who has the input this frame.
      UpdateScene(RouteGameInput(std::move(windowInput)), deltaTime);
      // The game ended itself (Application.Quit). In the editor that ends play, as Stop does,
      // rather than the editor: a game's Quit button is tested without losing the session.
      if (IsPlaying() && m_SceneDocument.world.IsQuitRequested()) {
         Stop();
         m_Toasts.Show("The game quit, so play has stopped.", ToastKind::Info);
      }
      if (IsPlaying() && !m_SceneDocument.world.GetRequestedScene().IsNull()) {
         LoadRequestedPlayScene();
      }
      m_PrefabEditor->Update(std::min(deltaTime, World::MaxDeltaTime));
      m_MaterialEditor->StopEditingIfClosed();

      auto frame = m_SwapChain.BeginFrame();
      if (!frame) {
         m_ImGui.EndFrame();
         continue;
      }
      std::vector<DebugLine> debugLines;
      AddViewportDebugLines(*m_Viewport, m_SceneDocument.world, m_ScriptSystem, debugLines);
      const ViewportGameUi gameUi = {.renderer = m_UiRenderer, .drawList = m_SceneDocument.world.GetUi().GetDrawList()};
      m_Viewport->RenderScene(m_SceneDocument.world.GetScene(), debugLines, frame->commandList, frame->inFlightIndex, &gameUi);
      m_ThumbnailCapture.Render(m_SceneDocument.world.GetScene(), m_Viewport->GetStillView(m_SceneDocument.world.GetScene()), frame->commandList, frame->inFlightIndex);
      for (const std::unique_ptr<Panel>& panel : m_Panels) {
         panel->Render(frame->commandList, frame->inFlightIndex);
      }
      m_ImGui.Render(*frame);
      m_SwapChain.EndFrame();
   }
   // Leaving normally: whatever was unsaved has been saved or discarded by now, as the user chose.
   // Only leaving by an exception, or a crash, keeps the recovery files.
   RemoveAutosave();
   m_PrefabEditor->RemoveAutosave();
   m_GraphPanel->RemoveAutosaves();
   return m_ExitRequest.value_or(EditorExit::Quit);
}


void
Editor::NewScene() {
   Scene scene;
   // From high in the sky and to one side.
   AddSun(scene, rtm::vector_set(-0.4f, -0.8f, -0.45f));
   AddSky(scene);
   SetScene(std::move(scene), {});
}


void
Editor::OpenScene(const std::filesystem::path& path) {
   CheckSceneIsInProject(m_AssetDatabase, path);
   if (path.extension() == PrefabFileExtension) {
      m_PrefabEditor->Open(m_AssetDatabase.ReadOrCreateSourceId(ToAbsolute(path)));
      return;
   }
   DocumentFile file;
   Scene scene = LoadSceneFile(file, ToAbsolute(path), m_Components);
   SetScene(std::move(scene), ToAbsolute(path));
   m_SceneDocument.file = std::move(file);
   PKZL_LOG_INFO("Opened scene '{}' ({} entities)", Filesystem::ToUtf8(m_SceneDocument.path), m_SceneDocument.world.GetScene().GetEntityCount());
   // The scene is open by now, so a .meta that cannot be read only leaves it without an id: it
   // cannot become the startup scene until that is fixed.
   TryFileAction([&] {
      m_SceneDocument.sourceId = m_AssetDatabase.ReadOrCreateSourceId(m_SceneDocument.path);
   });
   RecoverAutosave();
}


void
Editor::SaveScene(const std::filesystem::path& path) {
   CheckSceneIsInProject(m_AssetDatabase, path);
   const std::filesystem::path absolutePath = ToAbsolute(path);
   // Prefabs are saved by the prefab editor (see PrefabEditorPanel).
   if (absolutePath.extension() == PrefabFileExtension) {
      throw std::runtime_error("A scene cannot be saved as a prefab. To make a prefab, use Create Prefab on an entity's menu in the hierarchy.");
   }
   // What each instance has changed is found now, against the prefab it follows, so that it is
   // saved with the scene.
   if (const std::size_t failedCount = RecordAllPrefabOverrides(); failedCount > 0) {
      m_Toasts.Show(std::format("The latest changes to {} prefab instance{} could not be recorded with the scene: see the console.", failedCount, failedCount == 1 ? "" : "s"), ToastKind::Error);
   }
   m_SceneDocument.file.Write(absolutePath, SerializeScene(m_SceneDocument.world.GetScene(), m_Components, absolutePath.parent_path()));
   m_SceneDocument.path = absolutePath;
   m_SceneDocument.history.MarkSaved();
   RemoveAutosave();
   UpdateTitle();
   PKZL_LOG_INFO("Saved scene to '{}'", Filesystem::ToUtf8(m_SceneDocument.path));

   // The scene has been saved by now, so failing to give it an id, or to record it as the startup
   // scene, is reported but does not fail the save.
   m_SceneDocument.sourceId = {};
   TryFileAction([&] {
      m_SceneDocument.sourceId = m_AssetDatabase.ReadOrCreateSourceId(m_SceneDocument.path);
   });
   if (m_SceneDocument.sourceId.IsNull()) {
      return;
   }
   // A saved scene is a changed source. Asked for by id as well as by a refresh, so that it is
   // compiled again even if a compile running now read it before it was saved, and stamped it
   // after; a scene saved for the first time is found by the refresh.
   CompileChangedAssets();
   CompileAssets({&m_SceneDocument.sourceId, 1});

   // A project's first scene is almost always the one it should open with. Later scenes
   // become the startup scene only when the user says so, from the File menu.
   if (m_ProjectSettings.startupScene.IsNull()) {
      TryFileAction([&] {
         SetStartupScene(m_SceneDocument.sourceId);
      });
   }
}


// The file is checked as if there were edits, so that it is not loaded here if there are none: a
// checkout may have changed prefabs too, which must be compiled first (see UpdateOpenFiles).
void
Editor::SaveOpenScene() {
   std::optional<Scene> loaded;
   const FileChange change = m_SceneDocument.CheckFile(true, loaded);
   if (change != FileChange::Conflict && change != FileChange::Unreadable) {
      SaveScene(m_SceneDocument.path);
      return;
   }
   if (change == FileChange::Conflict && !IsSceneModified()) {
      m_IsFileCheckQueued = true;
      return;
   }
   m_IsAskingAboutSceneFile = true;
   m_IsSceneFileQuestionRequested = true;
}


// Scenes are usually kept in the project's Assets folder, alongside what they use.
void
Editor::SaveSceneAs() {
   static constexpr std::array filters = {FileFilter{.name = "Pikzel scene", .extensions = "pkscene"}};
   const std::filesystem::path directory = m_SceneDocument.path.empty() ? m_AssetDatabase.GetAssetsDirectory() : m_SceneDocument.path.parent_path();
   const std::string name = m_SceneDocument.path.empty() ? std::string("Untitled") : Filesystem::ToUtf8(m_SceneDocument.path.stem());
   if (auto path = m_FileDialogs.Save(filters, directory, name)) {
      // Not every platform's dialog adds the extension of the chosen filter.
      if (!path->has_extension()) {
         *path += SceneFileExtension;
      }
      SaveScene(*path);
   }
}


bool
Editor::IsSceneModified() const {
   return !(IsPlaying() ? m_EditHistory : m_SceneDocument.history).IsSaved() || m_SceneDocument.file.GetChange() == FileChange::Missing;
}


// Graphs and the prefab editor's prefab are documents of their own, which stay open when the
// scene is replaced, so only closing the editor would lose them. So do the assets being edited in
// the other asset editors, whose edits are saved by applying them, and import settings being edited
// in the asset browser. They are listed with the editor
// they are open in, since their names alone may not say what they are.
std::vector<std::string>
Editor::GetUnsavedDocuments(const LeaveSceneRequest::Kind kind) const {
   std::vector<std::string> names;
   if (IsSceneModified()) {
      names.push_back(m_SceneDocument.GetName());
   }
   if (kind == LeaveSceneRequest::Kind::CloseProject || kind == LeaveSceneRequest::Kind::Quit) {
      if (m_PrefabEditor->IsModified()) {
         names.push_back(m_PrefabEditor->GetPrefabName());
      }
      std::ranges::move(m_GraphPanel->GetUnsavedNames(), std::back_inserter(names));
      for (const AssetEditorPanel* editor : m_AssetEditors) {
         if (editor->HasUnappliedEdits()) {
            names.push_back(std::format("{} ({})", editor->GetAssetName(), editor->GetName()));
         }
      }
      if (m_AssetBrowser->HasUnappliedSettings()) {
         names.push_back(std::format("{} (Import Settings)", m_AssetBrowser->GetEditedSettingsName()));
      }
   }
   return names;
}


void
Editor::RequestLeaveScene(const LeaveSceneRequest::Kind kind, std::filesystem::path path) {
   if (m_LeaveSceneRequest) {
      return;
   }
   m_LeaveSceneRequest = LeaveSceneRequest{
      .kind = kind,
      .path = std::move(path),
      .answer = GetUnsavedDocuments(kind).empty() ? LeaveSceneRequest::Answer::Discard : LeaveSceneRequest::Answer::Waiting,
   };
}


// Shown while a leave request waits for an answer. The answer is acted on with the file actions
// at the next frame (see RunLeaveSceneRequest), since saving may need a file dialog. One answer
// covers every document listed: asking about each in turn would be slower, and rarely wanted.
void
Editor::DrawUnsavedChangesPopup() {
   static constexpr const char* popup = "Unsaved Changes";
   const bool isWaiting = m_LeaveSceneRequest && m_LeaveSceneRequest->answer == LeaveSceneRequest::Answer::Waiting;
   if (isWaiting && !ImGui::IsPopupOpen(popup)) {
      ImGui::OpenPopup(popup);
   }
   if (!ImGui::BeginPopupModal(popup, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
      return;
   }
   const std::vector<std::string> names = m_LeaveSceneRequest ? GetUnsavedDocuments(m_LeaveSceneRequest->kind) : std::vector<std::string>();
   if (names.size() == 1) {
      ImGui::TextUnformatted(std::format("'{}' has changes that have not been saved.", names.front()).c_str());
   } else {
      ImGui::TextUnformatted("These have changes that have not been saved:");
      for (const std::string& name : names) {
         ImGui::BulletText("%s", name.c_str());
      }
   }
   if (IsPlaying() && IsSceneModified()) {
      ImGui::TextUnformatted("Saving stops play first, and saves the scene as it was before play.");
   }
   ImGui::Spacing();
   const auto answer = [this](const LeaveSceneRequest::Answer answer) {
      if (m_LeaveSceneRequest) {
         m_LeaveSceneRequest->answer = answer;
      }
      ImGui::CloseCurrentPopup();
   };
   if (ImGui::Button("Save")) {
      answer(LeaveSceneRequest::Answer::Save);
   }
   ImGui::SameLine();
   if (ImGui::Button("Discard")) {
      answer(LeaveSceneRequest::Answer::Discard);
   }
   ImGui::SameLine();
   if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
      m_LeaveSceneRequest.reset();
      ImGui::CloseCurrentPopup();
   }
   ImGui::EndPopup();
}


void
Editor::RunLeaveSceneRequest() {
   if (!m_LeaveSceneRequest || m_LeaveSceneRequest->answer == LeaveSceneRequest::Answer::Waiting) {
      return;
   }
   const LeaveSceneRequest request = *std::exchange(m_LeaveSceneRequest, std::nullopt);
   if (request.answer == LeaveSceneRequest::Answer::Save) {
      if (IsSceneModified()) {
         // The scene being played is not the one being edited (see the File menu's Save).
         Stop();
         TryFileAction([&] {
            if (m_SceneDocument.path.empty()) {
               SaveSceneAs();
            } else {
               SaveOpenScene();
            }
         });
      }
      if (request.kind == LeaveSceneRequest::Kind::CloseProject || request.kind == LeaveSceneRequest::Kind::Quit) {
         if (m_PrefabEditor->IsModified()) {
            m_PrefabEditor->Save();
         }
         m_GraphPanel->SaveAll();
         for (AssetEditorPanel* editor : m_AssetEditors) {
            editor->Apply();
         }
         m_AssetBrowser->ApplySettings();
      }
      // Failures have been reported. A cancelled dialog has not, as the user knows.
      if (const std::vector<std::string> unsaved = GetUnsavedDocuments(request.kind); !unsaved.empty()) {
         m_Toasts.Show(std::format("Not saved, so left open: {}", unsaved), ToastKind::Warning);
         return;
      }
   }
   switch (request.kind) {
      case LeaveSceneRequest::Kind::NewScene:
         NewScene();
         break;
      case LeaveSceneRequest::Kind::OpenScene:
         TryFileAction([&] {
            OpenScene(request.path);
         });
         break;
      case LeaveSceneRequest::Kind::CloseProject:
         m_ExitRequest = EditorExit::CloseProject;
         break;
      case LeaveSceneRequest::Kind::Quit:
         m_ExitRequest = EditorExit::Quit;
         break;
   }
}


// Checked on a timer rather than after every edit: a drag of the gizmo is many changes a second,
// and the recovery files only have to be recent, not current. Each document writes its own (see
// AutosaveCopy), only if it changed since the last one.
void
Editor::UpdateAutosave() {
   const auto now = std::chrono::steady_clock::now();
   if (now - m_LastAutosave < s_AutosaveInterval || IsEditUnderWay()) {
      return;
   }
   m_LastAutosave = now;
   // While playing, the scene is not the one being edited; Stop restores it, and the next check
   // after that writes it. The prefab editor and graphs are edited as usual meanwhile.
   if (!IsPlaying()) {
      AutosaveScene();
   }
   m_PrefabEditor->UpdateAutosave();
   m_GraphPanel->UpdateAutosave();
}


void
Editor::AutosaveScene() {
   if (!IsSceneModified()) {
      // Undone back to what was saved: there is nothing to recover.
      RemoveAutosave();
      return;
   }
   // A saved scene whose .meta could not be read has no id to name its copy by.
   const AssetId sceneId = m_SceneDocument.sourceId;
   if (!m_SceneDocument.path.empty() && sceneId.IsNull()) {
      return;
   }
   try {
      // As when saving: what instances have changed is saved with them, or recovering would
      // update them back to their prefabs.
      RecordAllPrefabOverrides();
      m_SceneAutosave.Write(sceneId, SerializeScene(m_SceneDocument.world.GetScene(), m_Components, GetSceneBaseDirectory()));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The scene could not be auto-saved. {}", e.what()), ToastKind::Warning);
   }
}


void
Editor::RemoveAutosave() {
   m_SceneAutosave.Remove();
}


// Recovered as a step on top of the scene as it was opened, rather than in its place: the step
// has the file's contents as its before, so undoing it is reverting to the file, without a prompt
// asking whether to recover. The scene's history is at that step, and saved at the one before, so
// the scene counts as having unsaved changes, as it does.
void
Editor::RecoverAutosave() {
   const AssetId sceneId = m_SceneDocument.sourceId;
   if (!m_SceneDocument.path.empty() && sceneId.IsNull()) {
      return;
   }
   const std::string name = m_SceneDocument.GetName();
   try {
      std::optional<std::string> text = m_SceneAutosave.Read(sceneId, m_SceneDocument.path);
      if (!text) {
         return;
      }
      Scene recovered = DeserializeScene(*text, m_Components, GetSceneBaseDirectory());
      UpdateLoadedPrefabInstances(recovered);
      ReplaceSceneContents(recovered, "Recover Unsaved Changes");
      m_SceneAutosave.Adopt(sceneId, std::move(*text));
      m_Toasts.Show(std::format("Recovered unsaved changes to '{}'. Undo (Ctrl+Z) goes back to {}.", name, m_SceneDocument.path.empty() ? "a new scene" : "the scene as it was saved"));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("Unsaved changes to '{}' could not be recovered. {} The auto-saved copy is '{}'.", name, e.what(), Filesystem::ToUtf8(m_SceneAutosave.GetPath(sceneId))), ToastKind::Error);
   }
}


void
Editor::ReplaceSceneContents(const Scene& contents, std::string description) {
   m_SceneDocument.ReplaceContents(contents, std::move(description));
   m_SceneRenderer.LoadAssets(m_SceneDocument.world.GetScene());
   UpdateTitle();
}


// A step rather than reopening the file, so that a revert chosen by mistake can be undone, which
// is why it needs no prompt.
void
Editor::RevertScene() {
   if (m_SceneDocument.path.empty()) {
      return;
   }
   ReplaceSceneFromFile(LoadSceneFile(m_SceneDocument.file, m_SceneDocument.path, m_Components), "Revert Scene");
   m_Toasts.Show(std::format("Reverted '{}' to its file. Undo (Ctrl+Z) brings the changes back.", m_SceneDocument.GetName()));
}


void
Editor::ReplaceSceneFromFile(Scene loaded, std::string description) {
   UpdateLoadedPrefabInstances(loaded);
   ReplaceSceneContents(loaded, std::move(description));
   m_SceneDocument.history.MarkSaved();
   RemoveAutosave();
   UpdateTitle();
}


// Only what is new is told, as in GraphPanel::CheckFiles.
FileChange
Editor::CheckSceneFile() {
   if (IsPlaying() || m_SceneDocument.path.empty()) {
      return FileChange::None;
   }
   // The source is found by id, so a scene moved with its .meta is followed.
   if (const AssetSource* source = m_SceneDocument.sourceId.IsNull() ? nullptr : m_AssetDatabase.FindSource(m_SceneDocument.sourceId)) {
      m_SceneDocument.path = m_AssetDatabase.GetAssetsDirectory() / source->path;
   }
   const FileChange previous = m_SceneDocument.file.GetChange();
   std::optional<Scene> loaded;
   // An edit still under way is not in the history yet.
   const bool hasUnsavedEdits = !m_SceneDocument.history.IsSaved() || IsEditUnderWay();
   const FileChange change = m_SceneDocument.CheckFile(hasUnsavedEdits, loaded);
   if (change == FileChange::Reload) {
      // The file's instances are as their prefabs now are, which may not be the versions held.
      m_SceneDocument.prefabs.Clear();
      ReplaceSceneFromFile(std::move(*loaded), "Reload File");
   }
   if (change != previous) {
      const std::string name = m_SceneDocument.GetName();
      ShowFileChangeToast(m_Toasts, change, "scene", {&name, 1});
      // Now older than the file, the recovery file would be ignored, so it is written again (see
      // GraphPanel::CheckFiles).
      if (hasUnsavedEdits && (change == FileChange::Conflict || change == FileChange::Unreadable)) {
         RemoveAutosave();
         AutosaveScene();
      }
   }
   return change;
}


void
Editor::DrawSceneFileQuestion() {
   if (!m_IsAskingAboutSceneFile) {
      return;
   }
   const FileChangeAnswer answer = DrawFileChangePopup(m_IsSceneFileQuestionRequested, m_SceneDocument.GetName(), m_SceneDocument.file);
   if (answer == FileChangeAnswer::None) {
      return;
   }
   m_IsAskingAboutSceneFile = false;
   TryFileAction([&] {
      if (answer == FileChangeAnswer::Overwrite) {
         SaveScene(m_SceneDocument.path);
      } else if (answer == FileChangeAnswer::Load) {
         ReplaceSceneFromFile(LoadSceneFile(m_SceneDocument.file, m_SceneDocument.path, m_Components), "Reload File");
      }
   });
}


// The prefab editor holds one prefab, so it opens the one changed last; any others are recovered
// when they are opened. Every graph with changes opens, each in a tab of its own. An untitled
// graph has no copy (see GraphPanel), and a source since deleted is passed over.
void
Editor::RecoverOtherDocuments() {
   for (const AssetId prefab : m_Autosave.Find(PrefabFileExtension)) {
      if (!prefab.IsNull() && m_AssetDatabase.FindSource(prefab) != nullptr) {
         m_PrefabEditor->Open(prefab);
         break;
      }
   }
   for (const AssetId graph : m_Autosave.Find(GraphFileExtension)) {
      if (const AssetSource* source = graph.IsNull() ? nullptr : m_AssetDatabase.FindSource(graph)) {
         m_GraphPanel->Open(m_AssetDatabase.GetAssetsDirectory() / source->path);
      }
   }
}


std::filesystem::path
Editor::GetSceneBaseDirectory() const {
   return m_SceneDocument.path.empty() ? m_AssetDatabase.GetAssetsDirectory() : m_SceneDocument.path.parent_path();
}


void
Editor::SetStartupScene(const AssetId sceneId) {
   ProjectSettings settings = m_ProjectSettings;
   settings.startupScene = sceneId;
   settings.formerStartupScene.clear();
   // Changed only once saved, so the editor never shows a setting the file does not have.
   SaveProjectSettings(m_AssetDatabase.GetProjectDirectory(), settings);
   m_ProjectSettings = std::move(settings);
   if (m_ProjectSettings.startupScene.IsNull()) {
      PKZL_LOG_INFO("The project has no startup scene");
   } else if (const AssetSource* source = m_AssetDatabase.FindSource(sceneId)) {
      PKZL_LOG_INFO("The project's startup scene is now '{}'", Filesystem::ToUtf8(source->path.generic_u8string()));
   } else {
      // A scene saved for the first time, which the database finds at its next refresh.
      PKZL_LOG_INFO("The project's startup scene is now '{}'", Filesystem::ToUtf8(m_SceneDocument.path.filename()));
   }
}


// After the startup compile, whose refresh has given every scene a .meta file, and so an id.
void
Editor::ConvertFormerStartupScene() {
   if (m_ProjectSettings.formerStartupScene.empty()) {
      return;
   }
   const AssetSource* scene = m_AssetDatabase.FindSource(m_ProjectSettings.formerStartupScene);
   if (scene == nullptr) {
      m_Toasts.Show(std::format("The project's startup scene '{}' is not in the project, so it has none. Choose one from the File menu.", Filesystem::ToUtf8(m_ProjectSettings.formerStartupScene.generic_u8string())), ToastKind::Warning);
      m_ProjectSettings.formerStartupScene.clear();
      return;
   }
   TryFileAction([&] {
      SetStartupScene(scene->id);
   });
}


bool
Editor::IsStartupScene() const {
   return !m_SceneDocument.sourceId.IsNull() && m_SceneDocument.sourceId == m_ProjectSettings.startupScene;
}


// Compared as written, since the file has already moved (see GraphPanel::RenameFile).
void
Editor::OnAssetFileRenamed(const std::filesystem::path& from, const std::filesystem::path& to) {
   const auto reparent = [&](const std::filesystem::path& path) -> std::optional<std::filesystem::path> {
      const std::filesystem::path relative = path.lexically_normal().lexically_relative(from.lexically_normal());
      if (relative.empty() || *relative.begin() == "..") {
         return std::nullopt;
      }
      return relative == "." ? to : to / relative;
   };
   // The scene keeps its id, which moved with it in its .meta, and so does the startup scene.
   if (const std::optional<std::filesystem::path> scenePath = m_SceneDocument.path.empty() ? std::nullopt : reparent(m_SceneDocument.path)) {
      m_SceneDocument.path = *scenePath;
      UpdateTitle();
   }
}


void
Editor::SetScene(Scene scene, std::filesystem::path path) {
   // A scene being played is replaced along with the rest: there is nothing left to stop.
   DiscardPlay();
   // The user has saved or discarded the old scene's changes by now (see RequestLeaveScene).
   RemoveAutosave();

   // Assets the old scene used and the new one does not are released, rather than kept
   // loaded for the rest of the session. Loading waits for everything the scene uses, so it
   // can be framed by the bounds of its meshes. The world does the same for its animation
   // assets, and poses the new scene.
   m_SceneRenderer.ReleaseAssets();
   // The prefabs the scene's instances follow are loaded afresh for the new scene.
   m_SceneDocument.prefabs.Clear();
   m_PendingPrefabUpdates.clear();
   UpdateLoadedPrefabInstances(scene);
   m_SceneDocument.Replace(std::move(scene), std::move(path));
   m_SceneRenderer.LoadAssets(m_SceneDocument.world.GetScene());
   if (const std::optional<BoundingBox> bounds = m_SceneRenderer.ComputeBounds(m_SceneDocument.world.GetScene())) {
      m_Viewport->FrameBounds(*bounds);
   }
   UpdateTitle();
}


void
Editor::ReloadProjectSettings() {
   try {
      m_ProjectSettings = LoadProjectSettings(m_AssetDatabase.GetProjectDirectory());
      m_SceneDocument.world.SetInputActions(m_ProjectSettings.inputActions);
      m_SceneDocument.world.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
      m_SceneDocument.world.SetFixedDeltaTime(1.0f / m_ProjectSettings.fixedUpdateRate);
      m_SceneDocument.world.GetAudio().SetMix(m_ProjectSettings.audioMix);
      m_PrefabEditor->SetCollisionLayers(m_ProjectSettings.collisionLayers);
      m_SettingsProblem.clear();
   } catch (const std::exception& e) {
      // Read every time the window regains the focus, so the same problem is not shown again.
      if (m_SettingsProblem != e.what()) {
         m_SettingsProblem = e.what();
         m_Toasts.Show(std::format("{} The settings loaded before are still in use.", m_SettingsProblem), ToastKind::Error);
      }
   }
}


void
Editor::SetCollisionLayers(const CollisionLayers& layers) {
   ProjectSettings settings = m_ProjectSettings;
   settings.collisionLayers = layers;
   // Changed only once saved, as for the startup scene, so the editor never shows layers the
   // file does not have. A scene being played picks them up at once: bodies whose filters change
   // are rebuilt.
   try {
      SaveProjectSettings(m_AssetDatabase.GetProjectDirectory(), settings);
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The collision layers were not saved: {}", e.what()), ToastKind::Error);
      return;
   }
   m_ProjectSettings = std::move(settings);
   m_SceneDocument.world.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
   m_PrefabEditor->SetCollisionLayers(m_ProjectSettings.collisionLayers);
}


void
Editor::SetAudioMix(const AudioMix& mix, const bool isFinished) {
   // Used while it is dragged, to be heard, so unlike the collision layers it changes before it is
   // saved. If saving fails, the mix stays for this session, and is saved with the next change.
   m_ProjectSettings.audioMix = mix;
   m_SceneDocument.world.GetAudio().SetMix(mix);
   if (!isFinished) {
      return;
   }
   try {
      SaveProjectSettings(m_AssetDatabase.GetProjectDirectory(), m_ProjectSettings);
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The audio mix was not saved: {}", e.what()), ToastKind::Error);
   }
}


void
Editor::StartScriptBuild() {
   ScriptBuilder& builder = m_ScriptProject.GetBuilder();
   if (m_ScriptHost && builder.HasScripts() && !builder.IsBuilding() && !m_PackageJob.IsRunning()) {
      builder.StartBuild();
   }
}


void
Editor::UpdateScripts() {
   PKZL_PROFILE_FUNCTION();
   if (!m_ScriptHost) {
      return;
   }
   ScriptBuilder& builder = m_ScriptProject.GetBuilder();
   if (std::optional<ScriptBuildResult> result = builder.TakeResult()) {
      FinishScriptBuild(*result);
   }
   // A change saved during a build is built once that build has been dealt with, and one saved
   // while the game is packaged once that is done, as the two builds would share files.
   if (!builder.IsBuilding() && !m_PackageJob.IsRunning() && builder.PollForChanges()) {
      builder.StartBuild();
   }
}


void
Editor::FinishScriptBuild(const ScriptBuildResult& result) {
   LogScriptBuildResult(result);
   m_HasScriptBuildFailed = !result.isSuccess;
   // The errors, and a summary, are in the console already.
   if (!result.isSuccess) {
      const std::size_t errorCount = result.errors.size();
      const std::string errors = errorCount == 0 ? std::string() : std::format(": {} error{}", errorCount, errorCount == 1 ? "" : "s");
      m_Toasts.Show(std::format("The scripts failed to build{}. See the console.", errors), ToastKind::Error, false);
   }
   if (result.isSuccess) {
      const std::optional<ScriptLoadResult> load = m_ScriptSystem->ReloadScripts(result.assemblyPath);
      if (load) {
         m_AreScriptsLoaded = true;
         m_ScriptClasses = m_ScriptHost->GetScriptClasses();
         m_ScriptClassDescriptions = m_ScriptHost->GetScriptClassDescriptions();
         if (IsPlaying()) {
            const bool isClean = load->missingCount == 0 && load->failedCount == 0;
            m_Toasts.Show(std::format("Reloaded scripts while playing: {} carried over, {} new, {} missing their class, {} failed", load->restoredCount, load->createdCount, load->missingCount, load->failedCount), isClean ? ToastKind::Info : ToastKind::Warning);
         }
         // An earlier build's copy can go once nothing is loaded from it.
         if (load->isPreviousUnloaded) {
            m_ScriptProject.GetBuilder().RemoveUnusedCopies(result.assemblyPath);
         }
      } else {
         m_HasScriptBuildFailed = true;
         m_Toasts.Show(std::format("The rebuilt scripts could not be loaded{}. See the console.", m_AreScriptsLoaded ? ", so the scripts loaded before carry on" : ""), ToastKind::Error);
      }
   }
   // Files may have been added, removed or changed, whether or not they built.
   if (m_ScriptsPanel != nullptr) {
      m_ScriptsPanel->Refresh();
   }
}


bool
Editor::EnsureScriptsBuilt() {
   ScriptBuilder& builder = m_ScriptProject.GetBuilder();
   if (!m_ScriptHost || !builder.HasScripts()) {
      return true;
   }
   if (m_PackageJob.IsRunning()) {
      FinishPackaging(m_PackageJob.Wait());
   }
   if (builder.IsBuilding()) {
      FinishScriptBuild(builder.WaitForResult());
   }
   if (builder.IsBuildNeeded()) {
      if (!builder.StartBuild()) {
         return false;
      }
      FinishScriptBuild(builder.WaitForResult());
   }
   return m_AreScriptsLoaded && !m_HasScriptBuildFailed;
}


void
Editor::OpenInCodeEditor(const SourceLocation& location) {
   TryFileAction([&] {
      Pikzel::OpenInCodeEditor(m_CodeEditor, location);
   });
}


void
Editor::OpenScriptClass(const std::string& className) {
   if (const std::optional<SourceLocation> location = m_ScriptProject.FindClass(className)) {
      OpenInCodeEditor(*location);
   } else {
      m_Toasts.Show(std::format("No source file in the project's Scripts folder declares class '{}'", className), ToastKind::Error);
   }
}


void
Editor::OpenScriptProject() {
   TryFileAction([&] {
      const std::filesystem::path solution = m_ScriptProject.PrepareSolution();
      OpenProjectInCodeEditor(m_CodeEditor, {.folder = m_ScriptProject.GetScriptsDirectory(), .projectFile = m_ScriptProject.FindProjectFile(), .solutionFile = solution});
   });
}


void
Editor::AskToPackage() {
   if (m_ProjectSettings.startupScene.IsNull()) {
      m_Toasts.Show("Choose a startup scene before packaging the game: open the scene, then File > Startup Scene.", ToastKind::Warning);
      return;
   }
   const std::filesystem::path& projectDirectory = m_AssetDatabase.GetProjectDirectory();
   const std::filesystem::path start = m_LastPackageParent.empty() ? projectDirectory : m_LastPackageParent;
   const std::optional<std::filesystem::path> picked = m_FileDialogs.PickFolder(start);
   if (!picked) {
      return;
   }
   m_LastPackageParent = *picked;
   // Into a folder of the game's own, so that choosing the desktop or a builds folder works, or
   // into the folder chosen if it is an earlier package, so that choosing that replaces it.
   const std::string name = Filesystem::ToUtf8(projectDirectory.filename());
   // A folder that cannot be looked in is not taken for an earlier package, and packaging into it
   // reports why it cannot be used.
   std::error_code error;
   if (std::filesystem::exists(*picked / PackagedGameDirectoryName / GameManifestFileName, error)) {
      m_PackageRequest = *picked;
      m_LastPackageParent = picked->parent_path();
   } else {
      m_PackageRequest = *picked / MakeGameExecutableName(name, {});
   }
   if (IsSceneModified()) {
      m_Toasts.Show("The scene has unsaved changes, which the package will not have. It is made from the files as saved.", ToastKind::Warning);
   }
   m_PackageDirectory = *m_PackageRequest;
   m_PackageStartTime = std::chrono::steady_clock::now();
   // The package is made from what is compiled, so whatever changed on disk is compiled first.
   CompileChangedAssets();
   PKZL_LOG_INFO("Packaging the game into '{}'", Filesystem::ToUtf8(*m_PackageRequest));
}


void
Editor::UpdatePackaging() {
   if (std::optional<PackageOutcome> outcome = m_PackageJob.TakeResult()) {
      FinishPackaging(*outcome);
   }
   // Waits for the compile the request queued, and any running, and for a script build, which
   // would share files with the Release build.
   const bool isCaughtUp = !m_AssetDatabase.IsCompiling() && !m_IsAssetRefreshQueued && m_QueuedAssetCompiles.empty() && !m_ScriptProject.GetBuilder().IsBuilding();
   if (!m_PackageRequest || !isCaughtUp) {
      return;
   }
   std::filesystem::path outputDirectory = *std::exchange(m_PackageRequest, std::nullopt);
   const std::filesystem::path& projectDirectory = m_AssetDatabase.GetProjectDirectory();
   GamePackageContents contents{
      .name = Filesystem::ToUtf8(projectDirectory.filename()),
      .projectDirectory = projectDirectory,
      .compiledAssetsDirectory = m_AssetDatabase.GetCompiledDirectory(),
   // The one built with the editor, beside it.
#if defined(_WIN32)
      .playerExecutable = Filesystem::GetExecutableDirectory() / "PikzelPlayer.exe",
#else
      .playerExecutable = Filesystem::GetExecutableDirectory() / "PikzelPlayer",
#endif
   };
   try {
      contents.assets = CollectPackageAssets(m_AssetDatabase, m_ProjectSettings.startupScene);
      // Here, on the main thread, where the editor's own .NET is hosted: hostfxr resolves the
      // runtime the player would run on, which is the one the editor runs on too.
      contents.dotnetRuntime = FindDotnetRuntime({.assemblyDirectory = contents.playerExecutable.parent_path() / "Managed"});
   } catch (const std::exception& e) {
      FinishPackaging({.error = e.what()});
      return;
   }
   m_PackageJob.Start(std::move(contents), m_ScriptProject.GetBuilder(), std::move(outputDirectory));
}


void
Editor::FinishPackaging(const PackageOutcome& outcome) {
   if (outcome.scriptBuild) {
      LogScriptBuildResult(*outcome.scriptBuild);
   }
   if (!outcome.isSuccess) {
      PKZL_LOG_ERROR("{}", outcome.error);
      m_Toasts.Show("The game could not be packaged. See the console.", ToastKind::Error, false);
      return;
   }
   const std::filesystem::path directory = outcome.package.executable.parent_path();
   PKZL_LOG_INFO("Packaged the game: {} files, {:.1f} MB, in '{}'", outcome.package.fileCount, static_cast<double>(outcome.package.byteCount) / (1024.0 * 1024.0), Filesystem::ToUtf8(directory));
   m_Toasts.Show(std::format("Packaged the game into {}. Start it with {}.", Filesystem::ToUtf8(directory), Filesystem::ToUtf8(outcome.package.executable.filename())), ToastKind::Info, false);
}


bool
Editor::IsPackaging() const {
   return m_PackageRequest.has_value() || m_PackageJob.IsRunning();
}


// A card in the bottom-right corner of the editor, above the panels, naming the step under way
// with a bar for it. Only compiling the assets can be counted; the Release build is a dotnet
// process that reports nothing until it finishes, and writing the package is mostly one pack, so
// those bars only move to show that something is happening, with the elapsed time beside them.
//
// It takes no input, so the editor can be used, and clicked, through and around it.
void
Editor::DrawPackagingProgress() {
   if (!IsPackaging()) {
      return;
   }
   const bool hasScripts = m_ScriptProject.GetBuilder().HasScripts();
   const int stepCount = hasScripts ? 3 : 2;
   int step = 1;
   const char* label = "Compiling the assets";
   // Negative for a bar that moves without measuring anything (ImGui's indeterminate bar).
   float fraction = -static_cast<float>(ImGui::GetTime());
   std::string overlay;
   if (m_PackageJob.IsRunning()) {
      if (m_PackageJob.GetStage() == PackageStage::BuildingScripts) {
         step = 2;
         label = "Building the scripts in Release";
      } else {
         step = stepCount;
         label = "Writing the package";
      }
   } else if (m_AssetDatabase.IsCompiling()) {
      const CompileProgress progress = m_AssetDatabase.GetCompileProgress();
      if (progress.sourceCount > 0) {
         fraction = static_cast<float>(progress.importedCount) / static_cast<float>(progress.sourceCount);
         overlay = std::format("{} of {} sources", progress.importedCount, progress.sourceCount);
      }
   } else if (m_ScriptProject.GetBuilder().IsBuilding()) {
      label = "Waiting for the scripts' build to finish";
   }

   const ImGuiViewport* viewport = ImGui::GetMainViewport();
   const float margin = 16_lp;
   ImGui::SetNextWindowViewport(viewport->ID);
   ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + viewport->WorkSize.y - margin), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
   const float width = 360_lp;
   ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
   const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize;
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(12_lp, 10_lp));
   if (ImGui::Begin("Packaging Progress", nullptr, flags)) {
      // Drawn after the panels, but a floating panel clicked since would otherwise cover it.
      ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
      ImGui::TextUnformatted(std::format("Packaging {}", Filesystem::ToUtf8(m_AssetDatabase.GetProjectDirectory().filename())).c_str());
      {
         const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
         ImGui::TextUnformatted(std::format("Step {} of {}: {}", step, stepCount, label).c_str());
      }
      {
         const ScopedColor bar(ImGuiCol_PlotHistogram, Theme::Accent);
         ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0.0f), overlay.c_str());
      }
      const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - m_PackageStartTime).count();
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextWrapped("%d:%02d  %s", static_cast<int>(seconds / 60), static_cast<int>(seconds % 60), Filesystem::ToUtf8(m_PackageDirectory).c_str());
      ImGui::PopTextWrapPos();
   }
   ImGui::End();
}


// Both only ask: the compile starts in UpdateAssetCompile, between frames, once any compile
// already running is committed. Refresh is not allowed while one runs, and is deferred with it.
void
Editor::CompileChangedAssets() {
   m_IsAssetRefreshQueued = true;
}


void
Editor::CompileAssets(const std::span<const AssetId> sourceIds) {
   m_QueuedAssetCompiles.insert(m_QueuedAssetCompiles.end(), sourceIds.begin(), sourceIds.end());
}


void
Editor::UpdateAssetCompile() {
   if (m_AssetDatabase.IsCompiling()) {
      std::optional<CompileResult> result;
      try {
         result = m_AssetDatabase.FinishCompile();
         if (!result) {
            return;
         }
         m_CompileProblem.clear();
      } catch (const std::exception& e) {
         // Nothing was committed, so the sources stay stale, to be compiled again with whatever
         // is compiled next.
         ReportAssetProblem(m_CompileProblem, std::format("The project's assets could not be compiled. {}", e.what()), std::exchange(m_IsCompilingOutsideChanges, false));
      }
      if (result) {
         ReloadCompiledAssets(*result);
      }
   }
   if (!m_IsAssetRefreshQueued && m_QueuedAssetCompiles.empty()) {
      return;
   }

   // Everything asked for since the last compile started goes into one: the sources asked for
   // by id, and every stale one, which after a refresh includes those changed on disk.
   const bool isOutsideChange = std::exchange(m_IsOutsideChangeQueued, false);
   if (std::exchange(m_IsAssetRefreshQueued, false)) {
      try {
         m_AssetDatabase.Refresh();
         ReportSourcesWithoutId(isOutsideChange);
      } catch (const std::exception& e) {
         // The sources found by the last refresh still stand, and those asked for are compiled
         // below as ever. Not queued again: it is tried when something next asks for it, such as
         // the window regaining the focus, rather than every frame.
         ReportAssetProblem(m_RefreshProblem, std::format("The project's Assets folder could not be checked for changes. {}", e.what()), isOutsideChange);
      }
   }
   std::vector<AssetId> sourceIds = std::exchange(m_QueuedAssetCompiles, {});
   for (const AssetSource& source : m_AssetDatabase.GetSources()) {
      if (source.state == AssetSourceState::Stale) {
         sourceIds.push_back(source.id);
      }
   }
   if (!sourceIds.empty()) {
      try {
         m_AssetDatabase.StartCompile(sourceIds, m_BackgroundJobs);
         m_IsCompilingOutsideChanges = isOutsideChange;
      } catch (const std::exception& e) {
         ReportAssetProblem(m_CompileProblem, std::format("The project's assets could not be compiled. {}", e.what()), isOutsideChange);
      }
   }
}


// The files are looked at directly, rather than going by which sources were compiled, as a file that
// was deleted, or that has merge conflict markers in it, is never compiled.
//
// The compile is waited for because of the scene: loaded any earlier, its instances would be updated
// to their prefabs as they were before, losing what the file says about anything new in them. (If
// the compile changes prefabs the scene uses, UpdateChangedPrefabs has checked the scene by now.)
void
Editor::UpdateOpenFiles() {
   if (!m_IsFileCheckQueued || m_IsAssetRefreshQueued || m_AssetDatabase.IsCompiling() || IsEditUnderWay()) {
      return;
   }
   m_IsFileCheckQueued = false;
   CheckSceneFile();
   m_PrefabEditor->CheckFile();
   m_GraphPanel->CheckFiles();
   m_MaterialEditor->CheckFile();
   m_RagdollEditor->CheckFile();
   m_BoneMaskEditor->CheckFile();
}


// The window regaining the focus asks for a refresh every time, so while a problem lasts, that
// alone does not report it again. Anything the user did is told each time that it had no effect.
void
Editor::ReportAssetProblem(std::string& lastProblem, std::string problem, const bool isOutsideChange) {
   if (!isOutsideChange || problem != lastProblem) {
      m_Toasts.Show(problem, ToastKind::Error);
   }
   lastProblem = std::move(problem);
   // A game packaged now would hold assets that are out of date.
   if (std::exchange(m_PackageRequest, std::nullopt)) {
      FinishPackaging({.error = "The game was not packaged, as its assets are not up to date."});
   }
}


void
Editor::ReportSourcesWithoutId(const bool isOutsideChange) {
   const std::vector<SourceWithoutId>& sources = m_AssetDatabase.GetSourcesWithoutId();
   if (sources.empty()) {
      m_RefreshProblem.clear();
      return;
   }
   const std::string first = Filesystem::ToUtf8(sources.front().path.generic_u8string());
   std::string problem = sources.size() == 1
                            ? std::format("'{}' is left out of the project, as its .meta file could not be written. {}", first, sources.front().error)
                            : std::format("{} files are left out of the project, as their .meta files could not be written. The first is '{}'. {}", sources.size(), first, sources.front().error);
   ReportAssetProblem(m_RefreshProblem, std::move(problem), isOutsideChange);
}


// A compile started in the background, waited for here by drawing frames until FinishCompile
// has it, so the window shows what is happening rather than nothing. The frame pool imports too:
// nothing else uses it until the scene opens, and a full compile is many seconds even so. Closing
// the window gives up: the database's destructor then stops the compile, committing nothing, so
// the sources not yet committed are compiled again next time.
bool
Editor::CompileAssetsAtStartup() {
   PKZL_PROFILE_FUNCTION();
   // Without its sources there is no project to edit, so failing to find them stops it opening
   // (see Main.cpp). Failing to compile them does not: what was compiled before can still be used.
   try {
      m_AssetDatabase.Refresh();
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("The project '{}' could not be opened, as there is a problem with its Assets folder. {}", Filesystem::ToUtf8(m_AssetDatabase.GetProjectDirectory().filename()), e.what()));
   }
   ReportSourcesWithoutId(false);
   const auto start = std::chrono::steady_clock::now();
   bool isStarted = false;
   while (true) {
      // Checked before drawing, so that a project with nothing to compile shows no progress at all.
      std::optional<CompileResult> result;
      try {
         if (!std::exchange(isStarted, true)) {
            m_AssetDatabase.StartCompileStale(m_FrameJobs);
         }
         result = m_AssetDatabase.FinishCompile();
      } catch (const std::exception& e) {
         m_Toasts.Show(std::format("The project's assets could not be compiled. {}", e.what()), ToastKind::Error);
         return true;
      }
      if (result) {
         ReloadCompiledAssets(*result);
         return true;
      }

      PKZL_PROFILE_FRAME();
      Window::PollEvents();
      if (m_Window.ShouldClose()) {
         return false;
      }
      if (m_Window.IsMinimized()) {
         // Nothing to draw, and nothing to wake for but the compile, which sends no events.
         std::this_thread::sleep_for(std::chrono::milliseconds(50));
         continue;
      }

      m_ImGui.BeginFrame();
      DrawStartupCompile(std::chrono::steady_clock::now() - start);
      auto frame = m_SwapChain.BeginFrame();
      if (!frame) {
         m_ImGui.EndFrame();
         continue;
      }
      m_ImGui.Render(*frame);
      m_SwapChain.EndFrame();
   }
}


// One window filling the main viewport, in place of the panels, which are not drawn until the
// compile is done: a bar along the top, which is the window's title bar (as the menu bar is
// later), and the progress in the middle. The imports are only counted, as each finishes, so a
// single large source can hold the count still for a while; the elapsed time shows it has not
// stopped.
void
Editor::DrawStartupCompile(const std::chrono::steady_clock::duration elapsed) {
   const ImGuiViewport* viewport = ImGui::GetMainViewport();
   ImGui::SetNextWindowPos(viewport->Pos);
   ImGui::SetNextWindowSize(viewport->Size);
   const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNav;
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
   const ScopedStyle border(ImGuiStyleVar_WindowBorderSize, 0.0f);
   if (ImGui::Begin("Opening Project", nullptr, flags)) {
      const ImVec2 windowPos = ImGui::GetWindowPos();
      const ImVec2 windowSize = ImGui::GetWindowSize();
      const ImVec2 barMax(windowPos.x + windowSize.x, windowPos.y + GetMenuBarHeight());
      ImDrawList& drawList = *ImGui::GetWindowDrawList();
      drawList.AddRectFilled(windowPos, barMax, ImGui::GetColorU32(Theme::Background0));
      const float markHeight = std::round(0.6f * GetMenuBarHeight());
      Branding::DrawMark(drawList, ImVec2(windowPos.x + 10_lp, windowPos.y + std::round(0.5f * (GetMenuBarHeight() - markHeight))), markHeight);

      TitleBarLayout titleBar = {.caption = ToTitleBarRect(windowPos, barMax)};
      if (m_TitleBar.IsEnabled()) {
         m_TitleBar.DrawWindowButtons(titleBar, barMax.x, windowPos.y, GetMenuBarHeight());
      }
      m_TitleBar.SetLayout(std::move(titleBar));

      const CompileProgress progress = m_AssetDatabase.GetCompileProgress();
      const std::string project = Filesystem::ToUtf8(m_AssetDatabase.GetProjectDirectory().filename());
      const std::string count = std::format("{} of {} sources", progress.importedCount, progress.sourceCount);
      const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(elapsed).count();
      const std::string time = std::format("{}:{:02}", seconds / 60, seconds % 60);
      const char* explanation = "Sources that are new, have changed, or whose importer has been updated since the project was last opened are compiled before the scene opens.";

      const float width = std::min(480_lp, windowSize.x - 32_lp);
      const float lineHeight = ImGui::GetTextLineHeightWithSpacing();
      const float blockHeight = 5.0f * lineHeight + ImGui::GetFrameHeight();
      const float left = windowPos.x + std::round(0.5f * (windowSize.x - width));
      ImGui::SetCursorScreenPos(ImVec2(left, windowPos.y + std::round(0.5f * (windowSize.y - blockHeight))));
      ImGui::PushTextWrapPos(left + width - windowPos.x);
      {
         const ScopedFont font(nullptr, Theme::HeadingFontSize);
         ImGui::TextUnformatted(std::format("Opening {}", project).c_str());
      }
      ImGui::SetCursorScreenPos(ImVec2(left, ImGui::GetCursorScreenPos().y));
      ImGui::TextUnformatted("Compiling assets...");
      ImGui::SetCursorScreenPos(ImVec2(left, ImGui::GetCursorScreenPos().y));
      const float fraction = progress.sourceCount > 0 ? static_cast<float>(progress.importedCount) / static_cast<float>(progress.sourceCount) : 0.0f;
      {
         const ScopedColor bar(ImGuiCol_PlotHistogram, Theme::Accent);
         ImGui::ProgressBar(fraction, ImVec2(width, 0.0f), count.c_str());
      }
      ImGui::SetCursorScreenPos(ImVec2(left, ImGui::GetCursorScreenPos().y));
      {
         const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
         ImGui::TextUnformatted(time.c_str());
         ImGui::SetCursorScreenPos(ImVec2(left, ImGui::GetCursorScreenPos().y + 0.5f * lineHeight));
         ImGui::TextWrapped("%s", explanation);
      }
      ImGui::PopTextWrapPos();
   }
   ImGui::End();
}


// The asset manager forgets its copies, so the next load reads the new file, and the renderer
// drops its GPU copies, which it reloads through the asset manager as soon as something draws
// them. Entities already created from a model keep the hierarchy they were created with: only
// what they refer to, such as meshes, is reloaded.
void
Editor::ReloadCompiledAssets(const CompileResult& result) {
   const bool isOutsideChange = std::exchange(m_IsCompilingOutsideChanges, false);
   if (result.failedCount > 0) {
      m_Toasts.Show(std::format("{} asset source{} failed to compile. See the console.", result.failedCount, result.failedCount == 1 ? "" : "s"), ToastKind::Warning, false);
   }
   if (result.compiledCount > 0 && isOutsideChange) {
      m_Toasts.Show(std::format("Compiled {} asset source{} changed outside the editor", result.compiledCount, result.compiledCount == 1 ? "" : "s"));
   } else if (result.compiledCount > 0 || result.failedCount > 0) {
      PKZL_LOG_INFO("Compiled {} asset source{} ({} failed)", result.compiledCount, result.compiledCount == 1 ? "" : "s", result.failedCount);
   }
   if (result.changedAssets.empty()) {
      return;
   }
   // A compile may find changes without the window having lost the focus, such as one asked for in the
   // asset browser.
   m_IsFileCheckQueued = true;
   for (const AssetId id : result.changedAssets) {
      m_AssetManager.Invalidate(id);
   }
   m_SceneRenderer.InvalidateAssets(result.changedAssets);
   m_UiRenderer.InvalidateAssets(result.changedAssets);
   m_SceneDocument.world.InvalidateAssets(result.changedAssets);
   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      panel->InvalidateAssets(result.changedAssets);
   }

   std::vector<AssetId> prefabs;
   for (const AssetId id : result.changedAssets) {
      if (const AssetInfo* asset = m_AssetDatabase.FindAsset(id); asset != nullptr && asset->type == AssetType::Prefab) {
         prefabs.push_back(id);
      }
   }
   if (IsPlaying()) {
      m_PendingPrefabUpdates.insert(m_PendingPrefabUpdates.end(), prefabs.begin(), prefabs.end());
   } else if (!prefabs.empty()) {
      UpdateChangedPrefabs(prefabs);
   }
}


void
Editor::UpdateLoadedPrefabInstances(Scene& scene) {
   const auto findPrefab = [&](const AssetId id) {
      return m_SceneDocument.prefabs.Find(id);
   };
   if (UpdatePrefabInstances(scene, m_Components, findPrefab) > 0) {
      scene.UpdateWorldTransforms();
   }
}


// The "Prefabs" section of the editor's description (see Editor.h) explains the overall flow; the
// work itself is in Scene/Prefab.h.
//
// Each instance's overrides are found against the version of the prefab it last followed, which
// the library still holds, before the new version is loaded: once loaded, there would be nothing
// left to tell what the instance changed from what the prefab did.
void
Editor::UpdateChangedPrefabs(const std::span<const AssetId> prefabs) {
   // A checkout may have changed the scene along with its prefabs. Its file is looked at first, as
   // updating its instances is an edit, after which it could not be loaded without asking. Loaded
   // now, its instances already follow the new prefabs.
   if (CheckSceneFile() == FileChange::Reload) {
      return;
   }
   Scene& scene = m_SceneDocument.world.GetScene();
   std::vector<Entity> roots;
   for (const AssetId prefab : prefabs) {
      std::ranges::copy(FindPrefabInstances(scene, prefab), std::back_inserter(roots));
   }
   if (roots.empty()) {
      // Nothing follows them, but a version held is out of date now.
      for (const AssetId prefab : prefabs) {
         m_SceneDocument.prefabs.Take(prefab);
      }
      return;
   }

   std::vector<EntitySnapshot> before;
   for (const Entity root : roots) {
      std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(before));
   }
   std::size_t updatedCount = 0;
   std::size_t failedCount = 0;
   for (const AssetId prefab : prefabs) {
      const std::vector<Entity> instances = FindPrefabInstances(scene, prefab);
      if (const std::optional<Scene> old = m_SceneDocument.prefabs.Take(prefab)) {
         for (const Entity root : instances) {
            try {
               RecordPrefabOverrides(scene, m_Components, root, *old);
            } catch (const std::exception& e) {
               PKZL_LOG_WARN("What instance '{}' of a prefab changes could not be recorded: {}", GetEntityLabel(scene, root), e.what());
            }
         }
      }
      const Scene* current = m_SceneDocument.prefabs.Find(prefab);
      if (current == nullptr) {
         continue;
      }
      for (const Entity root : instances) {
         try {
            UpdatePrefabInstance(scene, m_Components, root, *current);
            ++updatedCount;
         } catch (const std::exception& e) {
            ++failedCount;
            PKZL_LOG_WARN("Instance '{}' of a prefab was not updated: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   scene.UpdateWorldTransforms();
   std::vector<EntitySnapshot> after;
   for (const Entity root : roots) {
      if (scene.IsValid(root)) {
         std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(after));
      }
   }
   // An undoable step, so that undoing earlier edits does not skip over the update.
   RecordEntitiesEdit(m_SceneDocument.context, "Update Prefab Instances", std::move(before), std::move(after));
   m_SceneDocument.context.selection.RemoveInvalid(scene);
   if (failedCount > 0) {
      m_Toasts.Show(std::format("Updated {} prefab instance{} to follow the prefab. {} could not be updated: see the console.", updatedCount, updatedCount == 1 ? "" : "s", failedCount), ToastKind::Warning);
   } else if (updatedCount > 0) {
      m_Toasts.Show(std::format("Updated {} prefab instance{} to follow the prefab", updatedCount, updatedCount == 1 ? "" : "s"));
   }
}


// Instances whose prefab cannot be loaded keep the overrides they were loaded with.
std::size_t
Editor::RecordAllPrefabOverrides() {
   std::size_t failedCount = 0;
   Scene& scene = m_SceneDocument.world.GetScene();
   for (const Entity root : FindPrefabInstances(scene)) {
      if (const Scene* prefab = m_SceneDocument.prefabs.Find(scene.Get<const PrefabInstance>(root).Prefab)) {
         try {
            RecordPrefabOverrides(scene, m_Components, root, *prefab);
         } catch (const std::exception& e) {
            ++failedCount;
            PKZL_LOG_ERROR("What instance '{}' of a prefab changes could not be recorded: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   return failedCount;
}


void
Editor::RunPrefabRequest() {
   const PrefabRequest request = std::exchange(m_SceneDocument.context.prefabRequest, {});
   if (request.kind == PrefabRequest::Kind::None || !m_SceneDocument.world.GetScene().IsValid(request.entity)) {
      return;
   }
   if (IsPlaying() && request.kind != PrefabRequest::Kind::Open) {
      m_Toasts.Show("Stop playing before making or applying prefabs", ToastKind::Warning);
      return;
   }
   TryFileAction([&] {
      switch (request.kind) {
         case PrefabRequest::Kind::Create:
            CreatePrefab(request.entity);
            break;
         case PrefabRequest::Kind::Apply:
            ApplyPrefab(request.entity);
            break;
         case PrefabRequest::Kind::Open:
            OpenPrefab(request.entity);
            break;
         case PrefabRequest::Kind::None:
            break;
      }
   });
}


// The prefab is written to Assets/Prefabs, named after the entity, and the entity and its
// descendants become an instance of it in the same step. The library is given the prefab as made,
// so the compile that follows finds the new instance already up to date.
void
Editor::CreatePrefab(const Entity entity) {
   Scene& scene = m_SceneDocument.world.GetScene();
   MadePrefab made = MakePrefab(scene, m_Components, entity);

   // A name that is a valid file name on every platform, and not yet taken.
   std::string name = GetEntityLabel(scene, entity);
   const auto isInvalid = [](const char c) {
      return std::string_view(R"(<>:"/\|?*)").contains(c) || static_cast<unsigned char>(c) < 32;
   };
   std::ranges::replace_if(name, isInvalid, '_');
   const std::filesystem::path directory = m_AssetDatabase.GetAssetsDirectory() / "Prefabs";
   std::filesystem::create_directories(directory);
   std::filesystem::path path = directory / Filesystem::FromUtf8(name + std::string(PrefabFileExtension));
   for (int number = 2; std::filesystem::exists(path); ++number) {
      path = directory / Filesystem::FromUtf8(std::format("{} {}{}", name, number, PrefabFileExtension));
   }
   Pikzel::SaveScene(made.prefab, m_Components, path);
   const AssetId prefabId = m_AssetDatabase.ReadOrCreateSourceId(path);

   std::vector<EntitySnapshot> before = CaptureSubtree(scene, m_Components, entity);
   ConvertToPrefabInstance(scene, entity, made, prefabId);
   RecordEntitiesEdit(m_SceneDocument.context, std::format("Create Prefab {}", name), std::move(before), CaptureSubtree(scene, m_Components, entity));
   m_SceneDocument.prefabs.Set(prefabId, std::move(made.prefab));
   PKZL_LOG_INFO("Created prefab '{}'", Filesystem::ToUtf8(path));
   if (made.unpackedInstanceCount > 0) {
      m_Toasts.Show(std::format("{} prefab instance{} inside '{}' became plain entities: prefabs cannot hold other prefabs yet", made.unpackedInstanceCount, made.unpackedInstanceCount == 1 ? "" : "s", name), ToastKind::Warning);
   }
   CompileChangedAssets();
   CompileAssets({&prefabId, 1});
}


// The instance becomes the prefab. Other instances are updated at once, keeping their own
// overrides, rather than when the prefab has been compiled, so the scene is never left showing
// some instances from before and the edited one from after. The prefab's file is written, but
// undoing the step only puts the scene back: the file keeps what was applied.
//
// The prefab editor, if it has the prefab open, loads the file again. If it has unsaved edits to
// it, nothing is applied: one or the other would be lost.
//
// The same goes for a file that something else has changed since the version the instance follows.
// The user need not choose between the two, though: once the new version is compiled, the instance
// follows it with its own changes kept, and applying it then loses nothing.
void
Editor::ApplyPrefab(const Entity instanceRoot) {
   Scene& scene = m_SceneDocument.world.GetScene();
   const AssetId prefabId = scene.Get<const PrefabInstance>(instanceRoot).Prefab;
   const AssetSource* source = m_AssetDatabase.FindSource(prefabId);
   const Scene* old = m_SceneDocument.prefabs.Find(prefabId);
   if (source == nullptr || old == nullptr) {
      throw std::runtime_error(std::format("Cannot apply '{}': its prefab cannot be found", GetEntityLabel(scene, instanceRoot)));
   }
   const bool isOpenInPrefabEditor = m_PrefabEditor->GetPrefab() == prefabId;
   if (isOpenInPrefabEditor && m_PrefabEditor->IsModified()) {
      throw std::runtime_error(std::format("Cannot apply '{}': the prefab editor has unsaved changes to its prefab. Save or revert them first.", GetEntityLabel(scene, instanceRoot)));
   }
   const std::filesystem::path path = m_AssetDatabase.GetAssetsDirectory() / source->path;
   // Compared as scenes written out again, not as text, so that only what they hold matters: a file
   // written by hand, or by an older version of the engine, may say the same thing differently.
   std::string saved;
   try {
      saved = SerializeScene(LoadScene(path, m_Components), m_Components, path.parent_path());
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Cannot apply '{}': its prefab's file cannot be read, and applying would replace it. {}", GetEntityLabel(scene, instanceRoot), e.what()));
   }
   if (saved != SerializeScene(*old, m_Components, {})) {
      CompileChangedAssets();
      throw std::runtime_error(std::format("'{}' was not applied, as its prefab's file was changed outside the editor. Apply it again once it has been updated to follow the prefab.", GetEntityLabel(scene, instanceRoot)));
   }
   const std::vector<Entity> instances = FindPrefabInstances(scene, prefabId);

   std::vector<EntitySnapshot> before;
   for (const Entity root : instances) {
      std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(before));
      if (root != instanceRoot) {
         RecordPrefabOverrides(scene, m_Components, root, *old);
      }
   }
   Scene applied = ApplyPrefabInstance(scene, m_Components, instanceRoot, *old);
   // Written before anything else changes, so a file that cannot be written leaves the other
   // instances as they were.
   Pikzel::SaveScene(applied, m_Components, path);
   std::size_t failedCount = 0;
   for (const Entity root : instances) {
      if (root != instanceRoot) {
         try {
            UpdatePrefabInstance(scene, m_Components, root, applied);
         } catch (const std::exception& e) {
            ++failedCount;
            PKZL_LOG_ERROR("Instance '{}' of a prefab was not updated: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   if (failedCount > 0) {
      m_Toasts.Show(std::format("{} other instance{} of the prefab could not be updated: see the console.", failedCount, failedCount == 1 ? "" : "s"), ToastKind::Error);
   }
   scene.UpdateWorldTransforms();
   std::vector<EntitySnapshot> after;
   for (const Entity root : instances) {
      std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(after));
   }
   RecordEntitiesEdit(m_SceneDocument.context, std::format("Apply {} to Prefab", GetEntityLabel(scene, instanceRoot)), std::move(before), std::move(after));
   m_SceneDocument.prefabs.Set(prefabId, std::move(applied));
   PKZL_LOG_INFO("Applied '{}' to prefab '{}'", GetEntityLabel(scene, instanceRoot), Filesystem::ToUtf8(source->path.generic_u8string()));
   if (isOpenInPrefabEditor) {
      m_PrefabEditor->Reload();
   }
   CompileChangedAssets();
   CompileAssets({&prefabId, 1});
}


// A prefab is edited as a document of its own, beside the scene, in the prefab editor.
void
Editor::OpenPrefab(const Entity instanceRoot) {
   m_PrefabEditor->Open(m_SceneDocument.world.GetScene().Get<const PrefabInstance>(instanceRoot).Prefab);
}


void
Editor::Play() {
   if (IsPlaying()) {
      return;
   }
   if (!EnsureScriptsBuilt()) {
      m_Toasts.Show("Not playing: the project's scripts failed to build or load. Fix the errors in the console, then play again.", ToastKind::Error);
      return;
   }
   m_EditSnapshot = CaptureScene(m_SceneDocument.world.GetScene(), m_Components);
   m_EditHistory = std::exchange(m_SceneDocument.history, UndoHistory());
   // The materials scripts may swap in are on the GPU before any script runs, as in the player.
   m_SceneRenderer.RequestMaterials(ListScriptMaterials(m_SceneDocument.world.GetScene()));
   m_SceneRenderer.LoadAssets(m_SceneDocument.world.GetScene());
   m_SceneDocument.world.SetSimulating(true);
   m_SceneDocument.context.isPlaying = true;
   // Every play starts out showing what the game shows.
   m_Viewport->SetGameCameraEnabled(true);
   UpdateTitle();
   PKZL_LOG_INFO("Playing the scene. Changes made while it plays are undone when it stops.");
}


void
Editor::Stop() {
   if (!IsPlaying()) {
      return;
   }
   // Play ends before the scene is put back, so that scripts' OnDestroy runs against the scene
   // they played in.
   const std::vector<EntitySnapshot> snapshot = std::move(m_EditSnapshot);
   const bool isSceneChanged = m_IsPlaySceneChanged;
   DiscardPlay();
   if (isSceneChanged) {
      Scene edited;
      RestoreScene(edited, m_Components, snapshot);
      edited.UpdateWorldTransforms();
      m_SceneDocument.world.SetScene(std::move(edited));
      m_SceneRenderer.LoadAssets(m_SceneDocument.world.GetScene());
      // What was selected belonged to the scene the game had changed to. Its handles mean nothing
      // in this one, though they may happen to match some of its entities.
      m_SceneDocument.context.selection.Clear();
   } else {
      RestoreScene(m_SceneDocument.world.GetScene(), m_Components, snapshot);
   }
   // Entities created while playing are gone again. Those that survived keep their handles, and
   // stay selected.
   m_SceneDocument.context.selection.RemoveInvalid(m_SceneDocument.world.GetScene());
   PKZL_LOG_INFO("Stopped playing");
   // The scene's file is not looked at while playing.
   m_IsFileCheckQueued = true;
   if (std::vector<AssetId> prefabs = std::exchange(m_PendingPrefabUpdates, {}); !prefabs.empty()) {
      std::ranges::sort(prefabs);
      const auto [first, last] = std::ranges::unique(prefabs);
      prefabs.erase(first, last);
      UpdateChangedPrefabs(prefabs);
   }
}


void
Editor::DiscardPlay() {
   if (!IsPlaying()) {
      return;
   }
   m_EditSnapshot.clear();
   m_IsPlaySceneChanged = false;
   // Back to previewing. That also clears the world's runtime state, such as cameras pushed while
   // playing, which restoring the scene's entities does not undo.
   m_SceneDocument.world.SetSimulating(false);
   m_SceneDocument.history = std::exchange(m_EditHistory, UndoHistory());
   m_SceneDocument.context.isPlaying = false;
   UpdateTitle();
}


bool
Editor::IsPlaying() const {
   return m_SceneDocument.world.IsSimulating();
}


// From the scene's file, not its compiled asset, as the editor opens scenes: the compiled scene
// holds the same text, but may not have caught up with a save moments ago.
void
Editor::LoadRequestedPlayScene() {
   World& world = m_SceneDocument.world;
   const AssetId id = world.GetRequestedScene();
   world.RequestScene({});
   try {
      const AssetSource* source = m_AssetDatabase.FindSource(id);
      if (source == nullptr) {
         throw std::runtime_error(std::format("There is no scene with id {} in the project: it may have been deleted, or moved without its .meta file.", id));
      }
      Scene scene = LoadScene(m_AssetDatabase.GetAssetsDirectory() / source->path, m_Components);
      UpdateLoadedPrefabInstances(scene);
      world.SetScene(std::move(scene));
      m_SceneRenderer.RequestMaterials(ListScriptMaterials(world.GetScene()));
      m_SceneRenderer.LoadAssets(world.GetScene());
      // Edits made while playing the old scene name its entities, not this one's.
      m_SceneDocument.history = UndoHistory();
      m_SceneDocument.context.selection.Clear();
      m_IsPlaySceneChanged = true;
      PKZL_LOG_INFO("The game changed scene to '{}'. Stopping play goes back to the scene being edited.", Filesystem::ToUtf8(source->path.generic_u8string()));
   } catch (const std::exception& e) {
      m_Toasts.Show(std::format("The game asked for another scene, which could not be loaded, so play goes on in this one. {}", e.what()), ToastKind::Error);
   }
}


// A step while playing pauses first, so that the scene is left frozen on the frame stepped to.
void
Editor::StepFrame() {
   if (!IsPlaying()) {
      return;
   }
   m_SceneDocument.world.SetPaused(true);
   m_SceneDocument.world.Step();
}


// The game is given the window's frame while it has captured the input, and an idle frame with
// nothing down otherwise, with the cursor left where the game last saw it, so that it does not
// move while idle. Going idle releases whatever the game saw held, so keys do not stick. Capturing
// resumes the world's input (see CaptureInput).
InputFrame
Editor::RouteGameInput(InputFrame windowInput) const {
   if (m_SceneDocument.context.isInputCaptured) {
      return windowInput;
   }
   InputFrame idle;
   idle.cursorPosition = m_SceneDocument.world.GetInput().GetCursorPosition();
   return idle;
}


// The world runs the frame: previewing while editing, so that clips play but nothing moves, and
// simulating while playing (see World.h).
void
Editor::UpdateScene(InputFrame gameInput, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   // The game's UI is laid out for the view it is drawn in: the viewport's image. It has the
   // pointer only while the game has the input and shows the cursor.
   UiContext& ui = m_SceneDocument.world.GetUi();
   const auto [viewWidth, viewHeight] = m_Viewport->GetImageSize();
   ui.SetViewSize(static_cast<float>(viewWidth), static_cast<float>(viewHeight));
   UiViewport viewport = m_Viewport->GetUiViewport();
   viewport.hasPointer = m_SceneDocument.context.isInputCaptured && ui.IsCursorVisible();
   ui.SetViewport(viewport);
   m_SceneDocument.world.Update(std::move(gameInput), deltaTime);
   if (m_ScriptSystem != nullptr) {
      m_SceneRenderer.RequestMaterials(m_ScriptSystem->GetCreatedMaterials());
   }
   UpdateGameCursor();
   // The clip viewer's preview has a clock of its own, which pausing the scene leaves running.
   m_ClipViewer->Update(std::min(deltaTime, World::MaxDeltaTime));
}


void
Editor::CaptureInput() {
   // The game starts again from what is held now, with nothing pressed and the cursor not moving:
   // the click that gave the viewport the input is the editor's, not a shot fired in the game.
   m_SceneDocument.world.ResumeInput();
   m_Window.SetCursorMode(m_SceneDocument.world.GetUi().IsCursorVisible() ? CursorMode::Normal : CursorMode::Captured);
   // The UI must not react to a mouse it cannot show, and keyboard navigation would move ImGui's
   // focus around with the keys meant for the game.
   ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
   ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
   m_SceneDocument.context.isInputCaptured = true;
}


void
Editor::ReleaseInput() {
   m_Window.SetCursorMode(CursorMode::Normal);
   ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
   ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
   m_SceneDocument.context.isInputCaptured = false;
}


// While the game has the input, the cursor is captured for it, unless its UI asks for the cursor
// to be shown (UiContext::SetCursorVisible), for a menu. Then the cursor moves freely, and a click
// outside the viewport gives the input back to the editor, as Alt+M does: with the cursor shown,
// clicking another panel is the obvious way to leave.
void
Editor::UpdateGameCursor() {
   if (!m_SceneDocument.context.isInputCaptured) {
      return;
   }
   const CursorMode mode = m_SceneDocument.world.GetUi().IsCursorVisible() ? CursorMode::Normal : CursorMode::Captured;
   if (m_Window.GetCursorMode() != mode) {
      m_Window.SetCursorMode(mode);
      // Captured and shown cursors are measured differently, so the change is not a movement.
      m_SceneDocument.world.ResumeInput();
   }
}


void
Editor::UpdateInputCapture(const bool releasePressed, const InputFrame& windowInput) {
   if (m_SceneDocument.context.isInputCaptured) {
      const bool isClickedOutside = m_Window.GetCursorMode() == CursorMode::Normal && windowInput.mouseButtonsPressed[static_cast<size_t>(MouseButton::Left)] && !IsInViewport(windowInput.cursorPosition);
      if (releasePressed || isClickedOutside || !IsPlaying() || m_SceneDocument.world.IsPaused() || !m_Window.IsFocused()) {
         ReleaseInput();
      }
   } else if (m_Viewport->ConsumeCaptureRequest() && IsPlaying() && !m_SceneDocument.world.IsPaused()) {
      CaptureInput();
   }
}


bool
Editor::IsInViewport(const CursorPosition position) const {
   const UiViewport viewport = m_Viewport->GetUiViewport();
   const auto x = static_cast<float>(position.x);
   const auto y = static_cast<float>(position.y);
   return x >= viewport.x && x < viewport.x + viewport.width && y >= viewport.y && y < viewport.y + viewport.height;
}


// The title is still set when the editor draws its own title bar: the taskbar and Alt+Tab show it.
void
Editor::UpdateTitle() {
   // A * after the name marks unsaved changes, as in most editors.
   std::string title = std::format("{}{}{} - PikzelEd", m_SceneDocument.GetName(), IsSceneModified() ? "*" : "", IsPlaying() ? " [Playing]" : "");
   if (title != m_Title) {
      m_Window.SetTitle(title);
      m_Title = std::move(title);
   }
}


// A panel added to the editor after the user's layout was saved has no place in it, and ImGui
// would show it as a small floating window. It joins the tabs it would share in the default
// layout instead (the viewport's, for the editors and viewers, and the console's for the rest), and from then on the layout remembers it like any other.
void
Editor::DockNewPanel(const Panel& panel) {
   // Only for a panel about to be drawn: the dock ID is a "next window" setting, which a closed
   // panel would leave for whichever window begins next, forcing that one into the dock.
   const std::string& name = panel.GetName();
   if (!panel.IsOpen() || ImGui::FindWindowByName(name.c_str()) != nullptr || ImGui::FindWindowSettingsByID(ImHashStr(name.c_str())) != nullptr) {
      return;
   }
   const bool isEditor = &panel == m_ClipViewer || &panel == m_MaterialEditor || &panel == m_AssetViewer || &panel == m_RagdollEditor || &panel == m_BoneMaskEditor || &panel == m_PrefabEditor;
   const char* neighbour = isEditor ? "Viewport" : "Console";
   if (const ImGuiWindow* window = ImGui::FindWindowByName(neighbour); window != nullptr && window->DockId != 0) {
      ImGui::SetNextWindowDockID(window->DockId, ImGuiCond_FirstUseEver);
   }
}


// ImGui saves where each panel is docked, but not whether it is open: a closed window keeps
// its place in the layout, ready to come back to, and its owner decides whether to draw it.
// The editor saves that itself, in a section of ImGui's settings file of its own, so that it
// opens with the panels it was closed with:
//
//    [Panel][Graph]
//    Open=0
//
// The handler is added before the first frame, which is when ImGuiLayer reads the file. A
// panel the file does not mention (one new to the editor) keeps the state it was created with.
void
Editor::AddPanelSettingsHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "Panel";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char* name) -> void* {
      Editor& editor = *static_cast<Editor*>(handler->UserData);
      return &editor.m_SavedPanelStates.try_emplace(name, true).first->second;
   };
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      const std::string_view setting = line;
      if (setting == "Open=0" || setting == "Open=1") {
         *static_cast<bool*>(entry) = setting.back() == '1';
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler) {
      const Editor& editor = *static_cast<Editor*>(handler->UserData);
      for (const std::unique_ptr<Panel>& panel : editor.m_Panels) {
         if (const auto saved = editor.m_SavedPanelStates.find(panel->GetName()); saved != editor.m_SavedPanelStates.end()) {
            panel->SetOpen(saved->second);
         }
      }
   };
   // Writes from m_SavedPanelStates alone, not the panels: the last save happens as m_ImGui is
   // destroyed, when the panels already have been.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
      const Editor& editor = *static_cast<Editor*>(handler->UserData);
      for (const auto& [name, isOpen] : editor.m_SavedPanelStates) {
         out->appendf("[%s][%s]\nOpen=%d\n\n", handler->TypeName, name.c_str(), isOpen ? 1 : 0);
      }
   };
   ImGui::AddSettingsHandler(&handler);
}


// The code editor is the user's choice for the machine, like the layout, so it is saved in the
// same file, in a section of its own:
//
//    [CodeEditor][Settings]
//    Kind=Custom
//    Program=C:\Program Files\JetBrains\JetBrains Rider 2026.2\bin\rider64.exe
//    FileArguments=--line {line} --column {column} {file}
//    ProjectArguments={project}
void
Editor::AddCodeEditorSettingsHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "CodeEditor";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char*) -> void* {
      return &static_cast<Editor*>(handler->UserData)->m_CodeEditor;
   };
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      CodeEditorSettings& settings = *static_cast<CodeEditorSettings*>(entry);
      const std::string_view setting = line;
      const size_t equals = setting.find('=');
      if (equals == std::string_view::npos) {
         return;
      }
      const std::string_view key = setting.substr(0, equals);
      const std::string_view value = setting.substr(equals + 1);
      if (key == "Kind") {
         settings.kind = FindCodeEditorKind(value).value_or(CodeEditorKind::SystemDefault);
      } else if (key == "Program") {
         settings.program = value;
      } else if (key == "FileArguments") {
         settings.fileArguments = value;
      } else if (key == "ProjectArguments") {
         settings.projectArguments = value;
      }
   };
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
      const CodeEditorSettings& settings = static_cast<const Editor*>(handler->UserData)->m_CodeEditor;
      out->appendf("[%s][Settings]\n", handler->TypeName);
      out->appendf("Kind=%s\n", GetCodeEditorKindName(settings.kind));
      out->appendf("Program=%s\n", settings.program.c_str());
      out->appendf("FileArguments=%s\n", settings.fileArguments.c_str());
      out->appendf("ProjectArguments=%s\n\n", settings.projectArguments.c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


// The editor camera's exposure is a choice about how to look at scenes, not part of any scene, so
// it is saved with the layout too, in a section of its own:
//
//    [ViewportExposure][Settings]
//    Ev100=15
//    Automatic=1
//    Compensation=0
void
Editor::AddViewportSettingsHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "ViewportExposure";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char*) -> void* {
      return &static_cast<Editor*>(handler->UserData)->m_SavedViewportExposure;
   };
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      ViewportExposure& exposure = *static_cast<ViewportExposure*>(entry);
      const std::string_view setting = line;
      const size_t equals = setting.find('=');
      if (equals == std::string_view::npos) {
         return;
      }
      const std::string_view key = setting.substr(0, equals);
      const std::string_view text = setting.substr(equals + 1);
      float value = 0.0f;
      if (std::from_chars(text.data(), text.data() + text.size(), value).ec != std::errc() || !std::isfinite(value)) {
         return;
      }
      if (key == "Ev100") {
         exposure.ev100 = value;
      } else if (key == "Automatic") {
         exposure.isAutomatic = value != 0.0f;
      } else if (key == "Compensation") {
         exposure.compensation = value;
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler) {
      const Editor& editor = *static_cast<Editor*>(handler->UserData);
      editor.m_Viewport->SetExposure(editor.m_SavedViewportExposure);
   };
   // Not from the viewport, which has gone by the last save, as the other panels have.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
      const ViewportExposure& exposure = static_cast<const Editor*>(handler->UserData)->m_SavedViewportExposure;
      out->append(std::format("[{}][Settings]\nEv100={}\nAutomatic={}\nCompensation={}\n\n", handler->TypeName, exposure.ev100, exposure.isAutomatic ? 1 : 0, exposure.compensation).c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


// Records which panels are open, after they have drawn: closing one from its tab or the View
// menu, or a panel opening itself to show something, all change it. A change marks ImGui's
// settings as needing saving, as moving a panel does.
void
Editor::SavePanelStates() {
   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      const bool isOpen = panel->IsOpen();
      const auto [saved, isNew] = m_SavedPanelStates.try_emplace(panel->GetName(), isOpen);
      if (isNew || saved->second != isOpen) {
         saved->second = isOpen;
         ImGui::MarkIniSettingsDirty();
      }
   }
}


// Records the viewport's exposure when its toolbar has changed it, as SavePanelStates does for
// the panels.
void
Editor::SaveViewportExposure() {
   if (m_Viewport->GetExposure() != m_SavedViewportExposure) {
      m_SavedViewportExposure = m_Viewport->GetExposure();
      ImGui::MarkIniSettingsDirty();
   }
}


void
Editor::DrawUi() {
   PKZL_PROFILE_FUNCTION();
   // ImGuizmo keeps per-frame state of its own, reset here before any panel draws a gizmo.
   TransformGizmo::BeginFrame();
   // The game may have destroyed selected entities since the last frame. Edits deselect what they
   // destroy themselves.
   m_SceneDocument.context.selection.RemoveInvalid(m_SceneDocument.world.GetScene());

   // The menu bar comes first: it takes its height off the top of the main viewport's work
   // area, which the dock space then fills.
   DrawMenuBar();
   RunFileAction();
   DrawDockSpace();

   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      DockNewPanel(*panel);
      panel->Draw(m_SceneDocument.context);
   }
   RunPrefabRequest();
   DrawPackagingProgress();
   DrawUnsavedChangesPopup();
   DrawSceneFileQuestion();
   // The viewport shows the toasts, unless another panel's tab hides it or it is closed.
   if (!m_Toasts.IsDrawnThisFrame()) {
      const ImGuiViewport* mainViewport = ImGui::GetMainViewport();
      const float width = std::min(420_lp, mainViewport->WorkSize.x - 16_lp);
      m_Toasts.Draw(*ImGui::GetForegroundDrawList(), {mainViewport->WorkPos.x + std::round(0.5f * (mainViewport->WorkSize.x - width)), mainViewport->WorkPos.y + 8_lp}, width);
   }
   // Windows appearing for the first time take the focus, so the last panel drawn would
   // otherwise be the tab shown in a node it shares.
   if (m_IsViewportFocusRequested) {
      m_IsViewportFocusRequested = false;
      ImGui::SetWindowFocus("Viewport");
   }

   if (m_IsDemoWindowOpen) {
      ImGui::ShowDemoWindow(&m_IsDemoWindowOpen);
   }

   SavePanelStates();
   SaveViewportExposure();
}


void
Editor::DrawMenuBar() {
   {
      const ScopedStyle padding(ImGuiStyleVar_FramePadding, GetMenuBarFramePadding());
      if (!ImGui::BeginMainMenuBar()) {
         return;
      }
   }
   const ImVec2 barMin = ImGui::GetWindowPos();
   const ImVec2 barSize = ImGui::GetWindowSize();
   const ImVec2 barMax(barMin.x + barSize.x, barMin.y + barSize.y);
   ImDrawList& drawList = *ImGui::GetWindowDrawList();

   // Where the parts of the bar are, for the window's title bar (see CustomTitleBar.h). While a
   // menu is open, a click on the empty part of the bar must reach ImGui, to close it. While an
   // item is being dragged, such as a slider, the mouse must stay with ImGui wherever it goes.
   TitleBarLayout titleBar = {
      .caption = ToTitleBarRect(barMin, barMax),
      .isCaptionEnabled = !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) && !ImGui::IsAnyItemActive(),
   };

   // File actions run as soon as they are chosen, while the UI is being built. That is safe
   // because nothing is iterating over the scene at this point: the panels that read it have
   // not been drawn yet this frame.
   // While the game has the keyboard, only play and pause are kept: they are how to stop it.
   const bool areShortcutsEnabled = !m_SceneDocument.context.isInputCaptured;
   bool isSaveRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal);
   // Undo and redo repeat while their keys are held. A text field being typed in takes these
   // keys for its own undo first: global routes only get what no focused item claims.
   const ImGuiInputFlags repeatFlags = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;
   bool isUndoRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, repeatFlags);
   bool isRedoRequested = areShortcutsEnabled && (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, repeatFlags) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, repeatFlags));
   // Unlike the others, these are the scene's only while one of its panels has the focus. Someone
   // pressing Delete in the asset browser or the console does not mean the selected entities, which
   // may not even be in view.
   const bool isSceneFocused = std::ranges::any_of(m_ScenePanels, &Panel::IsFocused);
   EntityCommand entityCommand = areShortcutsEnabled && isSceneFocused ? ReadEntityShortcuts(ImGuiInputFlags_RouteGlobal) : EntityCommand::None;
   if (const EntityCommand panelCommand = std::exchange(m_SceneDocument.context.entityCommand, EntityCommand::None); entityCommand == EntityCommand::None) {
      entityCommand = panelCommand;
   }
   // As in other engines' editors: Ctrl+P plays and stops, Ctrl+Shift+P pauses and resumes.
   bool isPlayToggleRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   bool isPauseToggleRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   // Ctrl+Alt+P advances a playing scene by one frame, as in Unity.
   bool isStepRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   // Alt+C switches a playing scene between the game and editor cameras, as Unreal's eject (F8)
   // does. An Alt combination rather than F8, which a game may want. It works while the game has
   // the keyboard too: it is how to step out and look around.
   bool isCameraToggleRequested = IsPlaying() && ImGui::Shortcut(ImGuiMod_Alt | ImGuiKey_C, ImGuiInputFlags_RouteGlobal);

   // The mark at the left end of the bar, centred in its height, as other applications put
   // their icon. It is part of the caption: dragging it moves the window.
   {
      const float markHeight = std::round(0.8f * barSize.y);
      const float markLeft = barMin.x + 8_lp;
      Branding::DrawMark(drawList, ImVec2(markLeft, barMin.y + std::round(0.5f * (barSize.y - markHeight))), markHeight);
      ImGui::Dummy(ImVec2(markLeft + Branding::GetMarkSize(markHeight).x + 4_lp - ImGui::GetCursorScreenPos().x, 0.0f));
   }

   // The menus are one stretch of the bar, recorded as a whole for the title bar.
   const float menusLeft = ImGui::GetCursorScreenPos().x;
   if (BeginMenuBarMenu("File")) {
      if (ImGui::MenuItem(PKZL_ICON_FILE_PLUS " New Scene")) {
         RequestLeaveScene(LeaveSceneRequest::Kind::NewScene);
      }
      if (ImGui::MenuItem(PKZL_ICON_FOLDER_OPEN " Open Scene...")) {
         m_FileAction = FileAction::Open;
      }
      ImGui::Separator();
      // A scene being played is not the one being edited, and saving it would keep whatever
      // playing did to it. Stop first.
      if (ImGui::MenuItem(PKZL_ICON_FLOPPY_DISK " Save Scene", "Ctrl+S", false, !IsPlaying())) {
         isSaveRequested = true;
      }
      if (ImGui::MenuItem(PKZL_ICON_FLOPPY_DISK_BACK " Save Scene As...", nullptr, false, !IsPlaying())) {
         m_FileAction = FileAction::SaveAs;
      }
      if (ImGui::MenuItem(PKZL_ICON_ARROW_COUNTER_CLOCKWISE " Revert Scene", nullptr, false, !IsPlaying() && !m_SceneDocument.path.empty() && IsSceneModified())) {
         TryFileAction([&] {
            RevertScene();
         });
      }
      ImGui::SetItemTooltip("Back to the scene as it was last saved. Undo brings the changes back.");
      ImGui::Separator();
      // Checked when this is the project's startup scene. A scene must have been saved to
      // become it, since the project refers to it by its file's id.
      const bool isStartupScene = IsStartupScene();
      if (ImGui::MenuItem(PKZL_ICON_FLAG " Startup Scene", nullptr, isStartupScene, !m_SceneDocument.sourceId.IsNull())) {
         TryFileAction([&] {
            SetStartupScene(isStartupScene ? AssetId() : m_SceneDocument.sourceId);
         });
      }
      ImGui::SetItemTooltip("The scene the project opens with");
      if (ImGui::MenuItem(PKZL_ICON_CAMERA " Capture Project Thumbnail")) {
         m_ThumbnailCapture.Request();
      }
      ImGui::SetItemTooltip("Saves the viewport's view as the picture the launcher shows for this project");
      if (ImGui::MenuItem(PKZL_ICON_PACKAGE " Package Game...", nullptr, false, !IsPackaging())) {
         m_FileAction = FileAction::Package;
      }
      ImGui::SetItemTooltip("Writes the project as a game that runs without the editor, into a folder of its own");
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_FOLDER_SIMPLE_MINUS " Close Project")) {
         RequestLeaveScene(LeaveSceneRequest::Kind::CloseProject);
      }
      ImGui::SetItemTooltip("Back to the launcher, to choose another project");
      if (ImGui::MenuItem(PKZL_ICON_SIGN_OUT " Exit")) {
         RequestLeaveScene(LeaveSceneRequest::Kind::Quit);
      }
      ImGui::EndMenu();
   }

   // Saving a scene that has never been saved asks where to save it.
   if (isSaveRequested && IsPlaying()) {
      m_Toasts.Show("The scene cannot be saved while it is playing. Stop it first (Ctrl+P).", ToastKind::Warning);
   } else if (isSaveRequested) {
      if (m_SceneDocument.path.empty()) {
         m_FileAction = FileAction::SaveAs;
      } else {
         TryFileAction([&] {
            SaveOpenScene();
         });
      }
   }

   // The menu items name the step they would undo or redo. The ### keeps each item's ID the
   // same as its label changes.
   if (BeginMenuBarMenu("Edit")) {
      const std::string undoLabel = std::format(PKZL_ICON_ARROW_U_UP_LEFT " Undo {}###Undo", m_SceneDocument.history.GetUndoDescription());
      if (ImGui::MenuItem(undoLabel.c_str(), "Ctrl+Z", false, m_SceneDocument.history.CanUndo())) {
         isUndoRequested = true;
      }
      const std::string redoLabel = std::format(PKZL_ICON_ARROW_U_UP_RIGHT " Redo {}###Redo", m_SceneDocument.history.GetRedoDescription());
      if (ImGui::MenuItem(redoLabel.c_str(), "Ctrl+Y", false, m_SceneDocument.history.CanRedo())) {
         isRedoRequested = true;
      }
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Entity")) {
         CreateEntity(m_SceneDocument.context, {});
      }
      if (ImGui::BeginMenu(PKZL_ICON_CUBE " Create Primitive")) {
         for (const PrimitiveShape shape : AllPrimitiveShapes) {
            if (ImGui::MenuItem(std::string(GetPrimitiveName(shape)).c_str())) {
               CreatePrimitive(m_SceneDocument.context, shape, {});
            }
         }
         ImGui::EndMenu();
      }
      ImGui::Separator();
      if (const EntityCommand chosen = DrawEntityCommandItems(m_SceneDocument.context); chosen != EntityCommand::None) {
         entityCommand = chosen;
      }
      ImGui::EndMenu();
   }

   if (isUndoRequested) {
      m_SceneDocument.Undo();
   } else if (isRedoRequested) {
      m_SceneDocument.Redo();
   } else if (!IsEditUnderWay()) {
      if (std::string message = RunEntityCommand(m_SceneDocument.context, entityCommand); !message.empty()) {
         m_Toasts.Show(std::move(message), ToastKind::Warning);
      }
   }

   if (BeginMenuBarMenu("View")) {
      for (const std::unique_ptr<Panel>& panel : m_Panels) {
         bool isOpen = panel->IsOpen();
         if (ImGui::MenuItem(panel->GetTitle().c_str(), nullptr, &isOpen)) {
            panel->SetOpen(isOpen);
         }
      }
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_LAYOUT " Reset Layout")) {
         m_IsLayoutResetRequested = true;
      }
      ImGui::Separator();
      // ImGui's own demo shows every widget it has, which is handy while building the editor.
      ImGui::MenuItem(PKZL_ICON_FLASK " ImGui Demo", nullptr, &m_IsDemoWindowOpen);
      ImGui::EndMenu();
   }

   DrawScriptsMenu();

   if (BeginMenuBarMenu("Play")) {
      if (ImGui::MenuItem(IsPlaying() ? PKZL_ICON_STOP " Stop###Play" : PKZL_ICON_PLAY " Play###Play", "Ctrl+P")) {
         isPlayToggleRequested = true;
      }
      if (ImGui::MenuItem(m_SceneDocument.world.IsPaused() ? PKZL_ICON_PLAY " Resume###Pause" : PKZL_ICON_PAUSE " Pause###Pause", "Ctrl+Shift+P", false, IsPlaying())) {
         isPauseToggleRequested = true;
      }
      if (ImGui::MenuItem(PKZL_ICON_SKIP_FORWARD " Step", "Ctrl+Alt+P", false, IsPlaying())) {
         isStepRequested = true;
      }
      ImGui::SetItemTooltip("Pause, and advance the scene by one frame");
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_CAMERA_ROTATE " Editor Camera", "Alt+C", IsPlaying() && !m_Viewport->IsGameCameraEnabled(), IsPlaying())) {
         isCameraToggleRequested = true;
      }
      ImGui::SetItemTooltip("Look around the playing scene with the editor camera, rather than through the game's");
      ImGui::EndMenu();
   }
   const float menusRight = ImGui::GetCursorScreenPos().x;
   titleBar.interactive.push_back({menusLeft, barMin.y, menusRight, barMax.y});

   // Switching to the editor camera gives the mouse back, since the editor camera needs it.
   // Switching back leaves it with the editor: a click in the viewport gives it to the game.
   if (isCameraToggleRequested) {
      const bool isGameCamera = !m_Viewport->IsGameCameraEnabled();
      m_Viewport->SetGameCameraEnabled(isGameCamera);
      if (!isGameCamera && m_SceneDocument.context.isInputCaptured) {
         ReleaseInput();
      }
   }

   const TitleBarRect playControls = DrawPlayControls(isPlayToggleRequested, isPauseToggleRequested, isStepRequested);
   titleBar.interactive.push_back(playControls);

   // The scene's name, muted, after the menus, as other editors show the open document. Only
   // when it fits before the play controls; the taskbar shows it anyway.
   {
      const std::string sceneName = IsSceneModified() ? m_SceneDocument.GetName() + "*" : m_SceneDocument.GetName();
      const float spacing = 16_lp;
      const ImVec2 textSize = ImGui::CalcTextSize(sceneName.c_str());
      if (menusRight + spacing + textSize.x + spacing <= playControls.minX) {
         drawList.AddText(ImVec2(menusRight + spacing, barMin.y + std::round(0.5f * (barSize.y - textSize.y))), ImGui::GetColorU32(Theme::TextMuted), sceneName.c_str());
      }
   }

   const float buttonsLeft = m_TitleBar.IsEnabled() ? m_TitleBar.DrawWindowButtons(titleBar, barMax.x, barMin.y, barSize.y) : barMax.x;
   const TitleBarRect status = DrawStatus(playControls.maxX, buttonsLeft);
   if (status.maxX > status.minX) {
      titleBar.interactive.push_back(status);
   }
   m_TitleBar.SetLayout(std::move(titleBar));

   // Like undo, these wait for an edit under way to finish, so that it is recorded in the
   // history it was started in. Starting or stopping play is safe here, before the panels
   // draw, for the same reason file actions are.
   if (!IsEditUnderWay()) {
      if (isPlayToggleRequested) {
         if (IsPlaying()) {
            Stop();
         } else {
            Play();
         }
      } else if (isPauseToggleRequested && IsPlaying()) {
         m_SceneDocument.world.SetPaused(!m_SceneDocument.world.IsPaused());
      } else if (isStepRequested) {
         StepFrame();
      }
   }

   ImGui::EndMainMenuBar();
}


// Making and opening scripts, and choosing the code editor that opens them. A custom editor's
// program and arguments are typed into the menu itself. Changing the choice marks ImGui's
// settings as needing saving, which saves it (see AddCodeEditorSettingsHandler).
void
Editor::DrawScriptsMenu() {
   if (!BeginMenuBarMenu("Scripts")) {
      return;
   }
   if (ImGui::MenuItem(PKZL_ICON_FILE_C_SHARP " New Script...")) {
      m_ScriptsPanel->RequestNewScript();
   }
   if (ImGui::MenuItem(PKZL_ICON_BRACKETS_CURLY " Open C# Project", nullptr, false, m_ScriptProject.Exists())) {
      OpenScriptProject();
   }
   ImGui::SetItemTooltip("Open the project's Scripts folder in the code editor");
   if (ImGui::MenuItem(PKZL_ICON_HAMMER " Build Scripts", nullptr, false, m_ScriptHost != nullptr && !m_ScriptProject.GetBuilder().IsBuilding())) {
      StartScriptBuild();
   }
   ImGui::SetItemTooltip("Build the scripts now. The editor builds them by itself whenever a file in the Scripts folder is saved, and reloads them, while playing too.");
   ImGui::Separator();

   if (ImGui::BeginMenu(PKZL_ICON_CODE " Code Editor")) {
      for (const CodeEditorKind kind : AllCodeEditorKinds) {
#ifndef _WIN32
         if (kind == CodeEditorKind::VisualStudio) {
            continue;
         }
#endif
         if (ImGui::MenuItem(GetCodeEditorKindName(kind), nullptr, m_CodeEditor.kind == kind)) {
            m_CodeEditor.kind = kind;
            ImGui::MarkIniSettingsDirty();
         }
      }
      if (m_CodeEditor.kind == CodeEditorKind::Custom) {
         ImGui::Separator();
         ImGui::TextDisabled("Placeholders: {file} {line} {column} {folder} {project} {solution}");
         const float width = ImGui::GetFontSize() * 28.0f;
         bool isChanged = false;
         ImGui::SetNextItemWidth(width);
         isChanged |= Widgets::TextValue("Program", m_CodeEditor.program, "Path to the editor's executable").isChanged;
         ImGui::SetNextItemWidth(width);
         isChanged |= Widgets::TextValue("File Arguments", m_CodeEditor.fileArguments).isChanged;
         ImGui::SetItemTooltip("For opening a file, such as: --line {line} {file}");
         ImGui::SetNextItemWidth(width);
         isChanged |= Widgets::TextValue("Project Arguments", m_CodeEditor.projectArguments).isChanged;
         ImGui::SetItemTooltip("For opening the scripts' project: {folder} for the Scripts folder, {project} for its .csproj, or {solution} for a solution in Library that keeps the IDE's files out of Scripts");
         if (isChanged) {
            ImGui::MarkIniSettingsDirty();
         }
      }
      ImGui::EndMenu();
   }
   ImGui::EndMenu();
}


// Play, pause and step buttons in the middle of the menu bar, where they are always to hand, as
// in other engines' editors. While playing, the play button becomes Stop and is filled with
// coral (Theme::Playing), so that it is obvious the scene is not the one being edited. The pause
// button is filled with the accent while paused, like any other toggle that is on.
TitleBarRect
Editor::DrawPlayControls(bool& isPlayToggleRequested, bool& isPauseToggleRequested, bool& isStepRequested) {
   const ImGuiStyle& style = ImGui::GetStyle();
   const float buttonSize = ImGui::GetFrameHeight();
   const float width = 3.0f * buttonSize + 2.0f * style.ItemSpacing.x;
   const float left = std::max(ImGui::GetCursorScreenPos().x, ImGui::GetWindowPos().x + std::round(0.5f * (ImGui::GetWindowWidth() - width)));
   // The buttons are a frame tall, centred in the taller bar. Each is placed explicitly: in the
   // bar's row, ImGui would put each at the top of the row, after the one before it.
   const float top = ImGui::GetWindowPos().y + std::round(0.5f * (ImGui::GetWindowHeight() - buttonSize));
   int buttonIndex = 0;
   const auto placeNextButton = [&] {
      ImGui::SetCursorScreenPos(ImVec2(left + static_cast<float>(buttonIndex++) * (buttonSize + style.ItemSpacing.x), top));
   };

   // The IDs are apart from the Play menu beside them, which would otherwise share the play
   // button's ID and take its clicks.
   placeNextButton();
   if (IsPlaying()) {
      const Widgets::IconButtonFill playingFill = {.color = Theme::Playing, .hoveredColor = Theme::PlayingHovered, .activeColor = Theme::PlayingActive};
      isPlayToggleRequested |= Widgets::IconButton("##StopButton", DuotoneIcons::Stop, "Stop playing, and put the scene back as it was (Ctrl+P)", true, playingFill);
   } else {
      isPlayToggleRequested |= Widgets::IconButton("##PlayButton", DuotoneIcons::Play, "Play the scene as the game would (Ctrl+P)");
   }

   const ScopedDisabled disabled(!IsPlaying());
   const char* pauseTooltip = m_SceneDocument.world.IsPaused() ? "Resume the scene (Ctrl+Shift+P)" : "Freeze the scene while it plays (Ctrl+Shift+P)";
   placeNextButton();
   isPauseToggleRequested |= Widgets::IconButton("##PauseButton", DuotoneIcons::Pause, pauseTooltip, m_SceneDocument.world.IsPaused());
   placeNextButton();
   isStepRequested |= Widgets::IconButton("##StepButton", DuotoneIcons::SkipForward, "Pause, and advance the scene by one frame (Ctrl+Alt+P)");
   return {left, top, left + width, top + buttonSize};
}


TitleBarRect
Editor::DrawStatus(const float leftX, const float rightX) {
   struct Status {
      std::string text;
      ImVec4 color;
      std::string tooltip;
   };
   std::vector<Status> statuses;
   if (m_AssetDatabase.IsCompiling()) {
      const CompileProgress progress = m_AssetDatabase.GetCompileProgress();
      statuses.push_back({std::format("Compiling assets {}/{}...", progress.importedCount, progress.sourceCount), Theme::TextMuted, "Sources are being compiled in the background. The assets they produce replace the ones in use once every source is done."});
   }
   if (IsPackaging()) {
      statuses.push_back({"Packaging game...", Theme::TextMuted, "The game is being packaged: its assets compiled, its scripts built in Release, and its files copied. A toast says where it is when it is done."});
   }
   const bool isBuilding = m_ScriptProject.GetBuilder().IsBuilding();
   if (isBuilding) {
      statuses.push_back({"Building scripts...", Theme::TextMuted, "The scripts changed, and are being built. They are loaded when the build finishes, and replace the running ones if the game is playing."});
   } else if (m_HasScriptBuildFailed) {
      statuses.push_back({"Scripts failed to build", Theme::Warning, "The latest build of the scripts failed, so the scripts loaded before carry on. The errors are in the console."});
   }
   if (std::string change = DescribeFileChange(m_SceneDocument.file); !change.empty()) {
      const bool isMissing = m_SceneDocument.file.GetChange() == FileChange::Missing;
      statuses.push_back({isMissing ? "Scene file missing" : "Scene file changed", Theme::Warning, std::move(change)});
   }
   if (statuses.empty()) {
      return {};
   }

   const ImGuiStyle& style = ImGui::GetStyle();
   float width = 0.0f;
   for (const Status& status : statuses) {
      width += ImGui::CalcTextSize(status.text.c_str()).x + 2.0f * style.ItemSpacing.x;
   }
   // Placed explicitly, like the play controls, and centred in the bar's height. Each text is an
   // item of its own, for its tooltip.
   const float barTop = ImGui::GetWindowPos().y;
   const float barHeight = ImGui::GetWindowHeight();
   const float left = std::max(leftX, rightX - width);
   float x = left;
   ImDrawList& drawList = *ImGui::GetWindowDrawList();
   for (size_t i = 0; i < statuses.size(); ++i) {
      const Status& status = statuses[i];
      const ImVec2 textSize = ImGui::CalcTextSize(status.text.c_str());
      const ImVec2 textPos(x + style.ItemSpacing.x, barTop + std::round(0.5f * (barHeight - textSize.y)));
      ImGui::SetCursorScreenPos(textPos);
      const ScopedId id(static_cast<int>(i));
      ImGui::InvisibleButton("##Status", textSize);
      ImGui::SetItemTooltip("%s", status.tooltip.c_str());
      drawList.AddText(textPos, ImGui::GetColorU32(status.color), status.text.c_str());
      x += textSize.x + 2.0f * style.ItemSpacing.x;
   }
   return {left, barTop, x, barTop + barHeight};
}


// Shows the file dialog that a menu item asked for, and acts on the file chosen.
//
// Menu items only record the action, and the dialog is shown here, after the menu bar has been
// drawn, rather than from inside the menu: the dialog blocks until it is closed, and the menu
// would otherwise be left half built for that time.
//
// While a native dialog is open, the editor's window receives no input, so ImGui never hears
// about keys and buttons released over the dialog: the Ctrl of Ctrl+S, or the mouse button that
// clicked the dialog's OK. ImGui would go on thinking they were held down. Its input state is
// cleared afterwards so that it starts afresh.
//
// Opening a scene replaces the one open, so it is a leave request, asking about unsaved changes
// first. A prefab opens in the prefab editor, which asks about its own, and leaves the scene be.
void
Editor::RunFileAction() {
   const auto openScene = [this](const std::filesystem::path& path) {
      if (path.extension() == PrefabFileExtension) {
         TryFileAction([&] {
            OpenScene(path);
         });
      } else {
         RequestLeaveScene(LeaveSceneRequest::Kind::OpenScene, path);
      }
   };
   if (const std::optional<std::filesystem::path> scene = std::exchange(m_SceneOpenRequest, std::nullopt)) {
      if (IsPlaying() && scene->extension() != PrefabFileExtension) {
         m_Toasts.Show("Stop playing before opening another scene", ToastKind::Warning);
      } else {
         openScene(*scene);
      }
   }

   // Whether a dialog may have been shown, leaving ImGui's input state stale.
   bool isInputStale = false;
   if (const FileAction action = std::exchange(m_FileAction, FileAction::None); action != FileAction::None) {
      isInputStale = true;
      static constexpr std::array sceneFilters = {FileFilter{.name = "Pikzel scene or prefab", .extensions = "pkscene,pkprefab"}};
      const std::filesystem::path sceneDirectory = m_SceneDocument.path.empty() ? m_AssetDatabase.GetAssetsDirectory() : m_SceneDocument.path.parent_path();
      TryFileAction([&] {
         switch (action) {
            case FileAction::Open:
               if (const auto path = m_FileDialogs.Open(sceneFilters, sceneDirectory)) {
                  openScene(*path);
               }
               break;
            case FileAction::SaveAs:
               SaveSceneAs();
               break;
            case FileAction::Package:
               AskToPackage();
               break;
            case FileAction::None:
               break;
         }
      });
   }

   if (m_LeaveSceneRequest && m_LeaveSceneRequest->answer == LeaveSceneRequest::Answer::Save) {
      isInputStale = true;
   }
   RunLeaveSceneRequest();

   if (isInputStale) {
      ImGuiIO& io = ImGui::GetIO();
      io.ClearInputKeys();
      io.ClearInputMouse();
   }
}


// The dock space covers the window below the menu bar, and panels dock into it.
//
// ImGui saves the layout when the editor closes and restores it next time, so the default
// layout is only built when there is none: on the very first run, after the settings file is
// deleted, or after View > Reset Layout removes the saved one.
void
Editor::DrawDockSpace() {
   const ImGuiID dockSpaceId = ImGui::GetID("EditorDockSpace");
   const ImGuiViewport* viewport = ImGui::GetMainViewport();

   if (m_IsLayoutResetRequested) {
      m_IsLayoutResetRequested = false;
      // Removing the dock space's node tree undocks every window in it, and the default layout
      // below is then built afresh. Each panel goes back to being open or closed as it is by
      // default: the graph panel and clip viewer start closed, until there is something to show.
      ImGui::DockBuilderRemoveNode(dockSpaceId);
      for (const std::unique_ptr<Panel>& panel : m_Panels) {
         panel->SetOpen(panel->IsOpenByDefault());
      }
   }

   if (ImGui::DockBuilderGetNode(dockSpaceId) == nullptr) {
      ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
      ImGui::DockBuilderSetNodeSize(dockSpaceId, viewport->WorkSize);

      // Hierarchy above properties on the left, the asset browser and console along the bottom
      // of the rest, and the viewport filling what remains.
      ImGuiID center = dockSpaceId;
      ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22f, nullptr, &center);
      const ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.5f, nullptr, &left);
      const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.25f, nullptr, &center);
      ImGui::DockBuilderDockWindow("###Hierarchy", left);
      ImGui::DockBuilderDockWindow("###Properties", leftBottom);
      ImGui::DockBuilderDockWindow("###Assets", bottom);
      ImGui::DockBuilderDockWindow("###Console", bottom);
      ImGui::DockBuilderDockWindow("###Scripts", bottom);
      // Editors and viewers share the centre with the viewport, as tabs behind it.
      ImGui::DockBuilderDockWindow("###Graph", center);
      ImGui::DockBuilderDockWindow("###Ragdoll Editor", center);
      ImGui::DockBuilderDockWindow("###Bone Mask", center);
      ImGui::DockBuilderDockWindow("###Clip Viewer", center);
      ImGui::DockBuilderDockWindow("###Material Editor", center);
      ImGui::DockBuilderDockWindow("###Asset Viewer", center);
      ImGui::DockBuilderDockWindow("###Prefab Editor", center);
      ImGui::DockBuilderDockWindow("###Viewport", center);

      // A node holding a single panel does not need a tab bar, so it starts hidden, which
      // leaves a little more room for the contents. Hidden rather than removed: the small
      // triangle in the node's corner brings it back, for dragging the panel somewhere else.
      // The bottom node keeps its tab bar, which the asset browser and console share, and so
      // does the centre, which the viewport shares with the editors and viewers.
      for (const ImGuiID node : {left, leftBottom}) {
         ImGui::DockBuilderGetNode(node)->LocalFlags |= ImGuiDockNodeFlags_HiddenTabBar;
      }
      ImGui::DockBuilderFinish(dockSpaceId);
      m_IsViewportFocusRequested = true;
   }

   ImGui::DockSpaceOverViewport(dockSpaceId, viewport);
}

}
