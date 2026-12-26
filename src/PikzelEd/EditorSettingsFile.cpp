#include "PikzelEd/EditorSettingsFile.h"
#include "PikzelEd/Panels/Panel.h"

// ImGuiSettingsHandler is part of ImGui's internal API.
#include <imgui_internal.h>

#include <charconv>
#include <cmath>
#include <format>
#include <string_view>
#include <system_error>
#include <utility>

namespace Pikzel {

void
EditorSettingsFile::AddHandlers(const std::vector<std::unique_ptr<Panel>>& panels, ViewportPanel& viewport) {
   m_Panels = &panels;
   m_Viewport = &viewport;
   AddPanelHandler();
   AddCodeEditorHandler();
   AddViewportHandler();
}


void
EditorSettingsFile::Update() {
   UpdatePanels();
   UpdateViewportExposure();
}


void
EditorSettingsFile::SetViewportExposure(const ViewportExposure& exposure) {
   m_ViewportExposure = exposure;
   m_Viewport->SetExposure(exposure);
}


const ViewportExposure&
EditorSettingsFile::GetViewportExposure() const {
   return m_ViewportExposure;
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
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char* name) -> void* {
      EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(handler->UserData);
      return &file.m_PanelStates.try_emplace(name, true).first->second;
   };
   handler.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
      const std::string_view setting = line;
      if (setting == "Open=0" || setting == "Open=1") {
         *static_cast<bool*>(entry) = setting.back() == '1';
      }
   };
   handler.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(handler->UserData);
      for (const std::unique_ptr<Panel>& panel : *file.m_Panels) {
         if (const auto saved = file.m_PanelStates.find(panel->GetName()); saved != file.m_PanelStates.end()) {
            panel->SetOpen(saved->second);
         }
      }
   };
   // Writes from m_PanelStates alone, not the panels: the last save happens as the ImGuiLayer is
   // destroyed, when the panels already have been.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(handler->UserData);
      for (const auto& [name, isOpen] : file.m_PanelStates) {
         out->appendf("[%s][%s]\nOpen=%d\n\n", handler->TypeName, name.c_str(), isOpen ? 1 : 0);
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
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(handler->UserData)->m_CodeEditor;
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
      const CodeEditorSettings& settings = static_cast<const EditorSettingsFile*>(handler->UserData)->m_CodeEditor;
      out->appendf("[%s][Settings]\n", handler->TypeName);
      out->appendf("Kind=%s\n", GetCodeEditorKindName(settings.kind));
      out->appendf("Program=%s\n", settings.program.c_str());
      out->appendf("FileArguments=%s\n", settings.fileArguments.c_str());
      out->appendf("ProjectArguments=%s\n\n", settings.projectArguments.c_str());
   };
   ImGui::AddSettingsHandler(&handler);
}


// The editor camera's exposure is a choice about how to look at scenes, not part of any scene.
void
EditorSettingsFile::AddViewportHandler() {
   ImGuiSettingsHandler handler;
   handler.TypeName = "ViewportExposure";
   handler.TypeHash = ImHashStr(handler.TypeName);
   handler.UserData = this;
   handler.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char*) -> void* {
      return &static_cast<EditorSettingsFile*>(handler->UserData)->m_ViewportExposure;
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
      const EditorSettingsFile& file = *static_cast<EditorSettingsFile*>(handler->UserData);
      file.m_Viewport->SetExposure(file.m_ViewportExposure);
   };
   // Not from the viewport, which has gone by the last save, as the other panels have.
   handler.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* out) {
      const ViewportExposure& exposure = static_cast<const EditorSettingsFile*>(handler->UserData)->m_ViewportExposure;
      out->append(std::format("[{}][Settings]\nEv100={}\nAutomatic={}\nCompensation={}\n\n", handler->TypeName, exposure.ev100, exposure.isAutomatic ? 1 : 0, exposure.compensation).c_str());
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


// Records the viewport's exposure when its toolbar has changed it, as UpdatePanels does for
// the panels.
void
EditorSettingsFile::UpdateViewportExposure() {
   if (m_Viewport->GetExposure() != m_ViewportExposure) {
      m_ViewportExposure = m_Viewport->GetExposure();
      ImGui::MarkIniSettingsDirty();
   }
}

}
