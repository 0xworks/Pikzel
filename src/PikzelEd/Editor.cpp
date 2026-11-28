#include "PikzelEd/Editor.h"
#include "Pikzel/Animation/AnimationNodes.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/JiggleBones.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/AssetReferences.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/Panels/AssetBrowserPanel.h"
#include "PikzelEd/Panels/BoneMaskEditorPanel.h"
#include "PikzelEd/Panels/ClipViewerPanel.h"
#include "PikzelEd/Panels/CollisionLayersPanel.h"
#include "PikzelEd/Panels/ConsolePanel.h"
#include "PikzelEd/Panels/GraphPanel.h"
#include "PikzelEd/Panels/HierarchyPanel.h"
#include "PikzelEd/Panels/InputPanel.h"
#include "PikzelEd/Panels/AssetViewerPanel.h"
#include "PikzelEd/Panels/MaterialEditorPanel.h"
#include "PikzelEd/Panels/PropertiesPanel.h"
#include "PikzelEd/Panels/RagdollEditorPanel.h"
#include "PikzelEd/Panels/ScriptsPanel.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/PhysicsDebugLines.h"
#include "PikzelEd/TransformGizmo.h"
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

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <iterator>
#include <numbers>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

// The graphs the graph panel's New menu makes.
constexpr std::array s_NewGraphKinds = {
   NewGraphKind{.label = "Animation Graph", .kind = AnimationGraphKind},
};


// Direct midday sunlight is around 100,000 lux. The SkyLight component's defaults are a
// clear sky to go with it.
constexpr float s_SunIlluminance = 100'000.0f;


// The colors the viewport draws IK with (see AddIKLines), linear.
constexpr std::array<float, 4> s_IKReachedColor = {0.2f, 0.9f, 0.3f, 1.0f};
constexpr std::array<float, 4> s_IKMissedColor = {1.0f, 0.25f, 0.2f, 1.0f};
constexpr std::array<float, 4> s_IKTargetColor = {0.1f, 0.85f, 1.0f, 1.0f};
constexpr std::array<float, 4> s_IKPoleColor = {1.0f, 0.3f, 0.9f, 1.0f};
// Foot placement rays: grey where they found nothing, and the ground's normal where they hit.
constexpr std::array<float, 4> s_FootRayColor = {0.6f, 0.6f, 0.6f, 1.0f};
constexpr std::array<float, 4> s_FootNormalColor = {1.0f, 0.85f, 0.2f, 1.0f};
// Jiggle chains, and the colliders they are kept out of.
constexpr std::array<float, 4> s_JiggleChainColor = {1.0f, 0.55f, 0.1f, 1.0f};
constexpr std::array<float, 4> s_JiggleColliderColor = {0.5f, 0.5f, 1.0f, 1.0f};


// Adds a cross of three lines, along the world axes, centred on the point.
void
AddCross(std::vector<DebugLine>& lines, const rtm::vector4f& centre, const float size, const std::array<float, 4>& color) {
   for (const rtm::vector4f axis : {rtm::vector_set(size, 0.0f, 0.0f), rtm::vector_set(0.0f, size, 0.0f), rtm::vector_set(0.0f, 0.0f, size)}) {
      lines.push_back({.from = rtm::vector_sub(centre, axis), .to = rtm::vector_add(centre, axis), .color = color});
   }
}


// Adds lines showing what each IK node of every playing graph solved: each chain as posed, joint
// to joint, in a color saying whether it reached; a cross on its target; and a cross on its pole,
// with a line to it from the chain's middle joint, the one the pole bends. Crosses are sized
// by the chain, so they read the same on a character of any size.
void
AddIKLines(const Scene& scene, const AnimationSystem& animation, std::vector<DebugLine>& lines) {
   scene.Each<const Animator>([&](const Entity entity, const Animator&) {
      for (const IKDebugChain& chain : animation.InspectIK(scene, entity)) {
         float length = 0.0f;
         for (std::size_t i = 1; i < chain.joints.size(); ++i) {
            const std::array<float, 4>& color = chain.isReached ? s_IKReachedColor : s_IKMissedColor;
            lines.push_back({.from = chain.joints[i - 1], .to = chain.joints[i], .color = color});
            length += rtm::vector_distance3(chain.joints[i - 1], chain.joints[i]);
         }
         // A single joint (an Aim IK of one) has no length to go by: use the distance to its target.
         if (chain.joints.size() == 1) {
            length = rtm::vector_distance3(chain.joints[0], chain.target);
         }
         const float crossSize = std::max(0.05f * length, 0.005f);
         AddCross(lines, chain.target, crossSize, s_IKTargetColor);
         if (chain.pole && !chain.joints.empty()) {
            AddCross(lines, *chain.pole, crossSize, s_IKPoleColor);
            lines.push_back({.from = chain.joints[chain.joints.size() / 2], .to = *chain.pole, .color = s_IKPoleColor});
         }
      }
   });
}


// Adds lines showing what each FootPlacement's rays found: each ray, from above the ankle down to
// where it hit the ground (or as far as it looked), a cross where it hit, and the ground's normal
// there. In metres, as rays are cast in world space.
void
AddFootPlacementLines(const Scene& scene, const FootPlacementSystem& footPlacement, std::vector<DebugLine>& lines) {
   scene.Each<const FootPlacement>([&](const Entity entity, const FootPlacement&) {
      for (const FootPlacementRay& ray : footPlacement.Inspect(scene, entity)) {
         lines.push_back({.from = ray.origin, .to = ray.hit.value_or(ray.end), .color = s_FootRayColor});
         if (ray.hit) {
            AddCross(lines, *ray.hit, 0.03f, s_IKTargetColor);
            lines.push_back({.from = *ray.hit, .to = rtm::vector_add(*ray.hit, rtm::vector_mul(ray.normal, 0.25f)), .color = s_FootNormalColor});
         }
      }
   });
}


// Adds a wireframe sphere: a circle in each plane of the world axes.
void
AddWireSphere(std::vector<DebugLine>& lines, const rtm::vector4f& centre, const float radius, const std::array<float, 4>& color) {
   constexpr int segmentCount = 16;
   for (int plane = 0; plane < 3; ++plane) {
      rtm::vector4f previous = centre;
      for (int segment = 0; segment <= segmentCount; ++segment) {
         const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(segment) / static_cast<float>(segmentCount);
         const float a = radius * std::cos(angle);
         const float b = radius * std::sin(angle);
         const rtm::vector4f offset = plane == 0 ? rtm::vector_set(a, b, 0.0f) : plane == 1 ? rtm::vector_set(0.0f, a, b)
                                                                                            : rtm::vector_set(a, 0.0f, b);
         const rtm::vector4f point = rtm::vector_add(centre, offset);
         if (segment > 0) {
            lines.push_back({.from = previous, .to = point, .color = color});
         }
         previous = point;
      }
   }
}


