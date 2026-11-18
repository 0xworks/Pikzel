#pragma once

#include "PikzelEd/CodeEditor.h"

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Pikzel {

// A class declared in one of the scripts' source files, as ScriptProject::FindClasses finds it.
struct ScriptClassDeclaration {
   // Namespace included: "Game.Spinner".
   std::string fullName;
   SourceLocation location;
};

// A project's C# scripts, as the editor builds them (see "Game scripts" in docs/Scripting.md).
//
// The scripts live in the project's Scripts folder, beside Assets, as an ordinary C# project: a
// .csproj that references the engine's Pikzel.Managed.dll, and .cs files beside it, which can be
// opened and edited in any C# IDE. The editor builds it with `dotnet build` into the project's
// Library (Library/Scripts), which, like the compiled assets there, can always be rebuilt and is
// not kept in version control. The game assembly is named after the .csproj.
//
// The path to Pikzel.Managed.dll differs between machines and builds of the engine, so the
// project does not name it: it imports Library/Scripts/Pikzel.props, which the editor writes
// before each build. That also gives an IDE the reference, once the editor has built the scripts.
//
// Everything a build writes goes in Library, the IDE's builds included (the .csproj moves its bin
// and obj there), and so does the solution the editor opens it through (see PrepareSolution), so
// the Scripts folder holds only the .csproj and the .cs files.
class ScriptProject {
public:
   explicit ScriptProject(std::filesystem::path projectDirectory);

   // Creates the Scripts folder of a new project, with its .csproj and an example script. Throws
   // std::runtime_error if the files cannot be written.
   static void Create(const std::filesystem::path& projectDirectory);

   // Whether the project has scripts: a Scripts folder holding a .csproj.
   bool Exists() const;

   // Whether the scripts, or the engine's assembly, have changed since the last successful Build
   // (or there has been none).
   bool IsBuildNeeded() const;

   // Builds the scripts with dotnet. Compiler errors and warnings are logged, each on its own
   // line, so that they show in the console. Returns whether the build succeeded.
   bool Build();

   // Where Build puts the game assembly.
   std::filesystem::path GetAssemblyPath() const;

   // The Scripts folder, which may not exist.
   std::filesystem::path GetScriptsDirectory() const;
   // The project's .csproj, or an empty path if there is not exactly one.
   std::filesystem::path FindProjectFile() const;

   // The scripts' C# source files, sorted.
   std::vector<std::filesystem::path> FindSourceFiles() const;

   // The classes declared in the source files, and where.
   //
   // This reads the sources as text, looking for "namespace X" and "class Y" on lines that are
   // not comments, rather than asking the compiler. That finds the classes people write, one or
   // a few to a file in a namespace, in a few milliseconds and without a build, which is what the
   // editor needs to open a script class's file. It is fooled by what only a parser would get
   // right: a class name inside a multi-line comment or a string, or nested namespaces (where the
   // innermost one is taken as the class's whole namespace). The script classes the engine runs
   // still come from the built assembly; this only says where to look for them.
   std::vector<ScriptClassDeclaration> FindClasses() const;

   // Where the class with the full name is declared: the declaration with that name if there is
   // one, or else the first with the same name in any namespace, as after a namespace is renamed.
   std::optional<SourceLocation> FindClass(std::string_view fullName) const;

   // Whether name can be a new script's class: a C# identifier (ASCII letters, digits and _, not
   // starting with a digit) that is not a keyword.
   static bool IsValidClassName(std::string_view name);

   // Writes a new script, a class deriving from Pikzel.Script, to <className>.cs in the Scripts
   // folder, and returns its path. A project without scripts is given them first (see Create).
   // Throws std::runtime_error if the name is not valid, the file already exists, or it cannot
   // be written.
   std::filesystem::path CreateScript(std::string_view className) const;

   // Writes a solution for the scripts' project into Library/Scripts, and returns its path, for
   // opening the scripts in an IDE. An IDE keeps its own state beside the solution it opens
   // (Visual Studio's .vs folder, for example), so opening this rather than the .csproj keeps
   // that state in Library too, and the Scripts folder holds only sources. Also writes the props
   // file, so that the IDE finds the engine's assembly before the scripts have been built. Throws
   // std::runtime_error if there is no project, or the files cannot be written.
   std::filesystem::path PrepareSolution() const;

private:
   std::filesystem::path GetBuildDirectory() const;
   // Writes Library/Scripts/Pikzel.props. Throws std::runtime_error on failure.
   void WriteProps() const;
   // Every source file's name, size and time of last change, and the engine assembly's, as text:
   // when it differs from the last build's, something changed.
   std::string ComputeFingerprint() const;

   std::filesystem::path m_ProjectDirectory;
   std::string m_BuiltFingerprint;
};

}
