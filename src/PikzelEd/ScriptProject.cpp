#include "PikzelEd/ScriptProject.h"

#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view ProjectFileName = "GameScripts.csproj";

// The project file of a new project's scripts. It imports the props file the editor writes (see
// ScriptProject.h), and keeps everything a build writes out of the Scripts folder (see "Keeping
// Scripts clean" in docs/Scripting.md).
//
// MSBuild's bin and obj folders are set by the SDK's props, from BaseOutputPath and
// BaseIntermediateOutputPath, and must be set before them to move them. <Project Sdk="..."> imports
// those props before the first line of the project, which leaves only a Directory.Build.props
// beside or above the project to set them in. Importing the SDK explicitly, with Sdk.props and
// Sdk.targets, puts the project's own properties first instead, and keeps it one file.
constexpr std::string_view ProjectFileText = R"xml(<!--
   The project's C# scripts, built by the Pikzel editor whenever they change (see docs/Scripting.md in
   the engine). Pikzel.props, written by the editor, says where the engine's Pikzel.Managed.dll is.

   The SDK is imported explicitly, rather than with <Project Sdk="...">, so that the build's
   folders can be moved before it sets them: builds go to the project's Library, in bin/<Configuration>
   and obj/<Configuration>, whether the editor or an IDE runs them, and this folder holds only sources.
-->
<Project>

   <PropertyGroup>
      <PikzelLibraryDirectory>$(MSBuildProjectDirectory)/../Library/Scripts</PikzelLibraryDirectory>
      <BaseIntermediateOutputPath>$(PikzelLibraryDirectory)/obj/</BaseIntermediateOutputPath>
      <BaseOutputPath>$(PikzelLibraryDirectory)/bin/</BaseOutputPath>
      <!-- bin/Debug rather than bin/Debug/net10.0: there is only one target framework. -->
      <AppendTargetFrameworkToOutputPath>false</AppendTargetFrameworkToOutputPath>
   </PropertyGroup>

   <Import Project="Sdk.props" Sdk="Microsoft.NET.Sdk" />
   <Import Project="$(PikzelLibraryDirectory)/Pikzel.props" Condition="Exists('$(PikzelLibraryDirectory)/Pikzel.props')" />

   <PropertyGroup>
      <TargetFramework>net10.0</TargetFramework>
      <Nullable>enable</Nullable>
      <ImplicitUsings>disable</ImplicitUsings>
      <RootNamespace>Game</RootNamespace>
   </PropertyGroup>

   <ItemGroup>
      <!-- Not copied: the engine runs its own copy. -->
      <Reference Include="Pikzel.Managed">
         <HintPath>$(PikzelManagedDirectory)/Pikzel.Managed.dll</HintPath>
         <Private>false</Private>
      </Reference>
   </ItemGroup>

   <Import Project="Sdk.targets" Sdk="Microsoft.NET.Sdk" />

</Project>
)xml";

// Library/Scripts/<project>.slnx, the solution an IDE opens the scripts through (see
// ScriptProject::PrepareSolution). {} is the project file's path, relative to the solution.
constexpr std::string_view SolutionFileFormat = R"xml(<!-- Written by the Pikzel editor: the scripts' project, for opening in an IDE. -->
<Solution>
  <Project Path="{}" />
</Solution>
)xml";

constexpr std::string_view ExampleScriptText = R"cs(using System.Numerics;

using Pikzel;

namespace Game {

// An example script: put a Script component on an entity, choose Game.Spinner as its class, and
// press Play to see the entity turn.
public class Spinner : Script {
   // Radians per second.
   private const float Speed = 1.0f;

   protected override void OnCreate() {
      Log.Info($"Spinner created on '{Entity.Name}'");
   }

   protected override void OnUpdate(float deltaTime) {
      Entity.Rotation = Quaternion.Concatenate(Entity.Rotation, Quaternion.CreateFromAxisAngle(Vector3.UnitY, Speed * deltaTime));
   }
}

}
)cs";


// A new script, made with New Script. {0} is the namespace and {1} the class.
constexpr std::string_view NewScriptFormat = R"cs(using System.Numerics;

using Pikzel;

namespace {0} {{

public class {1} : Script {{
   protected override void OnCreate() {{
   }}

   protected override void OnUpdate(float deltaTime) {{
   }}

   protected override void OnDestroy() {{
   }}
}}

}}
)cs";