// Adds lines showing each JiggleBones character's chains as simulated, joint to joint out to the
// tip, a cross on each joint, and its colliders: a sphere at each end of a capsule, and the line
// between them.
void
AddJiggleLines(const Scene& scene, const JiggleSystem& jiggle, std::vector<DebugLine>& lines) {
   scene.Each<const JiggleBones>([&](const Entity entity, const JiggleBones&) {
      const JiggleDebug debug = jiggle.Inspect(scene, entity);
      for (const std::vector<rtm::vector4f>& chain : debug.chains) {
         for (std::size_t i = 1; i < chain.size(); ++i) {
            lines.push_back({.from = chain[i - 1], .to = chain[i], .color = s_JiggleChainColor});
            AddCross(lines, chain[i], std::max(0.1f * rtm::vector_distance3(chain[i - 1], chain[i]), 0.003f), s_JiggleChainColor);
         }
      }
      for (const JiggleCollider& collider : debug.colliders) {
         AddWireSphere(lines, collider.start, collider.radius, s_JiggleColliderColor);
         if (rtm::vector_distance3(collider.start, collider.end) > 1e-4f) {
            AddWireSphere(lines, collider.end, collider.radius, s_JiggleColliderColor);
            lines.push_back({.from = collider.start, .to = collider.end, .color = s_JiggleColliderColor});
         }
      }
   });
}


// Adds a sun: a directional light from high in the sky and to one side, slightly warm. It
// shines down its entity's -Z axis, so the entity is turned to point -Z along the sunlight:
// by the shortest rotation from -Z to that direction, about their cross product (see
// examples/ModelViewer for the derivation).
void
AddSun(Scene& scene) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(rtm::vector_set(-0.4f, -0.8f, -0.45f));
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);

   const Entity sun = scene.CreateEntity("Sun");
   scene.Get<Transform>(sun).Rotation = rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
   scene.Add<Light>(sun, Light{.Type = LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = s_SunIlluminance});
}


// Adds the sky: a SkyLight with its defaults, a simple sky to go with the sun, which the
// user can give a panorama.
void
AddSky(Scene& scene) {
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"));
}


