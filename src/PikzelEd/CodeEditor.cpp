#include "PikzelEd/CodeEditor.h"

#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Platform/Process.h"

#include <array>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace Pikzel {

namespace {

// A URL for VS Code to open a file at a line and column:
//    vscode://file/X:/Game/Scripts/Spinner.cs:12:7
// The path goes in as UTF-8 with forward slashes, and anything a URL cannot hold as it is (a
// space, a #, any non-ASCII byte) is percent-encoded.
std::string
MakeVisualStudioCodeUrl(const std::filesystem::path& path, const uint32_t line, const uint32_t column) {
   std::string url = "vscode://file/";
   for (char character : Filesystem::ToUtf8(path)) {
      if (character == '\\') {
         character = '/';
      }
      const auto byte = static_cast<unsigned char>(character);
      const bool isPlain = (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') || std::string_view("-._~/:").contains(character);
      if (isPlain) {
         url += character;
      } else {
         url += std::format("%{:02X}", byte);
      }
   }
   if (line > 0) {
      url += std::format(":{}", line);
      if (column > 0) {
         url += std::format(":{}", column);
      }
   }
   return url;
}


// Visual Studio's installer puts vswhere at a fixed place, and it reports where each installed
// Visual Studio is. -prerelease includes Insiders and Preview builds, which may be the only ones
// installed.
std::filesystem::path
FindVisualStudio() {
#ifdef _WIN32
   size_t size = 0;
   getenv_s(&size, nullptr, 0, "ProgramFiles(x86)");
   if (size == 0) {
      throw std::runtime_error("Visual Studio was not found: ProgramFiles(x86) is not set");
   }
   std::string programFiles(size, '\0');
   getenv_s(&size, programFiles.data(), size, "ProgramFiles(x86)");
   programFiles.resize(size - 1); // getenv_s counts the terminating null

   const std::filesystem::path vswhere = Filesystem::FromUtf8(programFiles) / "Microsoft Visual Studio" / "Installer" / "vswhere.exe";
   const std::array<std::string, 5> arguments = {"-latest", "-prerelease", "-property", "productPath", "-utf8"};
   ProcessResult result;
   try {
      result = RunProcess(vswhere, arguments);
   } catch (const std::exception&) {
      throw std::runtime_error("Visual Studio was not found: vswhere, which its installer provides, could not be run");
   }
   std::string_view path = result.output;
   while (!path.empty() && (path.back() == '\n' || path.back() == '\r' || path.back() == ' ')) {
      path.remove_suffix(1);
   }
   if (result.exitCode != 0 || path.empty()) {
      throw std::runtime_error("Visual Studio was not found: vswhere reports no installation");
   }
   return Filesystem::FromUtf8(path);
#else
   throw std::runtime_error("Visual Studio is only available on Windows");
#endif
}


// The values the custom arguments' placeholders are replaced with.
struct Placeholders {
   std::string file;
   std::string line = "1";
   std::string column = "1";
   std::string folder;
   std::string project;
   std::string solution;
};


void
ReplaceAll(std::string& text, const std::string_view placeholder, const std::string_view value) {
   for (size_t position = text.find(placeholder); position != std::string::npos; position = text.find(placeholder, position + value.size())) {
      text.replace(position, placeholder.size(), value);
   }
}


// Splits the arguments as a shell would split simple words (at spaces, but not within double
// quotes, which are removed), then fills in each one's placeholders.
std::vector<std::string>
ExpandArguments(const std::string_view arguments, const Placeholders& values) {
   std::vector<std::string> words;
   std::string word;
   bool isQuoted = false;
   bool hasWord = false;
   for (const char character : arguments) {
      if (character == '"') {
         isQuoted = !isQuoted;
         hasWord = true;
      } else if (character == ' ' && !isQuoted) {
         if (hasWord) {
            words.push_back(std::move(word));
            word.clear();
            hasWord = false;
         }
      } else {
         word += character;
         hasWord = true;
      }
   }
   if (hasWord) {
      words.push_back(std::move(word));
   }

   for (std::string& argument : words) {
      ReplaceAll(argument, "{file}", values.file);
      ReplaceAll(argument, "{line}", values.line);
      ReplaceAll(argument, "{column}", values.column);
      ReplaceAll(argument, "{folder}", values.folder);
      ReplaceAll(argument, "{project}", values.project);
      ReplaceAll(argument, "{solution}", values.solution);
   }
   return words;
}


void
StartCustomEditor(const CodeEditorSettings& settings, const std::string_view arguments, const Placeholders& values) {
   if (settings.program.empty()) {
      throw std::runtime_error("No program is set for the custom code editor: choose one in Scripts > Code Editor");
   }
   StartProcess(Filesystem::FromUtf8(settings.program), ExpandArguments(arguments, values));
}

}


const char*
GetCodeEditorKindName(const CodeEditorKind kind) {
   switch (kind) {
      case CodeEditorKind::SystemDefault:
         return "System Default";
      case CodeEditorKind::VisualStudioCode:
         return "Visual Studio Code";
      case CodeEditorKind::VisualStudio:
         return "Visual Studio";
      case CodeEditorKind::Custom:
         return "Custom";
   }
   return "System Default";
}


std::optional<CodeEditorKind>
FindCodeEditorKind(const std::string_view name) {
   for (const CodeEditorKind kind : AllCodeEditorKinds) {
      if (name == GetCodeEditorKindName(kind)) {
         return kind;
      }
   }
   return std::nullopt;
}


void
OpenInCodeEditor(const CodeEditorSettings& settings, const SourceLocation& location) {
   switch (settings.kind) {
      case CodeEditorKind::SystemDefault:
         OpenWithDefaultApplication(Filesystem::ToUtf8(location.file));
         return;
      case CodeEditorKind::VisualStudioCode:
         OpenWithDefaultApplication(MakeVisualStudioCodeUrl(location.file, location.line, location.column));
         return;
      case CodeEditorKind::VisualStudio: {
         // /edit opens the file in the running instance, rather than starting another.
         const std::array<std::string, 2> arguments = {"/edit", Filesystem::ToUtf8(location.file)};
         StartProcess(FindVisualStudio(), arguments);
         return;
      }
      case CodeEditorKind::Custom: {
         Placeholders values{.file = Filesystem::ToUtf8(location.file)};
         if (location.line > 0) {
            values.line = std::format("{}", location.line);
         }
         if (location.column > 0) {
            values.column = std::format("{}", location.column);
         }
         StartCustomEditor(settings, settings.fileArguments, values);
         return;
      }
   }
}


void
OpenProjectInCodeEditor(const CodeEditorSettings& settings, const CodeProject& project) {
   switch (settings.kind) {
      // The solution opens in whatever is associated with it, which is Visual Studio or Rider if
      // either is installed.
      case CodeEditorKind::SystemDefault:
         OpenWithDefaultApplication(Filesystem::ToUtf8(project.solutionFile));
         return;
      // VS Code works with folders, and its C# extension finds the project in it.
      case CodeEditorKind::VisualStudioCode:
         OpenWithDefaultApplication(MakeVisualStudioCodeUrl(project.folder, 0, 0));
         return;
      // The solution, rather than the .csproj, so that Visual Studio keeps its .vs folder beside
      // the solution, out of the scripts' folder.
      case CodeEditorKind::VisualStudio: {
         const std::array<std::string, 1> arguments = {Filesystem::ToUtf8(project.solutionFile)};
         StartProcess(FindVisualStudio(), arguments);
         return;
      }
      case CodeEditorKind::Custom:
         StartCustomEditor(settings, settings.projectArguments, {.folder = Filesystem::ToUtf8(project.folder), .project = Filesystem::ToUtf8(project.projectFile), .solution = Filesystem::ToUtf8(project.solutionFile)});
         return;
   }
}

}
