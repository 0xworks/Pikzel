#include "PikzelEd/Editor.h"
#include "Pikzel/Asset/GltfImporter.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Environment.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelEd/EntityEdits.h"
#include "PikzelEd/Panels/ConsolePanel.h"
#include "PikzelEd/Panels/HierarchyPanel.h"
#include "PikzelEd/Panels/PropertiesPanel.h"
#include "PikzelEd/Panels/ViewportPanel.h"
#include "PikzelEd/TransformGizmo.h"

// The dock builder, which lays out the default arrangement of panels, is part of ImGui's
// internal API: stable in practice, and the documented way to do this, but not covered by
// ImGui's compatibility promises.
#include <imgui_internal.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace Pikzel {

namespace {

// Direct midday sunlight is around 100,000 lux. A clear sky's luminance is roughly 6% of the
// sun's illuminance (in candela per square metre against lux), and light bounced up from the
// ground a few percent.
constexpr float s_SunIlluminance = 100'000.0f;
constexpr float s_SkyFraction = 0.06f;
constexpr float s_GroundFraction = 0.02f;


// Adds a sun: a directional light from high in the sky and to one side, slightly warm. It
// shines down its entity's -Z axis, so the entity is turned to point -Z along the sunlight:
// by the shortest rotation from -Z to that direction, about their cross product (see
// examples/ModelViewer for the derivation).
void AddSun(Scene& scene) {
   const rtm::vector4f from = rtm::vector_set(0.0f, 0.0f, -1.0f);
   const rtm::vector4f to = rtm::vector_normalize3(rtm::vector_set(-0.4f, -0.8f, -0.45f));
   const rtm::vector4f axis = rtm::vector_cross3(from, to);
   const float w = 1.0f + rtm::vector_dot3(from, to);

   const Entity sun = scene.CreateEntity("Sun");
   scene.Get<Transform>(sun).Rotation = rtm::quat_normalize(rtm::quat_set(rtm::vector_get_x(axis), rtm::vector_get_y(axis), rtm::vector_get_z(axis), w));
   scene.Add<Light>(sun, Light{.Type = LightType::Directional, .Color = {1.0f, 0.96f, 0.9f}, .Intensity = s_SunIlluminance});
}


bool HasLights(const Scene& scene) {
   bool hasLights = false;
   scene.Each<const Light>([&](Entity, const Light&) {
      hasLights = true;
   });
   return hasLights;
}


// Runs action, logging any exception as an error rather than letting it end the program: a
// file that fails to open or save is something to tell the user about, not a fatal error.
template<typename Action>
void TryFileAction(Action&& action) {
   try {
      action();
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("{}", e.what());
   }
}


// Whether a widget is held, or the gizmo dragged: an edit that will be recorded for undo when
// it ends. Undoing in the middle of one would restore an earlier state underneath it.
bool IsEditUnderWay() {
   return ImGui::IsAnyItemActive() || TransformGizmo::IsUsing();
}


std::filesystem::path ToAbsolute(const std::filesystem::path& path) {
   return std::filesystem::absolute(path).lexically_normal();
}


// For showing paths in the UI and the log, which take UTF-8. path::string() would convert to
// the system's narrow encoding, which on Windows is often not UTF-8.
std::string ToUtf8(const std::filesystem::path& path) {
   const std::u8string text = path.u8string();
   return {text.begin(), text.end()};
}

}


Editor::Editor(const EditorSettings& settings)
: m_Window({.title = "PikzelEd", .width = 1440, .height = 810, .isMaximized = true})
, m_Device({.api = settings.api})
, m_SwapChain(m_Device, m_Window)
, m_ImGui(m_Window, m_Device, m_SwapChain)
, m_SceneRenderer(m_Device, {.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_SwapChain.GetFramesInFlight()})
, m_Context{.scene = m_Scene, .components = m_Components, .history = m_History}
, m_FileDialogs(m_Window) {
   RegisterSceneComponents(m_Components);

   auto viewport = std::make_unique<ViewportPanel>(m_Device, m_ImGui.GetRenderer(), m_SceneRenderer, m_SwapChain.GetFramesInFlight());
   m_Viewport = viewport.get();
   m_Panels.push_back(std::move(viewport));
   m_Panels.push_back(std::make_unique<HierarchyPanel>());
   m_Panels.push_back(std::make_unique<PropertiesPanel>());
   // Before LoadScene, so the console shows what loading the scene logs.
   m_Panels.push_back(std::make_unique<ConsolePanel>());

   // Failing to open what was asked for on the command line ends the program, rather than
   // leaving the user looking at an empty scene they might mistake for theirs.
   if (!settings.scenePath.empty()) {
      OpenScene(settings.scenePath);
   } else if (!settings.modelPath.empty()) {
      // The model, lit by the sun if it brings no lights of its own.
      ImportModel(settings.modelPath);
      if (!HasLights(m_Scene)) {
         AddSun(m_Scene);
      }
      SetScene(std::move(m_Scene), {});
   } else {
      NewScene();
   }

   // Exposed for the sun, as a photographer with an incident light meter would. Scenes lit by
   // their own lights, or by a panorama, may need the exposure adjusting in the viewport.
   m_Viewport->SetEv100(ComputeMeteredEv100(s_SunIlluminance));

   // The environment belongs to the renderer, not the scene, so it is not saved with scenes.
   if (!settings.environmentPath.empty()) {
      const HdrImageData panorama = DecodeHdrImage(Filesystem::ReadBinaryFile(settings.environmentPath));
      m_SceneRenderer.SetEnvironment(Environment(m_Device, panorama));
   } else {
      const float sky = s_SunIlluminance * s_SkyFraction;
      const float ground = s_SunIlluminance * s_GroundFraction;
      m_SceneRenderer.SetEnvironment(Environment(m_Device, {sky * 0.7f, sky * 0.85f, sky}, {ground, ground * 0.9f, ground * 0.8f}));
   }
}


