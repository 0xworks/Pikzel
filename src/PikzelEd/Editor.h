#pragma once

#include "Pikzel/Asset/ModelData.h"
#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelEd/ImGui/ImGuiLayer.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/UndoHistory.h"

#include <imgui.h>

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Pikzel {

class ViewportPanel;

struct EditorSettings {
   GraphicsApi api = GraphicsApi::Vulkan;
   // A scene file to open. Takes precedence over modelPath.
   std::filesystem::path scenePath;
   // A glTF model to open, in a new scene. With neither, the editor starts with a new scene.
   std::filesystem::path modelPath;
   // An HDR panorama to light the scene with. Empty for a simple sky.
   std::filesystem::path environmentPath;
};

// PikzelEd, the Pikzel editor.
//
// The editor is a client of the engine, like any game: it creates a window, a graphics device
// and a scene renderer through the engine's public interfaces, and the engine knows nothing
// about it. What it adds is the user interface, built with Dear ImGui: a main menu, and
// dockable panels (see Panel) that view and edit the scene.
//
// It edits one scene at a time, which it can save to and open from scene files (see
// Scene/SceneSerializer.h). A saved scene records where its meshes come from, not the meshes
// themselves, so after opening a scene the editor imports and uploads each model the scene
// refers to (ResolveMeshes). That is the resource manager's job once there is one.
//
// Each frame it
//  1. builds the UI: the menu bar, the dock space that fills the window, and every panel,
//     which edit the scene and record their edits in the undo history (see UndoHistory.h);
//  2. updates the scene's world transforms, to include any edits just made;
//  3. begins a frame, renders the scene into the viewport's image, then draws the UI, viewport
//     image and all, into the window.
//
// Ownership follows declaration order: members are destroyed in reverse, so panels (which own
// GPU textures) go before the renderers, the renderers before the device, and the device
// before the window.
class Editor {
public:
   explicit Editor(const EditorSettings& settings);
   ~Editor();

   Editor(const Editor&) = delete;
   Editor& operator=(const Editor&) = delete;
   Editor(Editor&&) = delete;
   Editor& operator=(Editor&&) = delete;

   // Runs until the window is closed.
   void Run();

private:
   // A file dialog a menu item asked for (see RunFileAction).
   enum class FileAction {
      None,
      Open,
      SaveAs,
      ImportModel,
   };

   // A scene with a sun in it: what File > New gives, and what a model given on the command
   // line is opened into.
   void NewScene();

   // These throw std::runtime_error on failure, leaving the current scene as it was (or, for
   // ImportModel, unchanged). The menu reports failures in the console.
   void OpenScene(const std::filesystem::path& path);
   void SaveScene(const std::filesystem::path& path);
   void ImportModel(const std::filesystem::path& path);

   // Makes scene the one being edited: clears the selection and the undo history, uploads its
   // meshes and frames it in the viewport.
   void SetScene(Scene scene, std::filesystem::path path);

   // Gives every MeshInstance without a mesh handle the handle for its Source, importing and
   // uploading models that have not been uploaded yet. Models that fail to load, and indices
   // past the end of a model's meshes, are reported and their instances left without a mesh.
   void ResolveMeshes();

   // The uploaded meshes of the model at path (absolute and normalised), uploading it first if
   // it has not been. model, if given, is the model already imported from path.
   const std::vector<MeshHandle>& GetModelMeshes(const std::filesystem::path& path, const ModelData* model = nullptr);

   // Undo or redo the latest step, and select the entity it changed. Ignored in the middle of
   // an edit, such as a drag, that has not been recorded yet.
   void Undo();
   void Redo();

   void UpdateTitle();
   void DrawUi();
   void DrawMenuBar();
   void RunFileAction();
   void DrawDockSpace();

   Window m_Window;
   GraphicsDevice m_Device;
   SwapChain m_SwapChain;
   ImGuiLayer m_ImGui;
   SceneRenderer m_SceneRenderer;

   // The component types the editor can save, show and add. Declared, like m_Scene and
   // m_History, before m_Context, which refers to them.
   ComponentRegistry m_Components;
   Scene m_Scene;
   // Cleared whenever m_Scene is replaced (see SetScene).
   UndoHistory m_History;
   EditorContext m_Context;
   // The file the scene was opened from or last saved to. Empty for a scene never saved.
   std::filesystem::path m_ScenePath;

   // Every model uploaded to the scene renderer, by absolute path, with the handles of its
   // meshes. The renderer never unloads meshes, so a model opened again, or used by another
   // scene, is uploaded only once.
   std::map<std::filesystem::path, std::vector<MeshHandle>> m_ModelMeshes;

   std::vector<std::unique_ptr<Panel>> m_Panels;
   // Also in m_Panels. The editor renders its scene each frame.
   ViewportPanel* m_Viewport = nullptr;

   FileDialogs m_FileDialogs;
   FileAction m_FileAction = FileAction::None;

   bool m_IsDemoWindowOpen = false;
   bool m_IsExitRequested = false;
   bool m_IsLayoutResetRequested = false;
};

}
