#pragma once

#include "Pikzel/Platform/Window.h"
#include "Pikzel/Renderer/GraphicsDevice.h"
#include "Pikzel/Renderer/SceneRenderer.h"
#include "Pikzel/Renderer/SwapChain.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/ImGui/ImGuiLayer.h"
#include "PikzelEd/Panels/Panel.h"

#include <imgui.h>

#include <filesystem>
#include <memory>
#include <vector>

namespace Pikzel {

class ViewportPanel;

struct EditorSettings {
   GraphicsApi api = GraphicsApi::Vulkan;
   // A glTF model to open. Empty for an empty scene.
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
// Each frame it
//  1. builds the UI: the menu bar, the dock space that fills the window, and every panel;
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
   void LoadScene(const EditorSettings& settings);
   void DrawUi();
   void DrawMenuBar();
   void DrawDockSpace();

   Window m_Window;
   GraphicsDevice m_Device;
   SwapChain m_SwapChain;
   ImGuiLayer m_ImGui;
   SceneRenderer m_SceneRenderer;

   Scene m_Scene;
   EditorContext m_Context;

   std::vector<std::unique_ptr<Panel>> m_Panels;
   // Also in m_Panels. The editor renders its scene each frame.
   ViewportPanel* m_Viewport = nullptr;

   bool m_IsDemoWindowOpen = false;
   bool m_IsExitRequested = false;
   bool m_IsLayoutResetRequested = false;
};

}