Editor::~Editor() {
   // Frames in flight may still be using GPU objects that the members' destructors release.
   m_Device.WaitIdle();
}


void Editor::Run() {
   while (!m_Window.ShouldClose() && !m_IsExitRequested) {
      Window::PollEvents();

      if (m_Window.IsMinimized()) {
         Window::WaitEvents();
         continue;
      }

      m_ImGui.BeginFrame();
      DrawUi();

      m_Scene.UpdateWorldTransforms();

      auto frame = m_SwapChain.BeginFrame();
      if (!frame) {
         m_ImGui.EndFrame();
         continue;
      }
      m_Viewport->Render(m_Scene, frame->commandList, frame->inFlightIndex);
      m_ImGui.Render(*frame);
      m_SwapChain.EndFrame();
   }
}


void Editor::NewScene() {
   Scene scene;
   AddSun(scene);
   SetScene(std::move(scene), {});
}


void Editor::OpenScene(const std::filesystem::path& path) {
   SetScene(LoadScene(path, m_Components), ToAbsolute(path));
   PKZL_LOG_INFO("Opened scene '{}' ({} entities)", ToUtf8(m_ScenePath), m_Scene.GetEntityCount());
}


void Editor::SaveScene(const std::filesystem::path& path) {
   const std::filesystem::path absolutePath = ToAbsolute(path);
   Pikzel::SaveScene(m_Scene, m_Components, absolutePath);
   m_ScenePath = absolutePath;
   UpdateTitle();
   PKZL_LOG_INFO("Saved scene to '{}'", ToUtf8(m_ScenePath));
}


// The model becomes a new root entity, with its nodes below it. Its mesh sources are
// absolute paths; saving makes them relative to the scene file.
//
// The import is one undo step, which creates every entity in the model: undoing it destroys
// them, and redoing it recreates them, with the same Ids, from the snapshots taken here. The
// meshes stay uploaded either way, so redoing needs no import.
void Editor::ImportModel(const std::filesystem::path& path) {
   const std::filesystem::path modelPath = ToAbsolute(path);
   const ModelData model = ImportGltf(modelPath);
   const Entity root = InstantiateModel(m_Scene, model, modelPath, GetModelMeshes(modelPath, &model), modelPath.stem().string());
   m_Scene.UpdateWorldTransforms();
   m_Context.selection = root;

   SceneEdit edit{.description = std::format("Import {}", ToUtf8(modelPath.filename()))};
   for (EntitySnapshot& snapshot : CaptureSubtree(m_Scene, m_Components, root)) {
      edit.changes.push_back({.after = std::move(snapshot)});
   }
   m_History.Record(std::move(edit));
   PKZL_LOG_INFO("Imported '{}'", ToUtf8(modelPath));
}


void Editor::SetScene(Scene scene, std::filesystem::path path) {
   // m_Context refers to m_Scene, which stays the same object: only its contents are
   // replaced. Entity handles from the old scene mean nothing in the new one, so the
   // selection goes.
   m_Scene = std::move(scene);
   m_ScenePath = std::move(path);
   m_Context.selection = {};
   m_History.Clear();

   ResolveMeshes();
   m_Scene.UpdateWorldTransforms();
   if (const std::optional<BoundingBox> bounds = m_SceneRenderer.ComputeBounds(m_Scene)) {
      m_Viewport->FrameBounds(*bounds);
   }
   UpdateTitle();
}


