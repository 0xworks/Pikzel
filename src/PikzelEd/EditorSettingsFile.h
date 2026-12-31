#pragma once

#include "PikzelEd/CodeEditor.h"
#include "PikzelEd/Panels/ViewportPanel.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Pikzel {

class Panel;

// The editor's own sections of ImGui's settings file, PikzelEd.ini: what the user has chosen for the
// machine, rather than for a project, and so is kept with the layout of the panels.
//
//    [Panel][Graph]                 which panels are open
//    Open=0
//
//    [CodeEditor][Settings]         the program that opens source files (see CodeEditor.h)
//    Kind=Custom
//    Program=C:\Program Files\JetBrains\JetBrains Rider 2026.2\bin\rider64.exe
//    FileArguments=--line {line} --column {column} {file}
//    ProjectArguments={project}
//
//    [ViewportExposure][Settings]   the editor camera's exposure
//    Ev100=15
//    Automatic=1
//    Compensation=0
//
//    [ViewportImage][Settings]      the viewport's bloom, ambient occlusion and multisampling
//    Bloom=1
//    BloomStrength=0.04
//    AmbientOcclusion=1
//    AmbientOcclusionRadius=0.75
//    AmbientOcclusionStrength=1
//    SampleCount=4
//
//    [ViewportTools][Settings]      what the viewport draws over the scene, and its gizmo's mode
//    Grid=1
//    Icons=1
//    GizmoOperation=Translate       or Rotate, or Scale
//    GizmoSpace=World               or Local
//
// ImGui reads and writes the file (see ImGuiLayer), and calls back for each section. It writes it for
// the last time as the ImGuiLayer is destroyed, when the panels have gone, so everything it writes is
// kept here, never read from the panels then. For the same reason this must outlive the ImGuiLayer:
// declare it first.
class EditorSettingsFile {
public:
   EditorSettingsFile() = default;

   // ImGui keeps a pointer to it.
   EditorSettingsFile(const EditorSettingsFile&) = delete;
   EditorSettingsFile& operator=(const EditorSettingsFile&) = delete;
   EditorSettingsFile(EditorSettingsFile&&) = delete;
   EditorSettingsFile& operator=(EditorSettingsFile&&) = delete;

   // Has ImGui read and write the sections: before the first frame, which is when ImGuiLayer reads
   // the file. What it reads is given to the panels and the viewport, which is one of them. Both must
   // stay where they are for as long as frames are drawn.
   void AddHandlers(const std::vector<std::unique_ptr<Panel>>& panels, ViewportPanel& viewport);
   // Records what the user has changed in the panels and the viewport, after they have drawn, and has
   // ImGui save it.
   void Update();

   // Sets the viewport's exposure. Before the first frame, that is the default, used if the file has
   // none.
   void SetViewportExposure(const ViewportExposure& exposure);

   const CodeEditorSettings& GetCodeEditor() const;
   // Changes the code editor, and has ImGui save it.
   void SetCodeEditor(CodeEditorSettings codeEditor);

private:
   void AddPanelHandler();
   void AddCodeEditorHandler();
   void AddViewportExposureHandler();
   void AddViewportImageHandler();
   void AddViewportToolsHandler();
   void UpdatePanels();
   void UpdateViewport();

   const std::vector<std::unique_ptr<Panel>>* m_Panels = nullptr;
   ViewportPanel* m_Viewport = nullptr;
   // Whether each panel is open, by name.
   std::map<std::string, bool, std::less<>> m_PanelStates;
   ViewportExposure m_ViewportExposure;
   ViewportImageSettings m_ViewportImage;
   ViewportToolSettings m_ViewportTools;
   CodeEditorSettings m_CodeEditor;
};

}