// Runs action, logging any exception as an error rather than letting it end the program: a
// file that fails to open or save is something to tell the user about, not a fatal error.
template<typename Action>
void
TryFileAction(Action&& action) {
   try {
      action();
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}


// Whether a widget is held, or the gizmo dragged: an edit that will be recorded for undo when
// it ends. Undoing in the middle of one would restore an earlier state underneath it.
bool
IsEditUnderWay() {
   return ImGui::IsAnyItemActive() || TransformGizmo::IsAnyUsing();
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
, m_ThumbnailCapture(m_Device, m_SceneRenderer, m_AssetDatabase.GetProjectDirectory())
, m_ScriptProject(m_AssetDatabase.GetProjectDirectory())
, m_World(m_AssetManager, m_FrameJobs, m_ProjectSettings.inputActions)
, m_Context{.scene = m_World.GetScene(), .components = m_Components, .history = m_History, .assetDatabase = m_AssetDatabase, .assetManager = m_AssetManager, .prefabs = m_Prefabs, .collisionLayers = m_ProjectSettings.collisionLayers, .scriptClasses = m_ScriptClasses, .scriptClassDescriptions = m_ScriptClassDescriptions}
, m_FileDialogs(m_Window) {
   AddPrimitiveAssets(m_AssetManager);
   RegisterSceneComponents(m_Components);
   RegisterPhysicsComponents(m_Components);
   RegisterGameplayComponents(m_Components);
   RegisterScriptComponents(m_Components);
   AddGameplaySystems(m_World);
   m_World.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
   m_World.SetFixedDeltaTime(1.0f / m_ProjectSettings.fixedUpdateRate);
   // The graphs edited here are those the engine runs: animation graphs, so far.
   RegisterAnimationNodes(m_GraphNodes);
   // The editor previews the scene while it is edited, and simulates it only while playing.
   m_World.SetSimulating(false);

   auto viewport = std::make_unique<ViewportPanel>(m_Device, m_ImGui.GetRenderer(), m_SceneRenderer, m_World.GetCameras(), m_World.GetJiggle(), m_SwapChain.GetFramesInFlight());
   m_Viewport = viewport.get();
   m_Panels.push_back(std::move(viewport));
   m_Panels.push_back(std::make_unique<HierarchyPanel>());
   m_Panels.push_back(std::make_unique<PropertiesPanel>(m_World.GetAnimation(), [this](const std::string& className) {
      OpenScriptClass(className);
   }));
   // Before compiling and loading, so the console shows what they log.
   m_Panels.push_back(std::make_unique<ConsolePanel>([this](const SourceLocation& location) {
      OpenInCodeEditor(location);
   }));
   // After the console, so that it shows why, if .NET cannot be started. Scripts run after the
   // engine's own gameplay, as a game's systems do.
   try {
      m_ScriptHost = std::make_unique<ScriptHost>();
      auto scriptSystem = std::make_unique<ScriptSystem>(*m_ScriptHost, m_Components);
      m_ScriptSystem = scriptSystem.get();
      m_Context.scriptSystem = m_ScriptSystem;
      m_World.AddGameplaySystem(std::move(scriptSystem));
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("C# scripting is unavailable: {}", e.what());
   }
   m_Panels.push_back(std::make_unique<InputPanel>(m_World));
   m_Panels.push_back(std::make_unique<CollisionLayersPanel>([this](const CollisionLayers& layers) {
      SetCollisionLayers(layers);
   }));
   // A saved graph is a changed source: compiling it reloads it into the scene.
   auto graphPanel = std::make_unique<GraphPanel>(m_GraphNodes, s_NewGraphKinds, m_AssetDatabase, m_World.GetAnimation(), m_FileDialogs, [this] {
      CompileChangedAssets();
   });
   GraphPanel* graphs = graphPanel.get();
   auto clipViewer = std::make_unique<ClipViewerPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_FrameJobs, m_AssetDatabase, m_SwapChain.GetFramesInFlight(), [this](const AssetId source) {
      CompileAssets({&source, 1});
   });
   m_ClipViewer = clipViewer.get();
   auto materialEditor = std::make_unique<MaterialEditorPanel>(
      m_Device,
      m_ImGui.GetRenderer(),
      m_AssetManager,
      m_AssetDatabase,
      m_SwapChain.GetFramesInFlight(),
      [this](const AssetId source) {
         CompileAssets({&source, 1});
      }
   );
   m_MaterialEditor = materialEditor.get();
   auto ragdollEditor = std::make_unique<RagdollEditorPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_AssetDatabase, m_World.GetAnimation(), m_SwapChain.GetFramesInFlight(), [this](const AssetId source) {
      CompileAssets({&source, 1});
   });
   m_RagdollEditor = ragdollEditor.get();
   auto boneMaskEditor = std::make_unique<BoneMaskEditorPanel>(m_AssetDatabase, [this](const AssetId source) {
      CompileAssets({&source, 1});
   });
   m_BoneMaskEditor = boneMaskEditor.get();
   auto assetViewer = std::make_unique<AssetViewerPanel>(m_Device, m_ImGui.GetRenderer(), m_AssetManager, m_AssetDatabase, m_SwapChain.GetFramesInFlight());
   m_AssetViewer = assetViewer.get();
   auto assetBrowser = std::make_unique<AssetBrowserPanel>(
      m_Device,
      m_ImGui.GetRenderer(),
      m_AssetManager,
      m_AssetDatabase,
      m_GraphNodes,
      s_NewGraphKinds,
      m_SwapChain.GetFramesInFlight(),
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
   if (!settings.scenePath.empty()) {
      OpenScene(settings.scenePath);
   } else if (!m_ProjectSettings.startupScene.IsNull()) {
      try {
         const AssetSource* startupScene = m_AssetDatabase.FindSource(m_ProjectSettings.startupScene);
         if (startupScene == nullptr) {
            throw std::runtime_error(std::format("There is no scene with id {} in the project: it may have been deleted, or moved without its .meta file.", m_ProjectSettings.startupScene));
         }
         OpenScene(m_AssetDatabase.GetAssetsDirectory() / startupScene->path);
      } catch (const std::exception& e) {
         PKZL_LOG_ERROR("The project's startup scene could not be opened. {}", e.what());
         NewScene();
      }
   } else {
      NewScene();
   }

   // Exposed for the sun, as a photographer with an incident light meter would. Scenes lit by
   // their own lights may need the exposure adjusting in the viewport.
   m_Viewport->SetEv100(ComputeMeteredEv100(s_SunIlluminance));
}


Editor::~Editor() {
   // Frames in flight may still be using GPU objects that the members' destructors release.
   m_Device.WaitIdle();
   m_ThumbnailCapture.SavePending();
}


EditorExit
Editor::Run() {
   while (!m_Window.ShouldClose() && !m_ExitRequest) {
      // Each pass round the loop is a frame, minimised ones included (see docs/Profiling.md).
      PKZL_PROFILE_FRAME();
      Window::PollEvents();

      // Sources may have been changed by other programs while the editor was in the
      // background. Checking only when it comes back keeps the check off every frame.
      const bool isFocused = m_Window.IsFocused();
      if (isFocused && !m_WasFocused) {
         ReloadProjectSettings();
         CompileChangedAssets();
      }
      m_WasFocused = isFocused;
      // Here, between frames, as a reload must be: no panel is drawing the database's sources,
      // and no script is running.
      UpdateAssetCompile();
      UpdateScripts();

      if (m_Window.IsMinimized()) {
         if (m_Context.isInputCaptured) {
            ReleaseInput();
         }
         Window::WaitEvents();
         continue;
      }

      // Read every frame, even when the game is not given it, so that presses made while the
      // editor has the input do not reach the game later.
      InputFrame windowInput = m_Window.ConsumeInputFrame();

      const bool isEscapePressed = windowInput.keysPressed[static_cast<size_t>(Key::Escape)];
      // Looking around with the editor camera, a click selects, as it does while editing.
      m_Viewport->SetCapturesOnClick(IsPlaying() && !m_World.IsPaused() && !m_Context.isInputCaptured && m_Viewport->IsGameCameraEnabled());
      m_ImGui.BeginFrame();
      DrawUi();
      UpdateInputCapture(isEscapePressed);
      // Escape belongs to the editor while the game has the input: it is how to get it back.
      // F8 too, which switches between the game and editor cameras (see DrawMenuBar).
      for (const Key key : {Key::Escape, Key::F8}) {
         windowInput.keysDown[static_cast<size_t>(key)] = false;
         windowInput.keysPressed[static_cast<size_t>(key)] = false;
      }

      const auto now = std::chrono::steady_clock::now();
      const float deltaTime = std::chrono::duration<float>(now - m_LastFrameTime).count();
      m_LastFrameTime = now;
      // After the UI, which decides who has the input this frame.
      UpdateScene(RouteGameInput(std::move(windowInput)), deltaTime);
      m_MaterialEditor->StopEditingIfClosed();

      auto frame = m_SwapChain.BeginFrame();
      if (!frame) {
         m_ImGui.EndFrame();
         continue;
      }
      std::vector<DebugLine> debugLines;
      if (m_Viewport->IsIKViewEnabled()) {
         AddIKLines(m_World.GetScene(), m_World.GetAnimation(), debugLines);
         AddFootPlacementLines(m_World.GetScene(), m_World.GetFootPlacement(), debugLines);
         AddJiggleLines(m_World.GetScene(), m_World.GetJiggle(), debugLines);
      }
      if (m_Viewport->IsPhysicsViewEnabled()) {
         AddPhysicsLines(m_World.GetScene(), m_World.GetPhysics(), debugLines);
         AddRagdollLines(m_World.GetScene(), m_World.GetRagdolls(), debugLines);
      }
      if (m_Viewport->IsScriptViewEnabled() && m_ScriptSystem) {
         const std::span<const DebugLine> scriptLines = m_ScriptSystem->GetDebugLines();
         debugLines.insert(debugLines.end(), scriptLines.begin(), scriptLines.end());
      }
      m_Viewport->Render(m_World.GetScene(), debugLines, frame->commandList, frame->inFlightIndex);
      m_ThumbnailCapture.Render(m_World.GetScene(), m_Viewport->GetSceneView(m_World.GetScene()), frame->commandList, frame->inFlightIndex);
      m_ClipViewer->Render(frame->commandList, frame->inFlightIndex);
      m_MaterialEditor->Render(frame->commandList, frame->inFlightIndex);
      m_AssetViewer->Render(frame->commandList, frame->inFlightIndex);
      m_RagdollEditor->Render(frame->commandList, frame->inFlightIndex);
      m_AssetBrowser->RenderThumbnails(frame->commandList, frame->inFlightIndex);
      m_ImGui.Render(*frame);
      m_SwapChain.EndFrame();
   }
   return m_ExitRequest.value_or(EditorExit::Quit);
}


void
Editor::NewScene() {
   Scene scene;
   AddSun(scene);
   AddSky(scene);
   SetScene(std::move(scene), {});
}


void
Editor::OpenScene(const std::filesystem::path& path) {
   CheckSceneIsInProject(m_AssetDatabase, path);
   SetScene(LoadScene(path, m_Components), ToAbsolute(path));
   PKZL_LOG_INFO("Opened scene '{}' ({} entities)", Filesystem::ToUtf8(m_ScenePath), m_World.GetScene().GetEntityCount());
   // The scene is open by now, so a .meta that cannot be read only leaves it without an id: it
   // cannot become the startup scene until that is fixed.
   TryFileAction([&] {
      m_SceneId = m_AssetDatabase.ReadOrCreateSourceId(m_ScenePath);
   });
}


void
Editor::SaveScene(const std::filesystem::path& path) {
   CheckSceneIsInProject(m_AssetDatabase, path);
   const std::filesystem::path absolutePath = ToAbsolute(path);
   // A prefab is a scene with one root (see Scene/Prefab.h): one that has more or fewer would
   // fail to compile, so it is not saved.
   if (absolutePath.extension() == PrefabFileExtension) {
      try {
         GetPrefabRoot(m_World.GetScene());
      } catch (const std::exception& e) {
         throw std::runtime_error(std::format("Not saved: {}", e.what()));
      }
   }
   // What each instance has changed is found now, against the prefab it follows, so that it is
   // saved with the scene.
   RecordAllPrefabOverrides();
   Pikzel::SaveScene(m_World.GetScene(), m_Components, absolutePath);
   m_ScenePath = absolutePath;
   UpdateTitle();
   PKZL_LOG_INFO("Saved scene to '{}'", Filesystem::ToUtf8(m_ScenePath));

   // The scene has been saved by now, so failing to give it an id, or to record it as the startup
   // scene, is reported but does not fail the save.
   m_SceneId = {};
   TryFileAction([&] {
      m_SceneId = m_AssetDatabase.ReadOrCreateSourceId(m_ScenePath);
   });
   if (m_SceneId.IsNull()) {
      return;
   }
   // A saved scene is a changed source. Asked for by id as well as by a refresh, so that it is
   // compiled again even if a compile running now read it before it was saved, and stamped it
   // after; a scene saved for the first time is found by the refresh.
   CompileChangedAssets();
   CompileAssets({&m_SceneId, 1});

   // A project's first scene is almost always the one it should open with. Later scenes
   // become the startup scene only when the user says so, from the File menu. A prefab is not
   // a scene to open with.
   if (m_ProjectSettings.startupScene.IsNull() && !IsEditingPrefab()) {
      TryFileAction([&] {
         SetStartupScene(m_SceneId);
      });
   }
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
      PKZL_LOG_INFO("The project's startup scene is now '{}'", Filesystem::ToUtf8(m_ScenePath.filename()));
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
      PKZL_LOG_WARN("The project's startup scene '{}' is not in the project, so it has none. Choose one from the File menu.", Filesystem::ToUtf8(m_ProjectSettings.formerStartupScene.generic_u8string()));
      m_ProjectSettings.formerStartupScene.clear();
      return;
   }
   TryFileAction([&] {
      SetStartupScene(scene->id);
   });
}