void Editor::ResolveMeshes() {
   // A model that fails to load is remembered for the rest of this pass, so a broken model
   // used by many instances is reported once rather than once per instance. It is tried
   // again next time, in case the file has been fixed.
   std::set<std::filesystem::path> failedModels;
   m_Scene.Each<MeshInstance>([&](Entity, MeshInstance& instance) {
      if (!instance.Mesh.IsNull()) {
         return;
      }
      const std::filesystem::path modelPath = ToAbsolute(instance.Source.Model);
      if (failedModels.contains(modelPath)) {
         return;
      }
      try {
         const std::vector<MeshHandle>& meshes = GetModelMeshes(modelPath);
         if (instance.Source.Index < meshes.size()) {
            instance.Mesh = meshes[instance.Source.Index];
         } else {
            PKZL_LOG_WARN("'{}' has no mesh {}: it has {}", ToUtf8(modelPath), instance.Source.Index, meshes.size());
         }
      } catch (const std::exception& e) {
         PKZL_LOG_ERROR("{}", e.what());
         failedModels.insert(modelPath);
      }
   });
}


const std::vector<MeshHandle>& Editor::GetModelMeshes(const std::filesystem::path& path, const ModelData* model) {
   if (const auto found = m_ModelMeshes.find(path); found != m_ModelMeshes.end()) {
      return found->second;
   }
   std::vector<MeshHandle> meshes = model != nullptr ? m_SceneRenderer.AddModel(*model) : m_SceneRenderer.AddModel(ImportGltf(path));
   return m_ModelMeshes.emplace(path, std::move(meshes)).first->second;
}


void Editor::Undo() {
   if (m_History.CanUndo() && !IsEditUnderWay()) {
      m_Context.selection = m_History.Undo(m_Scene, m_Components);
   }
}


void Editor::Redo() {
   if (m_History.CanRedo() && !IsEditUnderWay()) {
      m_Context.selection = m_History.Redo(m_Scene, m_Components);
   }
}


void Editor::UpdateTitle() {
   const std::string name = m_ScenePath.empty() ? std::string("Untitled") : ToUtf8(m_ScenePath.filename());
   m_Window.SetTitle(std::format("{} - PikzelEd", name));
}


void Editor::DrawUi() {
   // ImGuizmo keeps per-frame state of its own, reset here before any panel draws a gizmo.
   TransformGizmo::BeginFrame();

   // The menu bar comes first: it takes its height off the top of the main viewport's work
   // area, which the dock space then fills.
   DrawMenuBar();
   RunFileAction();
   DrawDockSpace();

   for (const std::unique_ptr<Panel>& panel : m_Panels) {
      panel->Draw(m_Context);
   }

   if (m_IsDemoWindowOpen) {
      ImGui::ShowDemoWindow(&m_IsDemoWindowOpen);
   }
}


