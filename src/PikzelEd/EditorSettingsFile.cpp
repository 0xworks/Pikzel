#include "PikzelEd/EditorSettingsFile.h"
#include "PikzelEd/Panels/Panel.h"

// ImGuiSettingsHandler is part of ImGui's internal API.
#include <imgui_internal.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

namespace Pikzel {

namespace {

// The gizmo's settings are saved by name, so that the file can be read, and does not depend on the
// order of the enumerators.
const char*
GetGizmoOperationName(const TransformGizmo::Operation operation) {
   switch (operation) {
      case TransformGizmo::Operation::Translate:
         return "Translate";
      case TransformGizmo::Operation::Rotate:
         return "Rotate";
      case TransformGizmo::Operation::Scale:
         return "Scale";
   }
   return "Translate";
}


const char*
GetGizmoSpaceName(const TransformGizmo::Space space) {
   return space == TransformGizmo::Space::Local ? "Local" : "World";
}

}


void
EditorSettingsFile::AddHandlers(const std::vector<std::unique_ptr<Panel>>& panels, ViewportPanel& viewport) {
   m_Panels = &panels;
   m_Viewport = &viewport;
   AddPanelHandler();
   AddCodeEditorHandler();
   AddViewportExposureHandler();
   AddViewportImageHandler();
   AddViewportToolsHandler();
}


void
EditorSettingsFile::Update() {
   UpdatePanels();
   UpdateViewport();
}


void
EditorSettingsFile::SetViewportExposure(const ViewportExposure& exposure) {
   m_ViewportExposure = exposure;
   m_Viewport->SetExposure(exposure);
}


const CodeEditorSettings&
EditorSettingsFile::GetCodeEditor() const {
   return m_CodeEditor;
}


void
EditorSettingsFile::SetCodeEditor(CodeEditorSettings codeEditor) {
   m_CodeEditor = std::move(codeEditor);
   ImGui::MarkIniSettingsDirty();
}


// ImGui saves where each panel is docked, but not whether it is open: a closed window keeps
// its place in the layout, ready to come back to, and its owner decides whether to draw it.
// So that is saved here, for the editor to open with the panels it was closed with. A panel the file
// does not mention (one new to the editor) keeps the state it was created with.
void
EditorSettingsFile::AddPanelHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "Panel";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, const char* name) -> void* {
      EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      return &file.m_PanelStates.try_emplace(name, true).first->second;
   };
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      const std::string_view setting = line;
      if (setting == "Open=0" || setting == "Open=1") {
         *static_cast<bool*>(entry) = setting.back() == '1';
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      for (const std::unique_ptr<Panel>& panel : *file.m_Panels) {
         if (const auto saved = file.m_PanelStates.find(panel->GetName()); saved != file.m_PanelStates.end()) {
            panel->SetOpen(saved->second);
         }
      }
   };
   // Writes from m_PanelStates alone, not the panels: the last save happens as the ImGuiLayer is
   // destroyed, when the panels already have been.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, ImGuiTextBuffer* out) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      for (const auto& [name, isOpen] : file.m_PanelStates) {
         out->appendf("[%s][%s]\nOpen=%d\n\n", registered->TypeName, name.c_str(), isOpen ? 1 : 0);
      }
   };
   ImGui::AddSettingsHandler(&handler);
}


