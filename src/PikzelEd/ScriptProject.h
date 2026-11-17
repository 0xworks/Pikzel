#pragma once

#include <filesystem>
#include <string>

namespace Pikzel {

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

private:
   std::filesystem::path GetScriptsDirectory() const;
   std::filesystem::path GetBuildDirectory() const;
   // The project's .csproj, or an empty path if there is not exactly one.
   std::filesystem::path FindProjectFile() const;
   // Every source file's name, size and time of last change, and the engine assembly's, as text:
   // when it differs from the last build's, something changed.
   std::string ComputeFingerprint() const;

   std::filesystem::path m_ProjectDirectory;
   std::string m_BuiltFingerprint;
};

}