// C#'s reserved keywords, which cannot name a class (without an @, which New Script does not
// offer).
constexpr std::array<std::string_view, 77> CSharpKeywords = {
   "abstract",
   "as",
   "base",
   "bool",
   "break",
   "byte",
   "case",
   "catch",
   "char",
   "checked",
   "class",
   "const",
   "continue",
   "decimal",
   "default",
   "delegate",
   "do",
   "double",
   "else",
   "enum",
   "event",
   "explicit",
   "extern",
   "false",
   "finally",
   "fixed",
   "float",
   "for",
   "foreach",
   "goto",
   "if",
   "implicit",
   "in",
   "int",
   "interface",
   "internal",
   "is",
   "lock",
   "long",
   "namespace",
   "new",
   "null",
   "object",
   "operator",
   "out",
   "override",
   "params",
   "private",
   "protected",
   "public",
   "readonly",
   "ref",
   "return",
   "sbyte",
   "sealed",
   "short",
   "sizeof",
   "stackalloc",
   "static",
   "string",
   "struct",
   "switch",
   "this",
   "throw",
   "true",
   "try",
   "typeof",
   "uint",
   "ulong",
   "unchecked",
   "unsafe",
   "ushort",
   "using",
   "virtual",
   "void",
   "volatile",
   "while",
};


std::string
ReadTextFile(const std::filesystem::path& path) {
   std::ifstream file(path, std::ios::binary);
   std::ostringstream text;
   text << file.rdbuf();
   return std::move(text).str();
}


// The namespace new scripts go in: the project's RootNamespace, which is what an IDE uses for a
// new class too, or Game, which new projects have, if the project does not say.
std::string
FindRootNamespace(const std::filesystem::path& projectFile) {
   static const std::regex rootNamespace(R"(<RootNamespace>\s*([A-Za-z_][\w.]*)\s*</RootNamespace>)");
   const std::string text = ReadTextFile(projectFile);
   std::smatch match;
   if (std::regex_search(text, match, rootNamespace)) {
      return match[1].str();
   }
   return "Game";
}


// Blanks out the comments in a line of C#, given whether a /* */ comment was open at its start,
// and notes whether one is open at its end. They become spaces rather than being removed, so that
// columns stay where they were. Strings are not recognised, so a // or /* inside one is taken as
// a comment: harmless here, where only declarations are looked for.
std::string
BlankComments(std::string line, bool& isInBlockComment) {
   size_t i = 0;
   while (i < line.size()) {
      if (isInBlockComment) {
         const size_t end = line.find("*/", i);
         const size_t stop = end == std::string::npos ? line.size() : end + 2;
         std::fill(line.begin() + static_cast<std::ptrdiff_t>(i), line.begin() + static_cast<std::ptrdiff_t>(stop), ' ');
         isInBlockComment = end == std::string::npos;
         i = stop;
      } else if (line.compare(i, 2, "//") == 0) {
         std::fill(line.begin() + static_cast<std::ptrdiff_t>(i), line.end(), ' ');
         break;
      } else if (line.compare(i, 2, "/*") == 0) {
         line[i] = ' ';
         line[i + 1] = ' ';
         isInBlockComment = true;
         i += 2;
      } else {
         ++i;
      }
   }
   return line;
}


// The part of a full class name after its namespace.
std::string_view
GetShortName(const std::string_view fullName) {
   const size_t dot = fullName.rfind('.');
   return dot == std::string_view::npos ? fullName : fullName.substr(dot + 1);
}


void
WriteTextFile(const std::filesystem::path& path, const std::string_view text) {
   std::ofstream file(path, std::ios::binary);
   file << text;
   if (!file) {
      throw std::runtime_error(std::format("Failed to write '{}'", Filesystem::ToUtf8(path)));
   }
}


}


ScriptProject::ScriptProject(std::filesystem::path projectDirectory)
: m_ProjectDirectory(std::move(projectDirectory))
, m_Builder(m_ProjectDirectory) {}


void
ScriptProject::Create(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path scripts = projectDirectory / "Scripts";
   std::error_code error;
   std::filesystem::create_directories(scripts, error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(scripts), error.message()));
   }
   WriteTextFile(scripts / ProjectFileName, ProjectFileText);
   WriteTextFile(scripts / "Spinner.cs", ExampleScriptText);
}


bool
ScriptProject::Exists() const {
   return !FindProjectFile().empty();
}


ScriptBuilder&
ScriptProject::GetBuilder() {
   return m_Builder;
}


const ScriptBuilder&
ScriptProject::GetBuilder() const {
   return m_Builder;
}


