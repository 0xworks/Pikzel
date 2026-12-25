#include "Pikzel/Scripting/ScriptBuilder.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Core/Profiler.h"
#include "Pikzel/Platform/Process.h"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

namespace Pikzel {

namespace {

// The configuration scripts are built in while a game is developed. Debug, so that the JIT
// compiles them unoptimised and Visual Studio, attached with managed debugging, can step through
// them and show every local, and so that exceptions' stack traces have every frame.
constexpr std::string_view BuildConfiguration = "Debug";
// The configuration a game ships with (see BuildRelease): optimised.
constexpr std::string_view ReleaseConfiguration = "Release";

constexpr auto PollInterval = std::chrono::milliseconds(250);

// Library/Scripts/Pikzel.props, which tells the project where the engine's assembly is.
constexpr std::string_view PropsFileFormat = R"xml(<!-- Written by Pikzel before each build of the scripts: where the engine is. -->
<Project>
   <PropertyGroup>
      <PikzelManagedDirectory>{}</PikzelManagedDirectory>
   </PropertyGroup>
</Project>
)xml";

// What a build on the background thread works from: copies, so that it shares nothing with the
// builder while it runs.
struct BuildJob {
   std::filesystem::path projectFile;
   std::string configuration;
   std::filesystem::path outputDirectory;
   // Where to copy the build to be loaded (see "Loading a copy" in ScriptBuilder.h). Empty to
   // leave the build where it is.
   std::filesystem::path copyDirectory;
};


bool
IsSourceFile(const std::filesystem::path& path) {
   static constexpr std::array extensions = {".cs", ".csproj", ".props", ".targets", ".json"};
   const std::string extension = Filesystem::ToUtf8(path.extension());
   return std::ranges::contains(extensions, extension);
}


// Collects dotnet's errors and warnings, one line each, as MSBuild prints them:
//    X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected [X:\Game\Scripts\GameScripts.csproj]
// The project in brackets at the end is dropped, as there is only one. MSBuild prints each error
// twice when it summarises, which --consoleLoggerParameters:NoSummary turns off.
void
ParseBuildOutput(const std::string_view output, ScriptBuildResult& result) {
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
         result.errors.emplace_back(line);
      } else if (line.find(": warning ") != std::string_view::npos) {
         result.warnings.emplace_back(line);
      }
   }
}


// Runs on the background thread. Logs nothing: the result is logged on the thread that takes it,
// so that the build's messages appear in order with everything else.
ScriptBuildResult
RunBuild(const BuildJob& job) {
   const auto start = std::chrono::steady_clock::now();
   ScriptBuildResult result;

   // As CMake builds the engine's own assembly (see cmake/Dotnet.cmake): --disable-build-servers
   // so that no MSBuild or compiler server is left running holding the output pipe open, which
   // would keep RunProcess waiting. The project itself puts the build in Library.
   const std::vector<std::string> arguments = {
      "build",
      Filesystem::ToUtf8(job.projectFile),
      "--nologo",
      "--disable-build-servers",
      "--verbosity",
      "quiet",
      "-consoleLoggerParameters:NoSummary",
      "--configuration",
      job.configuration,
      // MSBuild takes properties from environment variables, and a Visual Studio developer prompt sets
      // Platform to x64, which would put the build in bin/x64 rather than in job.outputDirectory.
      "-property:Platform=AnyCPU",
   };
   try {
      const ProcessResult process = RunProcess("dotnet", arguments, job.projectFile.parent_path());
      ParseBuildOutput(process.output, result);
      result.isSuccess = process.exitCode == 0;
      if (!result.isSuccess) {
         result.output = process.output;
      }
   } catch (const std::exception& e) {
      result.output = std::format("Failed to run dotnet to build the scripts. Building scripts needs the .NET 10 SDK (or later) on the PATH. {}", e.what());
   }

   if (result.isSuccess && job.copyDirectory.empty()) {
      result.assemblyPath = job.outputDirectory / job.projectFile.stem().concat(".dll");
   } else if (result.isSuccess) {
      std::error_code error;
      std::filesystem::create_directories(job.copyDirectory, error);
      if (!error) {
         std::filesystem::copy(job.outputDirectory, job.copyDirectory, std::filesystem::copy_options::recursive | std::filesystem::copy_options::overwrite_existing, error);
      }
      if (error) {
         result.isSuccess = false;
         result.output = std::format("The scripts built, but could not be copied to '{}' to be loaded: {}", Filesystem::ToUtf8(job.copyDirectory), error.message());
      } else {
         result.assemblyPath = job.copyDirectory / job.projectFile.stem().concat(".dll");
      }
   }
   result.seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
   return result;
}

}


