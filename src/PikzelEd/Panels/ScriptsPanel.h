#pragma once

#include "PikzelEd/CodeEditor.h"
#include "PikzelEd/Panels/Panel.h"
#include "PikzelEd/ScriptProject.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace Pikzel {

// Shows the project's C# scripts: the source files in its Scripts folder, and the classes each
// declares, so that they can be found and opened without leaving the editor.
//
// The editor does not edit C# itself. An IDE does that far better (completion, refactoring,
// debugging), so the panel opens files in the user's chosen code editor (see CodeEditor.h):
// double-clicking a file opens it, and double-clicking a class opens its file at the class. The
// classes the built scripts define as script classes (public subclasses of Pikzel.Script) are
// marked as such; other classes, such as helpers, are listed but muted.
//
// New Script writes a new script from a template and reports it to onCreated, for the editor to
// open. Open Project opens the whole C# project, and Build builds it now, rather than waiting for
// a saved file to set off a build; both are the editor's to do, through callbacks.
//
// The files and classes are read from disk when Refresh is called, which the editor does
// whenever it builds the scripts, and on the panel's Refresh button, not every frame.
class ScriptsPanel final : public Panel {
public:
   struct Callbacks {
      std::function<void(const SourceLocation&)> onOpen;
      std::function<void()> onOpenProject;
      std::function<void()> onBuild;
      std::function<void(const std::filesystem::path&)> onCreated;
   };

   ScriptsPanel(const ScriptProject& project, Callbacks callbacks);

   // Reads the scripts' files and the classes they declare again.
   void Refresh();
   // Shows the panel, with the New Script dialog open.
   void RequestNewScript();

protected:
   void OnImGui(EditorContext& context) override;

private:
   struct SourceFile {
      std::filesystem::path path;
      // Relative to the Scripts folder, for showing.
      std::string label;
      std::vector<ScriptClassDeclaration> classes;
   };

   void DrawFile(const SourceFile& file, const EditorContext& context);
   void DrawNewScriptDialog();

   const ScriptProject& m_Project;
   Callbacks m_Callbacks;
   std::vector<SourceFile> m_Files;
   bool m_IsNewScriptRequested = false;
   // The class name being typed into the New Script dialog, and why the last try failed.
   std::string m_NewScriptName;
   std::string m_NewScriptError;
};

}
