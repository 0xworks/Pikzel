#include "PikzelEd/ScriptProject.h"

#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Platform/Process.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Pikzel {

namespace {

constexpr std::string_view ProjectFileName = "GameScripts.csproj";

// The project file of a new project's scripts. It imports the props file the editor writes (see
// ScriptProject.h), and leaves bin and obj, where an IDE building the project on its own puts its
// files, out of the build: they hold generated sources that would otherwise be compiled twice.
constexpr std::string_view ProjectFileText = R"xml(<!--
   The project's C# scripts, built by the Pikzel editor when play starts (see docs/Scripting.md in
   the engine). Pikzel.props, written by the editor, says where the engine's Pikzel.Managed.dll is.
-->
<Project Sdk="Microsoft.NET.Sdk">

   <Import Project="$(MSBuildProjectDirectory)/../Library/Scripts/Pikzel.props" Condition="Exists('$(MSBuildProjectDirectory)/../Library/Scripts/Pikzel.props')" />

   <PropertyGroup>
      <TargetFramework>net10.0</TargetFramework>
      <Nullable>enable</Nullable>
      <ImplicitUsings>disable</ImplicitUsings>
      <RootNamespace>Game</RootNamespace>
      <DefaultItemExcludes>$(DefaultItemExcludes);bin/**;obj/**</DefaultItemExcludes>
   </PropertyGroup>

   <ItemGroup>
      <!-- Not copied: the engine runs its own copy. -->
      <Reference Include="Pikzel.Managed">
         <HintPath>$(PikzelManagedDirectory)/Pikzel.Managed.dll</HintPath>
         <Private>false</Private>
      </Reference>
   </ItemGroup>

</Project>
)xml";

// Library/Scripts/Pikzel.props, which tells the project where the engine's assembly is.
constexpr std::string_view PropsFileFormat = R"xml(<!-- Written by the Pikzel editor before each build of the scripts: where the engine is. -->
<Project>
   <PropertyGroup>
      <PikzelManagedDirectory>{}</PikzelManagedDirectory>
   </PropertyGroup>
</Project>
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


void WriteTextFile(const std::filesystem::path& path, const std::string_view text) {
   std::ofstream file(path, std::ios::binary);
   file << text;
   if (!file) {
      throw std::runtime_error(std::format("Failed to write '{}'", Filesystem::ToUtf8(path)));
   }
}


// Whether a path, relative to the Scripts folder, is in a folder an IDE builds into.
bool IsBuildOutput(const std::filesystem::path& relative) {
   const auto first = *relative.begin();
   return first == "bin" || first == "obj";
}


bool IsSourceFile(const std::filesystem::path& path) {
   static constexpr std::array extensions = {".cs", ".csproj", ".props", ".targets", ".json"};
   const std::string extension = path.extension().string();
   return std::ranges::contains(extensions, extension);
}


// Logs dotnet's output: its errors and warnings, one message each, as MSBuild prints them:
//    X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected [X:\Game\Scripts\GameScripts.csproj]
// The project in brackets at the end is dropped, as there is only one. Returns how many errors
// there were.
size_t LogBuildOutput(const std::string_view output) {
   size_t errorCount = 0;
   size_t start = 0;
   while (start < output.size()) {
      size_t end = output.find('\n', start);
      if (end == std::string_view::npos) {
         end = output.size();
      }
      std::string_view line = output.substr(start, end - start);
      start = end + 1;

      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
         line.remove_suffix(1);
      }
      if (line.ends_with(".csproj]")) {
         if (const size_t bracket = line.rfind(" ["); bracket != std::string_view::npos) {
            line = line.substr(0, bracket);
         }
      }
      if (line.find(": error ") != std::string_view::npos) {
         PKZL_LOG_ERROR("{}", line);
         ++errorCount;
      } else if (line.find(": warning ") != std::string_view::npos) {
         PKZL_LOG_WARN("{}", line);
      }
   }
   return errorCount;
}

}


ScriptProject::ScriptProject(std::filesystem::path projectDirectory)
: m_ProjectDirectory(std::move(projectDirectory)) {}


void ScriptProject::Create(const std::filesystem::path& projectDirectory) {
   const std::filesystem::path scripts = projectDirectory / "Scripts";
   std::error_code error;
   std::filesystem::create_directories(scripts, error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(scripts), error.message()));
   }
   WriteTextFile(scripts / ProjectFileName, ProjectFileText);
   WriteTextFile(scripts / "Spinner.cs", ExampleScriptText);
}


bool ScriptProject::Exists() const {
   return !FindProjectFile().empty();
}


bool ScriptProject::IsBuildNeeded() const {
   return m_BuiltFingerprint.empty() || ComputeFingerprint() != m_BuiltFingerprint;
}


bool ScriptProject::Build() {
   const std::filesystem::path projectFile = FindProjectFile();
   if (projectFile.empty()) {
      PKZL_LOG_ERROR("The project's Scripts folder must hold exactly one .csproj");
      return false;
   }
   const std::string fingerprint = ComputeFingerprint();

   // Tells the project where the engine's assembly is (see ScriptProject.h).
   const std::filesystem::path buildDirectory = GetBuildDirectory();
   const std::filesystem::path managedDirectory = Filesystem::GetExecutableDirectory() / "Managed";
   try {
      std::filesystem::create_directories(buildDirectory);
      WriteTextFile(buildDirectory / "Pikzel.props", std::format(PropsFileFormat, Filesystem::ToUtf8(managedDirectory)));
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Failed to prepare the scripts' build: {}", e.what());
      return false;
   }

   // As CMake builds the engine's own assembly (see cmake/Dotnet.cmake): --disable-build-servers
   // so that no MSBuild or compiler server is left running holding the output pipe open, which
   // would keep RunProcess waiting; intermediate files in the build directory rather than beside
   // the sources. Debug, so that a debugger attached to the editor can step through scripts.
   PKZL_LOG_INFO("Building scripts: {}", Filesystem::ToUtf8(projectFile));
   const auto start = std::chrono::steady_clock::now();
   const std::vector<std::string> arguments = {
      "build",
      Filesystem::ToUtf8(projectFile),
      "--nologo",
      "--disable-build-servers",
      "--verbosity",
      "quiet",
      "-consoleLoggerParameters:NoSummary",
      "--configuration",
      "Debug",
      "--output",
      Filesystem::ToUtf8(buildDirectory / "bin"),
      std::format("-property:BaseIntermediateOutputPath={}/", Filesystem::ToUtf8(buildDirectory / "obj")),
   };
   ProcessResult result;
   try {
      result = RunProcess("dotnet", arguments, GetScriptsDirectory());
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Failed to run dotnet to build the scripts. Building scripts needs the .NET 10 SDK (or later) on the PATH. {}", e.what());
      return false;
   }

   const size_t errorCount = LogBuildOutput(result.output);
   if (result.exitCode != 0) {
      if (errorCount == 0) {
         PKZL_LOG_ERROR("{}", result.output);
      }
      PKZL_LOG_ERROR("The scripts failed to build ({} errors)", errorCount);
      return false;
   }
   const auto seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
   PKZL_LOG_INFO("Built scripts in {:.1f} s", seconds);
   m_BuiltFingerprint = fingerprint;
   return true;
}


std::filesystem::path ScriptProject::GetAssemblyPath() const {
   const std::filesystem::path projectFile = FindProjectFile();
   return GetBuildDirectory() / "bin" / projectFile.stem().concat(".dll");
}


std::filesystem::path ScriptProject::GetScriptsDirectory() const {
   return m_ProjectDirectory / "Scripts";
}


std::filesystem::path ScriptProject::GetBuildDirectory() const {
   return m_ProjectDirectory / "Library" / "Scripts";
}


std::filesystem::path ScriptProject::FindProjectFile() const {
   std::error_code error;
   std::filesystem::path found;
   for (const auto& entry : std::filesystem::directory_iterator(GetScriptsDirectory(), error)) {
      if (entry.is_regular_file(error) && entry.path().extension() == ".csproj") {
         if (!found.empty()) {
            return {};
         }
         found = entry.path();
      }
   }
   return found;
}


std::string ScriptProject::ComputeFingerprint() const {
   std::vector<std::string> entries;
   std::error_code error;
   const std::filesystem::path scripts = GetScriptsDirectory();
   for (auto it = std::filesystem::recursive_directory_iterator(scripts, std::filesystem::directory_options::skip_permission_denied, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
      const std::filesystem::path relative = it->path().lexically_relative(scripts);
      if (it->is_directory(error) && IsBuildOutput(relative)) {
         it.disable_recursion_pending();
         continue;
      }
      if (!it->is_regular_file(error) || !IsSourceFile(it->path())) {
         continue;
      }
      entries.push_back(std::format("{}|{}|{}", Filesystem::ToUtf8(relative), it->file_size(error), it->last_write_time(error).time_since_epoch().count()));
   }
   // The scripts are built against the engine's assembly, so a new engine needs them rebuilt.
   const std::filesystem::path engineAssembly = Filesystem::GetExecutableDirectory() / "Managed" / "Pikzel.Managed.dll";
   entries.push_back(std::format("engine|{}", std::filesystem::last_write_time(engineAssembly, error).time_since_epoch().count()));

   std::ranges::sort(entries);
   std::string fingerprint;
   for (const std::string& entry : entries) {
      fingerprint += entry;
      fingerprint += '\n';
   }
   return fingerprint;
}

}