void
LogScriptBuildResult(const ScriptBuildResult& result) {
   for (const std::string& warning : result.warnings) {
      PKZL_LOG_WARN("{}", warning);
   }
   for (const std::string& error : result.errors) {
      PKZL_LOG_ERROR("{}", error);
   }
   if (result.isSuccess) {
      PKZL_LOG_INFO("Built scripts in {:.1f} s", result.seconds);
      return;
   }
   if (result.errors.empty() && !result.output.empty()) {
      PKZL_LOG_ERROR("{}", result.output);
   }
   PKZL_LOG_ERROR("The scripts failed to build ({} error{})", result.errors.size(), result.errors.size() == 1 ? "" : "s");
}


ScriptBuilder::ScriptBuilder(std::filesystem::path projectDirectory)
: m_ProjectDirectory(std::move(projectDirectory)) {
   // Copies left by an earlier run. Any still in use, by another program running the same
   // project, cannot be deleted, and stay.
   std::error_code error;
   std::filesystem::remove_all(GetCopiesDirectory(), error);
}


ScriptBuilder::~ScriptBuilder() {
   if (m_Build.valid()) {
      m_Build.wait();
   }
}


std::filesystem::path
ScriptBuilder::GetScriptsDirectory() const {
   return m_ProjectDirectory / "Scripts";
}