bool
Editor::IsStartupScene() const {
   return !m_SceneId.IsNull() && m_SceneId == m_ProjectSettings.startupScene;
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
   if (const std::optional<std::filesystem::path> scenePath = m_ScenePath.empty() ? std::nullopt : reparent(m_ScenePath)) {
      m_ScenePath = *scenePath;
      UpdateTitle();
   }
}


void
Editor::SetScene(Scene scene, std::filesystem::path path) {
   // A scene being played is replaced along with the rest: there is nothing left to stop.
   DiscardPlay();

   // Assets the old scene used and the new one does not are released, rather than kept
   // loaded for the rest of the session. Loading waits for everything the scene uses, so it
   // can be framed by the bounds of its meshes. The world does the same for its animation
   // assets, and poses the new scene.
   m_SceneRenderer.ReleaseAssets();
   // The scene's prefab instances are brought up to date with their prefabs as compiled now,
   // which may have changed since the scene was saved. The prefabs they follow are loaded afresh
   // for the new scene.
   m_Prefabs.Clear();
   m_PendingPrefabUpdates.clear();
   const auto findPrefab = [&](const AssetId id) {
      return m_Prefabs.Find(id);
   };
   if (UpdatePrefabInstances(scene, m_Components, findPrefab) > 0) {
      scene.UpdateWorldTransforms();
   }
   // m_Context refers to the world's scene, which stays the same object: only its contents are
   // replaced. Entity handles from the old scene mean nothing in the new one, so the selection
   // goes.
   m_World.SetScene(std::move(scene));
   m_ScenePath = std::move(path);
   m_SceneId = {};
   m_Context.selection = {};
   m_History.Clear();
   m_SceneRenderer.LoadAssets(m_World.GetScene());
   if (const std::optional<BoundingBox> bounds = m_SceneRenderer.ComputeBounds(m_World.GetScene())) {
      m_Viewport->FrameBounds(*bounds);
   }
   UpdateTitle();
}


void
Editor::ReloadProjectSettings() {
   try {
      m_ProjectSettings = LoadProjectSettings(m_AssetDatabase.GetProjectDirectory());
      m_World.SetInputActions(m_ProjectSettings.inputActions);
      m_World.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
      m_World.SetFixedDeltaTime(1.0f / m_ProjectSettings.fixedUpdateRate);
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{} The settings loaded before are still in use.", e.what());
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
      PKZL_LOG_ERROR("{}", e.what());
      return;
   }
   m_ProjectSettings = std::move(settings);
   m_World.GetPhysics().SetCollisionLayers(m_ProjectSettings.collisionLayers);
}


