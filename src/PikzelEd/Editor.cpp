#include "PikzelEd/Editor.h"
#include "Pikzel/Asset/GltfImporter.h"
#include "Pikzel/Asset/Image.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Renderer/Environment.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "PikzelEd/Panels/ConsolePanel.h"
#include "PikzelEd/Panels/HierarchyPanel.h"
#include "PikzelEd/Panels/PropertiesPanel.h"
#include "PikzelEd/Panels/ViewportPanel.h"

// The dock builder, which lays out the default arrangement of panels, is part of ImGui's
// internal API: stable in practice, and the documented way to do this, but not covered by
// ImGui's compatibility promises.
#include <imgui_internal.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <optional>
#include <string>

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

}


Editor::Editor(const EditorSettings& settings)
: m_Window({.title = "PikzelEd", .width = 1440, .height = 810, .isMaximized = true}), m_Device({.api = settings.api}), m_SwapChain(m_Device, m_Window), m_ImGui(m_Window, m_Device, m_SwapChain), m_SceneRenderer(m_Device, {.colorFormat = ViewportPanel::ColorFormat, .depthFormat = ViewportPanel::DepthFormat, .framesInFlight = m_SwapChain.GetFramesInFlight()}), m_Context{.scene = m_Scene} {
   auto viewport = std::make_unique<ViewportPanel>(m_Device, m_ImGui.GetRenderer(), m_SceneRenderer);
   m_Viewport = viewport.get();
   m_Panels.push_back(std::move(viewport));
   m_Panels.push_back(std::make_unique<HierarchyPanel>());
   m_Panels.push_back(std::make_unique<PropertiesPanel>());
   // Before LoadScene, so the console shows what loading the scene logs.
   m_Panels.push_back(std::make_unique<ConsolePanel>());

   LoadScene(settings);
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


// A model, if one was given, then lights and an environment. This stands in for opening a
// saved scene, which needs scene serialization.
void Editor::LoadScene(const EditorSettings& settings) {
   if (!settings.modelPath.empty()) {
      const ModelData model = ImportGltf(settings.modelPath);
      InstantiateModel(m_Scene, model, m_SceneRenderer.AddModel(model), settings.modelPath.stem().string());
   }

   if (!HasLights(m_Scene)) {
      AddSun(m_Scene);
   }
   m_Scene.UpdateWorldTransforms();

   if (const std::optional<BoundingBox> bounds = m_SceneRenderer.ComputeBounds(m_Scene)) {
      m_Viewport->FrameBounds(*bounds);
   }

   // Exposed for the sun, as a photographer with an incident light meter would. Scenes lit by
   // their own lights, or by a panorama, may need the exposure adjusting in the viewport.
   m_Viewport->SetEv100(ComputeMeteredEv100(s_SunIlluminance));

   if (!settings.environmentPath.empty()) {
      const HdrImageData panorama = DecodeHdrImage(Filesystem::ReadBinaryFile(settings.environmentPath));
      m_SceneRenderer.SetEnvironment(Environment(m_Device, panorama));
   } else {
      const float sky = s_SunIlluminance * s_SkyFraction;
      const float ground = s_SunIlluminance * s_GroundFraction;
      m_SceneRenderer.SetEnvironment(Environment(m_Device, {sky * 0.7f, sky * 0.85f, sky}, {ground, ground * 0.9f, ground * 0.8f}));
   }

   PKZL_LOG_INFO("Scene has {} entities", m_Scene.GetEntityCount());
}


void Editor::DrawUi() {
   // The menu bar comes first: it takes its height off the top of the main viewport's work
   // area, which the dock space then fills.
   DrawMenuBar();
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

   if (ImGui::BeginMenu("File")) {
      if (ImGui::MenuItem("Exit")) {
         m_IsExitRequested = true;
      }
      ImGui::EndMenu();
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
