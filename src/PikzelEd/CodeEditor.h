#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace Pikzel {

// A place in a source file: what a compiler error, or a script class, points at. Lines and
// columns count from 1; 0 means not known.
struct SourceLocation {
   std::filesystem::path file;
   uint32_t line = 0;
   uint32_t column = 0;
};

// Which program the editor opens source files in.
enum class CodeEditorKind {
   // Whatever the operating system opens the file type with, as if it were double-clicked. It
   // is told nothing about lines.
   SystemDefault,
   // Through VS Code's vscode://file URL, which its installer registers: no need for it to be on
   // the PATH, and it goes to the line and column.
   VisualStudioCode,
   // The latest Visual Studio, found with vswhere (which every installation since 2017 has).
   // Windows only. Files open in a running instance if there is one, at their top: devenv has no
   // reliable way to be told a line from its command line.
   VisualStudio,
   // A program and arguments of the user's own, for any other IDE or editor.
   Custom,
};

// The user's choice of code editor, which the editor saves with its own settings (see
// Editor::AddCodeEditorSettingsHandler): it belongs to the machine, not to the project.
//
// The custom arguments are split into arguments at spaces (except within double quotes), and
// then each has these replaced: {file}, {line} and {column} for the file being opened, and
// {folder}, {project} and {solution} for the folder, project file and solution of a project being
// opened. Splitting before replacing means that a path with spaces in it stays one argument. The
// solution is in the project's Library (see ScriptProject::PrepareSolution), and opening it rather
// than the project keeps an IDE's own files out of the Scripts folder. For JetBrains Rider:
//    program           C:\Program Files\JetBrains\JetBrains Rider 2026.2\bin\rider64.exe
//    file arguments    --line {line} --column {column} {file}
//    project arguments {solution}
struct CodeEditorSettings {
   CodeEditorKind kind = CodeEditorKind::SystemDefault;
   std::string program;
   std::string fileArguments = "{file}";
   std::string projectArguments = "{folder}";
};

inline constexpr std::array AllCodeEditorKinds = {CodeEditorKind::SystemDefault, CodeEditorKind::VisualStudioCode, CodeEditorKind::VisualStudio, CodeEditorKind::Custom};

// The name of the kind, for menus and the settings file, and the kind with a name.
const char* GetCodeEditorKindName(CodeEditorKind kind);
std::optional<CodeEditorKind> FindCodeEditorKind(std::string_view name);

// Opens the file in the chosen editor, at the line and column if the editor can be told them
// and they are known. Throws std::runtime_error if the editor cannot be started.
void OpenInCodeEditor(const CodeEditorSettings& settings, const SourceLocation& location);

// A project to open: its folder, for an editor that works with folders, and its project file and
// a solution for it, for one that works with projects or solutions.
struct CodeProject {
   std::filesystem::path folder;
   std::filesystem::path projectFile;
   std::filesystem::path solutionFile;
};

// Opens a project in the chosen editor. Throws std::runtime_error if the editor cannot be started.
void OpenProjectInCodeEditor(const CodeEditorSettings& settings, const CodeProject& project);

}