void
EditorSettingsFile::AddCodeEditorHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "CodeEditor";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(registered->UserData)->m_CodeEditor;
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
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, ImGuiTextBuffer* out) {
      const CodeEditorSettings& settings = static_cast<const EditorSettingsFile*>(registered->UserData)->m_CodeEditor;
      out->appendf("[%s][Settings]\n", registered->TypeName);
      out->appendf("Kind=%s\n", GetCodeEditorKindName(settings.kind));
      out->appendf("Program=%s\n", settings.program.c_str());
      out->appendf("FileArguments=%s\n", settings.fileArguments.c_str());
      out->appendf("ProjectArguments=%s\n\n", settings.projectArguments.c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


// The editor camera's exposure is a choice about how to look at scenes, not part of any scene.
void
EditorSettingsFile::AddViewportExposureHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "ViewportExposure";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(registered->UserData)->m_ViewportExposure;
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
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      file.m_Viewport->SetExposure(file.m_ViewportExposure);
   };
   // Not from the viewport, which has gone by the last save, as the other panels have.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, ImGuiTextBuffer* out) {
      const ViewportExposure& exposure = static_cast<const EditorSettingsFile*>(registered->UserData)->m_ViewportExposure;
      out->append(std::format("[{}][Settings]\nEv100={}\nAutomatic={}\nCompensation={}\n\n", registered->TypeName, exposure.ev100, exposure.isAutomatic ? 1 : 0, exposure.compensation).c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


// Like the exposure, choices about how to look at scenes. Which debug views are shown is not saved: one
// left on, such as the light clusters', would hide the scene the next time the editor starts.
void
EditorSettingsFile::AddViewportImageHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "ViewportImage";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(registered->UserData)->m_ViewportImage;
   };
   // Values are kept within the limits of the toolbar's controls, as the file may have been edited.
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      ViewportImageSettings& image = *static_cast<ViewportImageSettings*>(entry);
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
      if (key == "Bloom") {
         image.isBloomEnabled = value != 0.0f;
      } else if (key == "BloomStrength") {
         image.bloomStrength = std::clamp(value, 0.0f, 1.0f);
      } else if (key == "AmbientOcclusion") {
         image.isAmbientOcclusionEnabled = value != 0.0f;
      } else if (key == "AmbientOcclusionRadius") {
         image.ambientOcclusionRadius = std::clamp(value, 0.05f, 5.0f);
      } else if (key == "AmbientOcclusionStrength") {
         image.ambientOcclusionStrength = std::clamp(value, 0.0f, 1.0f);
      } else if (key == "SampleCount" && (value == 1.0f || value == 2.0f || value == 4.0f || value == 8.0f)) {
         image.sampleCount = static_cast<uint32_t>(value);
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      file.m_Viewport->SetImageSettings(file.m_ViewportImage);
   };
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, ImGuiTextBuffer* out) {
      const ViewportImageSettings& image = static_cast<const EditorSettingsFile*>(registered->UserData)->m_ViewportImage;
      out->append(std::format("[{}][Settings]\nBloom={}\nBloomStrength={}\n", registered->TypeName, image.isBloomEnabled ? 1 : 0, image.bloomStrength).c_str());
      out->append(std::format("AmbientOcclusion={}\nAmbientOcclusionRadius={}\nAmbientOcclusionStrength={}\n", image.isAmbientOcclusionEnabled ? 1 : 0, image.ambientOcclusionRadius, image.ambientOcclusionStrength).c_str());
      out->append(std::format("SampleCount={}\n\n", image.sampleCount).c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


void
EditorSettingsFile::AddViewportToolsHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "ViewportTools";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(registered->UserData)->m_ViewportTools;
   };
   // A value that is not one of these leaves the setting as it was.
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      ViewportToolSettings& tools = *static_cast<ViewportToolSettings*>(entry);
      const std::string_view setting = line;
      if (setting == "Grid=0" || setting == "Grid=1") {
         tools.isGridVisible = setting.back() == '1';
      } else if (setting == "Icons=0" || setting == "Icons=1") {
         tools.areIconsVisible = setting.back() == '1';
      } else if (setting == "GizmoOperation=Translate") {
         tools.gizmoOperation = TransformGizmo::Operation::Translate;
      } else if (setting == "GizmoOperation=Rotate") {
         tools.gizmoOperation = TransformGizmo::Operation::Rotate;
      } else if (setting == "GizmoOperation=Scale") {
         tools.gizmoOperation = TransformGizmo::Operation::Scale;
      } else if (setting == "GizmoSpace=World") {
         tools.gizmoSpace = TransformGizmo::Space::World;
      } else if (setting == "GizmoSpace=Local") {
         tools.gizmoSpace = TransformGizmo::Space::Local;
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(registered->UserData);
      file.m_Viewport->SetToolSettings(file.m_ViewportTools);
   };
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* registered, ImGuiTextBuffer* out) {
      const ViewportToolSettings& tools = static_cast<const EditorSettingsFile*>(registered->UserData)->m_ViewportTools;
      out->appendf("[%s][Settings]\nGrid=%d\nIcons=%d\n", registered->TypeName, tools.isGridVisible ? 1 : 0, tools.areIconsVisible ? 1 : 0);
      out->appendf("GizmoOperation=%s\nGizmoSpace=%s\n\n", GetGizmoOperationName(tools.gizmoOperation), GetGizmoSpaceName(tools.gizmoSpace));
   };
   ImGui::AddSettingsHandler(&handler);
}


// Records which panels are open, after they have drawn: closing one from its tab or the View
// menu, or a panel opening itself to show something, all change it. A change marks ImGui's
// settings as needing saving, as moving a panel does.
void
EditorSettingsFile::UpdatePanels() {
   for (const std::unique_ptr<Panel>& panel : *m_Panels) {
      const bool isOpen = panel->IsOpen();
      const auto [saved, isNew] = m_PanelStates.try_emplace(panel->GetName(), isOpen);
      if (isNew || saved->second != isOpen) {
         saved->second = isOpen;
         ImGui::MarkIniSettingsDirty();
      }
   }
}


// Records the viewport's settings when its toolbar or shortcuts have changed them, as UpdatePanels
// does for the panels.
void
EditorSettingsFile::UpdateViewport() {
   if (m_Viewport->GetExposure() != m_ViewportExposure) {
      m_ViewportExposure = m_Viewport->GetExposure();
      ImGui::MarkIniSettingsDirty();
   }
   if (m_Viewport->GetImageSettings() != m_ViewportImage) {
      m_ViewportImage = m_Viewport->GetImageSettings();
      ImGui::MarkIniSettingsDirty();
   }
   if (const ViewportToolSettings tools = m_Viewport->GetToolSettings(); tools != m_ViewportTools) {
      m_ViewportTools = tools;
      ImGui::MarkIniSettingsDirty();
   }
}

}