std::vector<std::filesystem::path>
ScriptProject::FindSourceFiles() const {
   std::vector<std::filesystem::path> files;
   std::error_code error;
   const std::filesystem::path scripts = GetScriptsDirectory();
   for (auto it = std::filesystem::recursive_directory_iterator(scripts, std::filesystem::directory_options::skip_permission_denied, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
      if (it->is_regular_file(error) && it->path().extension() == ".cs") {
         files.push_back(it->path());
      }
   }
   std::ranges::sort(files);
   return files;
}


std::vector<ScriptClassDeclaration>
ScriptProject::FindClasses() const {
   static const std::regex namespacePattern(R"(\bnamespace\s+([A-Za-z_][\w.]*))");
   static const std::regex classPattern(R"(\bclass\s+([A-Za-z_]\w*))");

   std::vector<ScriptClassDeclaration> classes;
   for (const std::filesystem::path& file : FindSourceFiles()) {
      std::istringstream text(ReadTextFile(file));
      std::string currentNamespace;
      bool isInBlockComment = false;
      uint32_t lineNumber = 0;
      for (std::string line; std::getline(text, line);) {
         ++lineNumber;
         const std::string code = BlankComments(std::move(line), isInBlockComment);
         if (std::smatch match; std::regex_search(code, match, namespacePattern)) {
            currentNamespace = match[1].str();
         }
         for (auto it = std::sregex_iterator(code.begin(), code.end(), classPattern); it != std::sregex_iterator(); ++it) {
            const std::string name = (*it)[1].str();
            classes.push_back({
               .fullName = currentNamespace.empty() ? name : std::format("{}.{}", currentNamespace, name),
               .location = {.file = file, .line = lineNumber, .column = static_cast<uint32_t>(it->position(1)) + 1},
            });
         }
      }
   }
   return classes;
}


std::optional<SourceLocation>
ScriptProject::FindClass(const std::string_view fullName) const {
   const std::vector<ScriptClassDeclaration> classes = FindClasses();
   if (const auto found = std::ranges::find(classes, fullName, &ScriptClassDeclaration::fullName); found != classes.end()) {
      return found->location;
   }
   const auto sameName = std::ranges::find_if(classes, [&](const ScriptClassDeclaration& declaration) {
      return GetShortName(declaration.fullName) == GetShortName(fullName);
   });
   if (sameName != classes.end()) {
      return sameName->location;
   }
   return std::nullopt;
}


bool
ScriptProject::IsValidClassName(const std::string_view name) {
   if (name.empty() || (name.front() >= '0' && name.front() <= '9')) {
      return false;
   }
   const bool isIdentifier = std::ranges::all_of(name, [](const char character) {
      return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') || character == '_';
   });
   return isIdentifier && !std::ranges::contains(CSharpKeywords, name);
}


std::filesystem::path
ScriptProject::CreateScript(const std::string_view className) const {
   if (!IsValidClassName(className)) {
      throw std::runtime_error(std::format("'{}' cannot name a C# class: use letters, digits and _, not starting with a digit, and not a C# keyword", className));
   }
   if (!Exists()) {
      Create(m_ProjectDirectory);
      PKZL_LOG_INFO("Created the project's Scripts folder, with an example script");
   }
   const std::filesystem::path path = GetScriptsDirectory() / std::format("{}.cs", className);
   std::error_code error;
   if (std::filesystem::exists(path, error)) {
      throw std::runtime_error(std::format("'{}' already exists", Filesystem::ToUtf8(path)));
   }
   WriteTextFile(path, std::format(NewScriptFormat, FindRootNamespace(FindProjectFile()), className));
   return path;
}


std::filesystem::path
ScriptProject::PrepareSolution() const {
   const std::filesystem::path projectFile = FindProjectFile();
   if (projectFile.empty()) {
      throw std::runtime_error("The project has no C# project to open: its Scripts folder must hold exactly one .csproj. Scripts > New Script makes one.");
   }
   // Before any build, the IDE needs the props too, to find the engine's assembly.
   m_Builder.WriteProps();
   const std::filesystem::path libraryDirectory = m_Builder.GetLibraryDirectory();
   const std::filesystem::path solution = libraryDirectory / projectFile.stem().concat(".slnx");
   const std::string relativeProject = Filesystem::ToUtf8(projectFile.lexically_relative(libraryDirectory).generic_u8string());
   WriteTextFile(solution, std::format(SolutionFileFormat, relativeProject));
   return solution;
}


std::filesystem::path
ScriptProject::GetScriptsDirectory() const {
   return m_Builder.GetScriptsDirectory();
}


std::filesystem::path
ScriptProject::FindProjectFile() const {
   return m_Builder.FindProjectFile();
}

}