void Editor::DrawMenuBar() {
   if (!ImGui::BeginMainMenuBar()) {
      return;
   }

   // File actions run as soon as they are chosen, while the UI is being built. That is safe
   // because nothing is iterating over the scene at this point: the panels that read it have
   // not been drawn yet this frame.
   bool isSaveRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S, ImGuiInputFlags_RouteGlobal);
   // Undo and redo repeat while their keys are held. A text field being typed in takes these
   // keys for its own undo first: global routes only get what no focused item claims.
   const ImGuiInputFlags repeatFlags = ImGuiInputFlags_RouteGlobal | ImGuiInputFlags_Repeat;
   bool isUndoRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Z, repeatFlags);
   bool isRedoRequested = ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_Y, repeatFlags) || ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, repeatFlags);
   // Delete works wherever the focus is, the viewport included. A text field being typed in
   // owns the Delete key while it is active, so deleting characters never deletes the entity.
   bool isDeleteRequested = ImGui::Shortcut(ImGuiKey_Delete, ImGuiInputFlags_RouteGlobal);

   if (ImGui::BeginMenu("File")) {
      if (ImGui::MenuItem("New")) {
         NewScene();
      }
      if (ImGui::MenuItem("Open...")) {
         m_FileAction = FileAction::Open;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Save", "Ctrl+S")) {
         isSaveRequested = true;
      }
      if (ImGui::MenuItem("Save As...")) {
         m_FileAction = FileAction::SaveAs;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Import Model...")) {
         m_FileAction = FileAction::ImportModel;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Exit")) {
         m_IsExitRequested = true;
      }
      ImGui::EndMenu();
   }

   // Saving a scene that has never been saved asks where to save it.
   if (isSaveRequested) {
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
   if (ImGui::BeginMenu("Edit")) {
      const std::string undoLabel = std::format("Undo {}###Undo", m_History.GetUndoDescription());
      if (ImGui::MenuItem(undoLabel.c_str(), "Ctrl+Z", false, m_History.CanUndo())) {
         isUndoRequested = true;
      }
      const std::string redoLabel = std::format("Redo {}###Redo", m_History.GetRedoDescription());
      if (ImGui::MenuItem(redoLabel.c_str(), "Ctrl+Y", false, m_History.CanRedo())) {
         isRedoRequested = true;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Create Entity")) {
         CreateEntity(m_Context, {});
      }
      if (ImGui::MenuItem("Delete", "Del", false, m_Scene.IsValid(m_Context.selection))) {
         isDeleteRequested = true;
      }
      ImGui::EndMenu();
   }

   if (isUndoRequested) {
      Undo();
   } else if (isRedoRequested) {
      Redo();
   } else if (isDeleteRequested && m_Scene.IsValid(m_Context.selection) && !IsEditUnderWay()) {
      DeleteEntity(m_Context, m_Context.selection);
   }

   if (ImGui::BeginMenu("View")) {
      for (const std::unique_ptr<Panel>& panel : m_Panels) {
         bool isOpen = panel->IsOpen();
         if (ImGui::MenuItem(panel->GetName().c_str(), nullptr, &isOpen)) {
            panel->SetOpen(isOpen);
         }
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Reset Layout")) {
         m_IsLayoutResetRequested = true;
      }
      ImGui::Separator();
      // ImGui's own demo shows every widget it has, which is handy while building the editor.
      ImGui::MenuItem("ImGui Demo", nullptr, &m_IsDemoWindowOpen);
      ImGui::EndMenu();
   }

   ImGui::EndMainMenuBar();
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
void Editor::RunFileAction() {
   if (m_FileAction == FileAction::None) {
      return;
   }
   const FileAction action = std::exchange(m_FileAction, FileAction::None);

   static constexpr std::array sceneFilters = {FileFilter{.name = "Pikzel scene", .extensions = "pkscene"}};
   static constexpr std::array modelFilters = {FileFilter{.name = "glTF model", .extensions = "gltf,glb"}};
   const std::filesystem::path sceneDirectory = m_ScenePath.parent_path();

   TryFileAction([&] {
      switch (action) {
         case FileAction::Open:
            if (const auto path = m_FileDialogs.Open(sceneFilters, sceneDirectory)) {
               OpenScene(*path);
            }
            break;
         case FileAction::SaveAs: {
            const std::string name = m_ScenePath.empty() ? std::string("Untitled") : ToUtf8(m_ScenePath.stem());
            if (auto path = m_FileDialogs.Save(sceneFilters, sceneDirectory, name)) {
               // Not every platform's dialog adds the extension of the chosen filter.
               if (!path->has_extension()) {
                  *path += SceneFileExtension;
               }
               SaveScene(*path);
            }
            break;
         }
         case FileAction::ImportModel:
            if (const auto path = m_FileDialogs.Open(modelFilters)) {
               ImportModel(*path);
            }
            break;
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
void Editor::DrawDockSpace() {
   const ImGuiID dockSpaceId = ImGui::GetID("EditorDockSpace");
   const ImGuiViewport* viewport = ImGui::GetMainViewport();

   if (m_IsLayoutResetRequested) {
      m_IsLayoutResetRequested = false;
      // Removing the dock space's node tree undocks every window in it, and the default layout
      // below is then built afresh. Panels that were closed are reopened, as the default layout
      // shows them all.
      ImGui::DockBuilderRemoveNode(dockSpaceId);
      for (const std::unique_ptr<Panel>& panel : m_Panels) {
         panel->SetOpen(true);
      }
   }

   if (ImGui::DockBuilderGetNode(dockSpaceId) == nullptr) {
      ImGui::DockBuilderAddNode(dockSpaceId, ImGuiDockNodeFlags_DockSpace);
      ImGui::DockBuilderSetNodeSize(dockSpaceId, viewport->WorkSize);

      // Hierarchy above properties on the left, the console along the bottom of the rest, and
      // the viewport filling what remains.
      ImGuiID center = dockSpaceId;
      ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.22f, nullptr, &center);
      const ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.5f, nullptr, &left);
      const ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.25f, nullptr, &center);
      ImGui::DockBuilderDockWindow("Hierarchy", left);
      ImGui::DockBuilderDockWindow("Properties", leftBottom);
      ImGui::DockBuilderDockWindow("Console", bottom);
      ImGui::DockBuilderDockWindow("Viewport", center);

      // A node holding a single panel does not need a tab bar, so it starts hidden, which
      // leaves a little more room for the contents. Hidden rather than removed: the small
      // triangle in the node's corner brings it back, for dragging the panel somewhere else.
      // The console keeps its tab bar, where more panels (an asset browser, say) will join it.
      for (const ImGuiID node : {left, leftBottom, center}) {
         ImGui::DockBuilderGetNode(node)->LocalFlags |= ImGuiDockNodeFlags_HiddenTabBar;
      }
      ImGui::DockBuilderFinish(dockSpaceId);
   }

   ImGui::DockSpaceOverViewport(dockSpaceId, viewport);
}

}