std::filesystem::path
ScriptBuilder::FindProjectFile() const {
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


bool
ScriptBuilder::HasScripts() const {
   return !FindProjectFile().empty();
}


std::filesystem::path
ScriptBuilder::GetLibraryDirectory() const {
   return m_ProjectDirectory / "Library" / "Scripts";
}


std::filesystem::path
ScriptBuilder::GetOutputAssemblyPath() const {
   return GetLibraryDirectory() / "bin" / BuildConfiguration / FindProjectFile().stem().concat(".dll");
}


void
ScriptBuilder::WriteProps() const {
   const std::filesystem::path directory = GetLibraryDirectory();
   const std::filesystem::path managedDirectory = Filesystem::GetExecutableDirectory() / "Managed";
   std::error_code error;
   std::filesystem::create_directories(directory, error);
   if (error) {
      throw std::runtime_error(std::format("Failed to create '{}': {}", Filesystem::ToUtf8(directory), error.message()));
   }
   const std::filesystem::path path = directory / "Pikzel.props";
   std::ofstream file(path, std::ios::binary);
   file << std::format(PropsFileFormat, Filesystem::ToUtf8(managedDirectory));
   if (!file) {
      throw std::runtime_error(std::format("Failed to write '{}'", Filesystem::ToUtf8(path)));
   }
}


bool
ScriptBuilder::IsBuildNeeded() const {
   return HasScripts() && ComputeFingerprint() != m_BuildFingerprint;
}


bool
ScriptBuilder::PollForChanges() {
   const auto now = std::chrono::steady_clock::now();
   if (now - m_LastPoll < PollInterval) {
      return false;
   }
   m_LastPoll = now;
   if (!HasScripts()) {
      return false;
   }
   std::string fingerprint = ComputeFingerprint();
   if (fingerprint == m_BuildFingerprint) {
      m_PendingFingerprint.clear();
      return false;
   }
   // Still changing: wait for it to settle.
   if (fingerprint != m_PendingFingerprint) {
      m_PendingFingerprint = std::move(fingerprint);
      return false;
   }
   return true;
}


bool
ScriptBuilder::StartBuild() {
   if (IsBuilding()) {
      PKZL_LOG_ERROR("The scripts are already being built");
      return false;
   }
   const std::filesystem::path projectFile = FindProjectFile();
   if (projectFile.empty()) {
      PKZL_LOG_ERROR("The project's Scripts folder must hold exactly one .csproj");
      return false;
   }
   // Taken before the build reads the sources, so that a change saved while it runs is noticed,
   // and built next.
   m_BuildFingerprint = ComputeFingerprint();
   m_PendingFingerprint.clear();
   try {
      WriteProps();
   } catch (const std::exception& e) {
      PKZL_LOG_ERROR("Failed to prepare the scripts' build: {}", e.what());
      return false;
   }

   std::filesystem::path copyDirectory;
   std::error_code error;
   do {
      copyDirectory = GetCopiesDirectory() / std::to_string(++m_CopyCount);
   } while (std::filesystem::exists(copyDirectory, error));

   PKZL_LOG_INFO("Building scripts: {}", Filesystem::ToUtf8(projectFile));
   BuildJob job{
      .projectFile = projectFile,
      .configuration = std::string(BuildConfiguration),
      .outputDirectory = GetLibraryDirectory() / "bin" / BuildConfiguration,
      .copyDirectory = std::move(copyDirectory),
   };
   m_Build = std::async(std::launch::async, [job = std::move(job)] {
      PKZL_PROFILE_SCOPE("Build scripts");
      return RunBuild(job);
   });
   return true;
}


ScriptBuildResult
ScriptBuilder::BuildRelease() const {
   ScriptBuildResult result;
   const std::filesystem::path projectFile = FindProjectFile();
   if (projectFile.empty()) {
      result.output = "The project's Scripts folder must hold exactly one .csproj";
      return result;
   }
   try {
      WriteProps();
   } catch (const std::exception& e) {
      result.output = std::format("Failed to prepare the scripts' build: {}", e.what());
      return result;
   }
   PKZL_LOG_INFO("Building scripts for release: {}", Filesystem::ToUtf8(projectFile));
   return RunBuild({
      .projectFile = projectFile,
      .configuration = std::string(ReleaseConfiguration),
      .outputDirectory = GetLibraryDirectory() / "bin" / ReleaseConfiguration,
   });
}


bool
ScriptBuilder::IsBuilding() const {
   return m_Build.valid();
}


std::optional<ScriptBuildResult>
ScriptBuilder::TakeResult() {
   if (!m_Build.valid() || m_Build.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return std::nullopt;
   }
   return m_Build.get();
}


ScriptBuildResult
ScriptBuilder::WaitForResult() {
   PKZL_CORE_ASSERT(m_Build.valid(), "no build is running");
   return m_Build.get();
}


void
ScriptBuilder::RemoveUnusedCopies(const std::filesystem::path& assemblyInUse) const {
   const std::filesystem::path inUse = assemblyInUse.parent_path();
   std::error_code error;
   for (const auto& entry : std::filesystem::directory_iterator(GetCopiesDirectory(), error)) {
      if (entry.path() != inUse) {
         std::error_code removeError;
         std::filesystem::remove_all(entry.path(), removeError);
      }
   }
}


std::filesystem::path
ScriptBuilder::GetCopiesDirectory() const {
   return GetLibraryDirectory() / "Loaded";
}


std::string
ScriptBuilder::ComputeFingerprint() const {
   PKZL_PROFILE_FUNCTION();
   std::vector<std::string> entries;
   std::error_code error;
   const std::filesystem::path scripts = GetScriptsDirectory();
   for (auto it = std::filesystem::recursive_directory_iterator(scripts, std::filesystem::directory_options::skip_permission_denied, error); !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
      if (!it->is_regular_file(error) || !IsSourceFile(it->path())) {
         continue;
      }
      const std::filesystem::path relative = it->path().lexically_relative(scripts);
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