void
Editor::StartScriptBuild() {
   ScriptBuilder& builder = m_ScriptProject.GetBuilder();
   if (m_ScriptHost && builder.HasScripts() && !builder.IsBuilding()) {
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
   // A change saved during a build is built once that build has been dealt with.
   if (!builder.IsBuilding() && builder.PollForChanges()) {
      builder.StartBuild();
   }
}


void
Editor::FinishScriptBuild(const ScriptBuildResult& result) {
   LogScriptBuildResult(result);
   m_HasScriptBuildFailed = !result.isSuccess;
   if (result.isSuccess) {
      const std::optional<ScriptLoadResult> load = m_ScriptSystem->ReloadScripts(result.assemblyPath);
      if (load) {
         m_AreScriptsLoaded = true;
         m_ScriptClasses = m_ScriptHost->GetScriptClasses();
         m_ScriptClassDescriptions = m_ScriptHost->GetScriptClassDescriptions();
         if (IsPlaying()) {
            PKZL_LOG_INFO("Reloaded scripts while playing: {} carried over, {} new, {} missing their class, {} failed", load->restoredCount, load->createdCount, load->missingCount, load->failedCount);
         }
         // An earlier build's copy can go once nothing is loaded from it.
         if (load->isPreviousUnloaded) {
            m_ScriptProject.GetBuilder().RemoveUnusedCopies(result.assemblyPath);
         }
      } else {
         m_HasScriptBuildFailed = true;
         PKZL_LOG_ERROR("The rebuilt scripts could not be loaded (see above){}", m_AreScriptsLoaded ? ": the scripts loaded before carry on" : "");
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
      PKZL_LOG_ERROR("No source file in the project's Scripts folder declares class '{}'", className);
   }
}


void
Editor::OpenScriptProject() {
   TryFileAction([&] {
      const std::filesystem::path solution = m_ScriptProject.PrepareSolution();
      OpenProjectInCodeEditor(m_CodeEditor, {.folder = m_ScriptProject.GetScriptsDirectory(), .projectFile = m_ScriptProject.FindProjectFile(), .solutionFile = solution});
   });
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
      const std::optional<CompileResult> result = m_AssetDatabase.FinishCompile();
      if (!result) {
         return;
      }
      ReloadCompiledAssets(*result);
   }
   if (!m_IsAssetRefreshQueued && m_QueuedAssetCompiles.empty()) {
      return;
   }

   // Everything asked for since the last compile started goes into one: the sources asked for
   // by id, and every stale one, which after a refresh includes those changed on disk.
   if (std::exchange(m_IsAssetRefreshQueued, false)) {
      m_AssetDatabase.Refresh();
   }
   std::vector<AssetId> sourceIds = std::exchange(m_QueuedAssetCompiles, {});
   for (const AssetSource& source : m_AssetDatabase.GetSources()) {
      if (source.state == AssetSourceState::Stale) {
         sourceIds.push_back(source.id);
      }
   }
   if (!sourceIds.empty()) {
      m_AssetDatabase.StartCompile(sourceIds, m_BackgroundJobs);
   }
}


// A compile started in the background, waited for here by drawing frames until FinishCompile
// has it, so the window shows what is happening rather than nothing. The frame pool imports too:
// nothing else uses it until the scene opens, and a full compile is many seconds even so. Closing
// the window gives up: the database's destructor then stops the compile, committing nothing, so
// the sources not yet committed are compiled again next time.
bool
Editor::CompileAssetsAtStartup() {
   PKZL_PROFILE_FUNCTION();
   m_AssetDatabase.Refresh();
   m_AssetDatabase.StartCompileStale(m_FrameJobs);
   const auto start = std::chrono::steady_clock::now();
   while (true) {
      // Checked before drawing, so that a project with nothing to compile shows no progress at all.
      if (const std::optional<CompileResult> result = m_AssetDatabase.FinishCompile()) {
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
   if (result.compiledCount > 0 || result.failedCount > 0) {
      PKZL_LOG_INFO("Compiled {} asset source{} ({} failed)", result.compiledCount, result.compiledCount == 1 ? "" : "s", result.failedCount);
   }
   if (result.changedAssets.empty()) {
      return;
   }
   for (const AssetId id : result.changedAssets) {
      m_AssetManager.Invalidate(id);
   }
   m_SceneRenderer.InvalidateAssets(result.changedAssets);
   m_World.GetAnimation().InvalidateAssets(result.changedAssets);
   m_World.GetRagdolls().InvalidateAssets(result.changedAssets);
   m_AssetBrowser->InvalidateAssets(result.changedAssets);
   m_ClipViewer->InvalidateAssets(result.changedAssets);
   m_MaterialEditor->InvalidateAssets(result.changedAssets);
   m_RagdollEditor->InvalidateAssets(result.changedAssets);
   m_BoneMaskEditor->InvalidateAssets(result.changedAssets);
   m_AssetViewer->InvalidateAssets(result.changedAssets);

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


// The "Prefabs" section of the editor's description (see Editor.h) explains the overall flow; the
// work itself is in Scene/Prefab.h.
bool
Editor::IsEditingPrefab() const {
   return m_ScenePath.extension() == PrefabFileExtension;
}


// Each instance's overrides are found against the version of the prefab it last followed, which
// the library still holds, before the new version is loaded: once loaded, there would be nothing
// left to tell what the instance changed from what the prefab did.
void
Editor::UpdateChangedPrefabs(const std::span<const AssetId> prefabs) {
   Scene& scene = m_World.GetScene();
   std::vector<Entity> roots;
   for (const AssetId prefab : prefabs) {
      std::ranges::copy(FindPrefabInstances(scene, prefab), std::back_inserter(roots));
   }
   if (roots.empty()) {
      // Nothing follows them, but a version held is out of date now.
      for (const AssetId prefab : prefabs) {
         m_Prefabs.Take(prefab);
      }
      return;
   }

   std::vector<EntitySnapshot> before;
   for (const Entity root : roots) {
      std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(before));
   }
   std::size_t updatedCount = 0;
   for (const AssetId prefab : prefabs) {
      const std::vector<Entity> instances = FindPrefabInstances(scene, prefab);
      if (const std::optional<Scene> old = m_Prefabs.Take(prefab)) {
         for (const Entity root : instances) {
            TryFileAction([&] {
               RecordPrefabOverrides(scene, m_Components, root, *old);
            });
         }
      }
      const Scene* current = m_Prefabs.Find(prefab);
      if (current == nullptr) {
         continue;
      }
      for (const Entity root : instances) {
         try {
            UpdatePrefabInstance(scene, m_Components, root, *current);
            ++updatedCount;
         } catch (const std::exception& e) {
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
   RecordEntitiesEdit(m_Context, "Update Prefab Instances", std::move(before), std::move(after));
   if (!scene.IsValid(m_Context.selection)) {
      m_Context.selection = {};
   }
   if (updatedCount > 0) {
      PKZL_LOG_INFO("Updated {} prefab instance{}", updatedCount, updatedCount == 1 ? "" : "s");
   }
}


// Instances whose prefab cannot be loaded keep the overrides they were loaded with.
void
Editor::RecordAllPrefabOverrides() {
   Scene& scene = m_World.GetScene();
   for (const Entity root : FindPrefabInstances(scene)) {
      if (const Scene* prefab = m_Prefabs.Find(scene.Get<const PrefabInstance>(root).Prefab)) {
         TryFileAction([&] {
            RecordPrefabOverrides(scene, m_Components, root, *prefab);
         });
      }
   }
}


void
Editor::RunPrefabRequest() {
   const PrefabRequest request = std::exchange(m_Context.prefabRequest, {});
   if (request.kind == PrefabRequest::Kind::None || !m_World.GetScene().IsValid(request.entity)) {
      return;
   }
   if (IsPlaying() && request.kind != PrefabRequest::Kind::Open) {
      PKZL_LOG_WARN("Stop playing before making or applying prefabs");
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
   if (IsEditingPrefab()) {
      throw std::runtime_error("Prefabs cannot be made inside a prefab yet: open a scene to make one");
   }
   Scene& scene = m_World.GetScene();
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
   RecordEntitiesEdit(m_Context, std::format("Create Prefab {}", name), std::move(before), CaptureSubtree(scene, m_Components, entity));
   m_Prefabs.Set(prefabId, std::move(made.prefab));
   PKZL_LOG_INFO("Created prefab '{}'", Filesystem::ToUtf8(path));
   if (made.unpackedInstanceCount > 0) {
      PKZL_LOG_WARN("{} prefab instance{} inside '{}' became plain entities: prefabs cannot hold other prefabs yet", made.unpackedInstanceCount, made.unpackedInstanceCount == 1 ? "" : "s", name);
   }
   CompileChangedAssets();
   CompileAssets({&prefabId, 1});
}


// The instance becomes the prefab. Other instances are updated at once, keeping their own
// overrides, rather than when the prefab has been compiled, so the scene is never left showing
// some instances from before and the edited one from after. The prefab's file is written, but
// undoing the step only puts the scene back: the file keeps what was applied.
void
Editor::ApplyPrefab(const Entity instanceRoot) {
   Scene& scene = m_World.GetScene();
   const AssetId prefabId = scene.Get<const PrefabInstance>(instanceRoot).Prefab;
   const AssetSource* source = m_AssetDatabase.FindSource(prefabId);
   const Scene* old = m_Prefabs.Find(prefabId);
   if (source == nullptr || old == nullptr) {
      throw std::runtime_error(std::format("Cannot apply '{}': its prefab cannot be found", GetEntityLabel(scene, instanceRoot)));
   }
   const std::filesystem::path path = m_AssetDatabase.GetAssetsDirectory() / source->path;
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
   for (const Entity root : instances) {
      if (root != instanceRoot) {
         TryFileAction([&] {
            UpdatePrefabInstance(scene, m_Components, root, applied);
         });
      }
   }
   scene.UpdateWorldTransforms();
   std::vector<EntitySnapshot> after;
   for (const Entity root : instances) {
      std::ranges::move(CaptureSubtree(scene, m_Components, root), std::back_inserter(after));
   }
   RecordEntitiesEdit(m_Context, std::format("Apply {} to Prefab", GetEntityLabel(scene, instanceRoot)), std::move(before), std::move(after));
   m_Prefabs.Set(prefabId, std::move(applied));
   PKZL_LOG_INFO("Applied '{}' to prefab '{}'", GetEntityLabel(scene, instanceRoot), Filesystem::ToUtf8(source->path.generic_u8string()));
   CompileChangedAssets();
   CompileAssets({&prefabId, 1});
}


// A prefab is edited as a document of its own, in place of the scene, as Godot does: opened
// between frames like any scene the asset browser opens.
void
Editor::OpenPrefab(const Entity instanceRoot) {
   const AssetId prefabId = m_World.GetScene().Get<const PrefabInstance>(instanceRoot).Prefab;
   const AssetSource* source = m_AssetDatabase.FindSource(prefabId);
   if (source == nullptr) {
      throw std::runtime_error("The prefab's file cannot be found");
   }
   m_SceneOpenRequest = m_AssetDatabase.GetAssetsDirectory() / source->path;
}


void
Editor::Undo() {
   if (m_History.CanUndo() && !IsEditUnderWay()) {
      m_Context.selection = m_History.Undo(m_World.GetScene(), m_Components);
   }
}


void
Editor::Redo() {
   if (m_History.CanRedo() && !IsEditUnderWay()) {
      m_Context.selection = m_History.Redo(m_World.GetScene(), m_Components);
   }
}


void
Editor::Play() {
   if (IsPlaying()) {
      return;
   }
   if (!EnsureScriptsBuilt()) {
      PKZL_LOG_ERROR("Not playing: the project's scripts failed to build or load. Fix the errors above, then play again.");
      return;
   }
   m_EditSnapshot = CaptureScene(m_World.GetScene(), m_Components);
   m_EditHistory = std::exchange(m_History, UndoHistory());
   m_World.SetSimulating(true);
   m_Context.isPlaying = true;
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
   DiscardPlay();
   RestoreScene(m_World.GetScene(), m_Components, snapshot);
   // An entity created while playing is gone again. One that survived keeps its handle, and
   // stays selected.
   if (!m_World.GetScene().IsValid(m_Context.selection)) {
      m_Context.selection = {};
   }
   PKZL_LOG_INFO("Stopped playing");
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
   // Back to previewing. That also clears the world's runtime state, such as cameras pushed while
   // playing, which restoring the scene's entities does not undo.
   m_World.SetSimulating(false);
   m_History = std::exchange(m_EditHistory, UndoHistory());
   m_Context.isPlaying = false;
   UpdateTitle();
}


bool
Editor::IsPlaying() const {
   return m_World.IsSimulating();
}


// A step while playing pauses first, so that the scene is left frozen on the frame stepped to.
void
Editor::StepFrame() {
   if (!IsPlaying()) {
      return;
   }
   m_World.SetPaused(true);
   m_World.Step();
}


// The game is given the window's frame while it has captured the input, and an idle frame with
// nothing down otherwise, with the cursor left where the game last saw it, so that it does not
// move while idle. Going idle releases whatever the game saw held, so keys do not stick. Capturing
// resumes the world's input (see CaptureInput).
InputFrame
Editor::RouteGameInput(InputFrame windowInput) const {
   if (m_Context.isInputCaptured) {
      return windowInput;
   }
   InputFrame idle;
   idle.cursorPosition = m_World.GetInput().GetCursorPosition();
   return idle;
}


// The world runs the frame: previewing while editing, so that clips play but nothing moves, and
// simulating while playing (see World.h).
void
Editor::UpdateScene(InputFrame gameInput, const float deltaTime) {
   PKZL_PROFILE_FUNCTION();
   m_World.Update(std::move(gameInput), deltaTime);
   // The clip viewer's preview has a clock of its own, which pausing the scene leaves running.
   m_ClipViewer->Update(std::min(deltaTime, World::MaxDeltaTime));
}


void
Editor::CaptureInput() {
   // The game starts again from what is held now, with nothing pressed and the cursor not moving:
   // the click that gave the viewport the input is the editor's, not a shot fired in the game.
   m_World.ResumeInput();
   m_Window.SetCursorMode(CursorMode::Captured);
   // The UI must not react to a mouse it cannot show, and keyboard navigation would move ImGui's
   // focus around with the keys meant for the game.
   ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NoMouse;
   ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NavEnableKeyboard;
   m_Context.isInputCaptured = true;
}


void
Editor::ReleaseInput() {
   m_Window.SetCursorMode(CursorMode::Normal);
   ImGui::GetIO().ConfigFlags &= ~ImGuiConfigFlags_NoMouse;
   ImGui::GetIO().ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
   m_Context.isInputCaptured = false;
}


void
Editor::UpdateInputCapture(const bool escapePressed) {
   if (m_Context.isInputCaptured) {
      if (escapePressed || !IsPlaying() || m_World.IsPaused() || !m_Window.IsFocused()) {
         ReleaseInput();
      }
   } else if (m_Viewport->ConsumeCaptureRequest() && IsPlaying() && !m_World.IsPaused()) {
      CaptureInput();
   }
}


std::string
Editor::GetSceneName() const {
   return m_ScenePath.empty() ? std::string("Untitled") : Filesystem::ToUtf8(m_ScenePath.filename());
}


// The title is still set when the editor draws its own title bar: the taskbar and Alt+Tab show it.
void
Editor::UpdateTitle() {
   m_Window.SetTitle(std::format("{}{} - PikzelEd", GetSceneName(), IsPlaying() ? " [Playing]" : ""));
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
   const bool isEditor = &panel == m_ClipViewer || &panel == m_MaterialEditor || &panel == m_AssetViewer || &panel == m_RagdollEditor || &panel == m_BoneMaskEditor;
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


void
Editor::DrawUi() {
   PKZL_PROFILE_FUNCTION();
   // ImGuizmo keeps per-frame state of its own, reset here before any panel draws a gizmo.
   TransformGizmo::BeginFrame();

   // The menu bar comes first: it takes its height off the top of the main viewport's work
   // area, which the dock space then fills.
   DrawMenuBar();
   RunFileAction();
   DrawDockSpace();

   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      DockNewPanel(*panel);
      panel->Draw(m_Context);
   }
   RunPrefabRequest();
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
   const bool areShortcutsEnabled = !m_Context.isInputCaptured;
   bool isSaveRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal);
   // Undo and redo repeat while their keys are held. A text field being typed in takes these
   // keys for its own undo first: global routes only get what no focused item claims.
   const ImGuiInputFlags repeatFlags = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;
   bool isUndoRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, repeatFlags);
   bool isRedoRequested = areShortcutsEnabled && (ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, repeatFlags) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, repeatFlags));
   // Delete works wherever the focus is, the viewport included. A text field being typed in
   // owns the Delete key while it is active, so deleting characters never deletes the entity.
   bool isDeleteRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiKey_Delete, ImGuiInputFlags_RouteGlobal);
   bool isDuplicateRequested = areShortcutsEnabled && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_D, ImGuiInputFlags_RouteGlobal);
   // As in other engines' editors: Ctrl+P plays and stops, Ctrl+Shift+P pauses and resumes.
   bool isPlayToggleRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   bool isPauseToggleRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   // Ctrl+Alt+P advances a playing scene by one frame, as in Unity.
   bool isStepRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Alt | ImGuiKey_P, ImGuiInputFlags_RouteGlobal);
   // F8 switches a playing scene between the game and editor cameras, as Unreal's eject does.
   // It works while the game has the keyboard too: it is how to step out and look around.
   bool isCameraToggleRequested = IsPlaying() && ImGui::Shortcut(ImGuiKey_F8, ImGuiInputFlags_RouteGlobal);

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
         NewScene();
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
      ImGui::Separator();
      // Checked when this is the project's startup scene. A scene must have been saved to
      // become it, since the project refers to it by its file's id.
      const bool isStartupScene = IsStartupScene();
      if (ImGui::MenuItem(PKZL_ICON_FLAG " Startup Scene", nullptr, isStartupScene, !m_SceneId.IsNull() && !IsEditingPrefab())) {
         TryFileAction([&] {
            SetStartupScene(isStartupScene ? AssetId() : m_SceneId);
         });
      }
      ImGui::SetItemTooltip("The scene the project opens with");
      if (ImGui::MenuItem(PKZL_ICON_CAMERA " Capture Project Thumbnail")) {
         m_ThumbnailCapture.Request();
      }
      ImGui::SetItemTooltip("Saves the viewport's view as the picture the launcher shows for this project");
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_FOLDER_SIMPLE_MINUS " Close Project")) {
         m_ExitRequest = EditorExit::CloseProject;
      }
      ImGui::SetItemTooltip("Back to the launcher, to choose another project");
      if (ImGui::MenuItem(PKZL_ICON_SIGN_OUT " Exit")) {
         m_ExitRequest = EditorExit::Quit;
      }
      ImGui::EndMenu();
   }

   // Saving a scene that has never been saved asks where to save it.
   if (isSaveRequested && IsPlaying()) {
      PKZL_LOG_WARN("The scene cannot be saved while it is playing. Stop it first (Ctrl+P).");
   } else if (isSaveRequested) {
      if (m_ScenePath.empty()) {
         m_FileAction = FileAction::SaveAs;
      } else {
         TryFileAction([&] {
            SaveScene(m_ScenePath);
         });
      }
   }

   // The menu items name the step they would undo or redo. The ### keeps each item's ID the
   // same as its label changes.
   if (BeginMenuBarMenu("Edit")) {
      const std::string undoLabel = std::format(PKZL_ICON_ARROW_U_UP_LEFT " Undo {}###Undo", m_History.GetUndoDescription());
      if (ImGui::MenuItem(undoLabel.c_str(), "Ctrl+Z", false, m_History.CanUndo())) {
         isUndoRequested = true;
      }
      const std::string redoLabel = std::format(PKZL_ICON_ARROW_U_UP_RIGHT " Redo {}###Redo", m_History.GetRedoDescription());
      if (ImGui::MenuItem(redoLabel.c_str(), "Ctrl+Y", false, m_History.CanRedo())) {
         isRedoRequested = true;
      }
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_PLUS_SQUARE " Create Entity")) {
         CreateEntity(m_Context, {});
      }
      if (ImGui::BeginMenu(PKZL_ICON_CUBE " Create Primitive")) {
         for (const PrimitiveShape shape : AllPrimitiveShapes) {
            if (ImGui::MenuItem(std::string(GetPrimitiveName(shape)).c_str())) {
               CreatePrimitive(m_Context, shape, {});
            }
         }
         ImGui::EndMenu();
      }
      if (ImGui::MenuItem(PKZL_ICON_COPY " Duplicate", "Ctrl+D", false, m_World.GetScene().IsValid(m_Context.selection))) {
         isDuplicateRequested = true;
      }
      if (ImGui::MenuItem(PKZL_ICON_TRASH " Delete", "Del", false, m_World.GetScene().IsValid(m_Context.selection))) {
         isDeleteRequested = true;
      }
      ImGui::EndMenu();
   }

   if (isUndoRequested) {
      Undo();
   } else if (isRedoRequested) {
      Redo();
   } else if (isDuplicateRequested && m_World.GetScene().IsValid(m_Context.selection) && !IsEditUnderWay()) {
      DuplicateEntity(m_Context, m_Context.selection);
   } else if (isDeleteRequested && m_World.GetScene().IsValid(m_Context.selection) && !IsEditUnderWay()) {
      DeleteEntity(m_Context, m_Context.selection);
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
      if (ImGui::MenuItem(m_World.IsPaused() ? PKZL_ICON_PLAY " Resume###Pause" : PKZL_ICON_PAUSE " Pause###Pause", "Ctrl+Shift+P", false, IsPlaying())) {
         isPauseToggleRequested = true;
      }
      if (ImGui::MenuItem(PKZL_ICON_SKIP_FORWARD " Step", "Ctrl+Alt+P", false, IsPlaying())) {
         isStepRequested = true;
      }
      ImGui::SetItemTooltip("Pause, and advance the scene by one frame");
      ImGui::Separator();
      if (ImGui::MenuItem(PKZL_ICON_CAMERA_ROTATE " Editor Camera", "F8", IsPlaying() && !m_Viewport->IsGameCameraEnabled(), IsPlaying())) {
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
      if (!isGameCamera && m_Context.isInputCaptured) {
         ReleaseInput();
      }
   }

   const TitleBarRect playControls = DrawPlayControls(isPlayToggleRequested, isPauseToggleRequested, isStepRequested);
   titleBar.interactive.push_back(playControls);

   // The scene's name, muted, after the menus, as other editors show the open document. Only
   // when it fits before the play controls; the taskbar shows it anyway.
   {
      const std::string sceneName = GetSceneName();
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
         m_World.SetPaused(!m_World.IsPaused());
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
   const char* pauseTooltip = m_World.IsPaused() ? "Resume the scene (Ctrl+Shift+P)" : "Freeze the scene while it plays (Ctrl+Shift+P)";
   placeNextButton();
   isPauseToggleRequested |= Widgets::IconButton("##PauseButton", DuotoneIcons::Pause, pauseTooltip, m_World.IsPaused());
   placeNextButton();
   isStepRequested |= Widgets::IconButton("##StepButton", DuotoneIcons::SkipForward, "Pause, and advance the scene by one frame (Ctrl+Alt+P)");
   return {left, top, left + width, top + buttonSize};
}


TitleBarRect
Editor::DrawStatus(const float leftX, const float rightX) {
   struct Status {
      std::string text;
      ImVec4 color;
      const char* tooltip = "";
   };
   std::vector<Status> statuses;
   if (m_AssetDatabase.IsCompiling()) {
      const CompileProgress progress = m_AssetDatabase.GetCompileProgress();
      statuses.push_back({std::format("Compiling assets {}/{}...", progress.importedCount, progress.sourceCount), Theme::TextMuted, "Sources are being compiled in the background. The assets they produce replace the ones in use once every source is done."});
   }
   const bool isBuilding = m_ScriptProject.GetBuilder().IsBuilding();
   if (isBuilding) {
      statuses.push_back({"Building scripts...", Theme::TextMuted, "The scripts changed, and are being built. They are loaded when the build finishes, and replace the running ones if the game is playing."});
   } else if (m_HasScriptBuildFailed) {
      statuses.push_back({"Scripts failed to build", Theme::Warning, "The latest build of the scripts failed, so the scripts loaded before carry on. The errors are in the console."});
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
      ImGui::SetItemTooltip("%s", status.tooltip);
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
void
Editor::RunFileAction() {
   if (const std::optional<std::filesystem::path> scene = std::exchange(m_SceneOpenRequest, std::nullopt)) {
      if (IsPlaying()) {
         PKZL_LOG_WARN("Stop playing before opening another scene");
      } else {
         TryFileAction([&] {
            OpenScene(*scene);
         });
      }
   }
   if (m_FileAction == FileAction::None) {
      return;
   }
   const FileAction action = std::exchange(m_FileAction, FileAction::None);

   static constexpr std::array sceneFilters = {FileFilter{.name = "Pikzel scene or prefab", .extensions = "pkscene,pkprefab"}};
   static constexpr std::array sceneSaveFilters = {FileFilter{.name = "Pikzel scene", .extensions = "pkscene"}};
   static constexpr std::array prefabFilters = {FileFilter{.name = "Pikzel prefab", .extensions = "pkprefab"}};
   // Scenes are usually kept in the project's Assets folder, alongside what they use.
   const std::filesystem::path sceneDirectory = m_ScenePath.empty() ? m_AssetDatabase.GetAssetsDirectory() : m_ScenePath.parent_path();

   TryFileAction([&] {
      switch (action) {
         case FileAction::Open:
            if (const auto path = m_FileDialogs.Open(sceneFilters, sceneDirectory)) {
               OpenScene(*path);
            }
            break;
         case FileAction::SaveAs: {
            const std::string name = m_ScenePath.empty() ? std::string("Untitled") : Filesystem::ToUtf8(m_ScenePath.stem());
            // A prefab is saved as a prefab, and a scene as a scene.
            const bool isPrefab = IsEditingPrefab();
            if (auto path = isPrefab ? m_FileDialogs.Save(prefabFilters, sceneDirectory, name) : m_FileDialogs.Save(sceneSaveFilters, sceneDirectory, name)) {
               // Not every platform's dialog adds the extension of the chosen filter.
               if (!path->has_extension()) {
                  *path += isPrefab ? PrefabFileExtension : SceneFileExtension;
               }
               SaveScene(*path);
            }
            break;
         }
         case FileAction::None:
            break;
      }
   });

   ImGuiIO& io = ImGui::GetIO();
   io.ClearInputKeys();
   io.ClearInputMouse();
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
