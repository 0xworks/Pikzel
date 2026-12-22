#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <future>
#include <optional>
#include <string>
#include <vector>

namespace Pikzel {

// What building a game's scripts produced (see ScriptBuilder).
struct ScriptBuildResult {
   bool isSuccess = false;
   // MSBuild's error and warning lines, as it prints them, without the project it appends:
   //    X:\Game\Scripts\Spinner.cs(12,7): error CS1002: ; expected
   // The editor's console turns the path and position into a link.
   std::vector<std::string> errors;
   std::vector<std::string> warnings;
   // Everything dotnet printed, kept when the build failed without an error line to show, or
   // dotnet could not be run at all.
   std::string output;
   // The copy of the built assembly to load (see "Loading a copy" in ScriptBuilder), or for a
   // release build the assembly where the build put it. Empty if the build failed.
   std::filesystem::path assemblyPath;
   float seconds = 0.0f;
};

// Logs a build's errors and warnings, one message each, and a summary.
void LogScriptBuildResult(const ScriptBuildResult& result);

// Builds a game project's C# scripts with `dotnet build`, on a background thread, and notices
// when their sources change (see "Building" and "Hot reload" in docs/Scripting.md).
//
// The scripts are the project's Scripts folder: one .csproj and the .cs files beside it. The
// project file puts what a build writes in the project's Library (Library/Scripts/bin/Debug and
// obj/Debug), whether this builds it or an IDE does, so both share one build. The engine's
// Pikzel.Managed.dll, which the scripts reference, is named by Library/Scripts/Pikzel.props,
// written before every build.
//
// Building in the background
// --------------------------
// A build takes a second or more, most of it dotnet starting up and MSBuild checking what is up
// to date, so StartBuild runs it on a thread of its own and returns at once. The program polls
// TakeResult each frame, and acts on the result on its own thread, between frames: the build
// itself touches nothing but files. Only one build runs at a time. The thread is a std::async
// task: a build is one piece of work with one result, which is what a future is for, and its
// destructor waits for the build, so a builder cannot be destroyed under a running build.
//
// Noticing changes
// ----------------
// PollForChanges, called each frame, looks at the sources at most four times a second: the name,
// size and time of every source file, and of the engine's assembly, which a fresh engine build
// changes. A directory of scripts takes well under a millisecond to list, so polling is simpler
// than the operating systems' change notifications (ReadDirectoryChangesW, inotify, FSEvents),
// which differ on each platform, and works the same whichever program saved the file. A change is
// reported once the sources have stayed the same for a whole poll, so that an IDE saving several
// files at once starts one build, not several.
//
// Loading a copy
// --------------
// A successful build's output is copied to a folder of its own, Library/Scripts/Loaded/<n>, and
// that copy is what is loaded. The game's own assembly is loaded from memory, so its file is not
// locked anyway, but the assemblies it depends on (NuGet packages, other projects) are loaded
// from their files, which Windows then locks: a build that had to replace one would fail while
// the game ran. Worse, dependencies are found lazily, the first time code needs one, through the
// deps.json beside the assembly, so a running game could load a dependency from a newer build
// than its own. The copy is the build the game runs, and nothing writes to it. The alternative,
// building straight into a new folder each time, would do the same for the editor, but its builds
// would no longer be the IDE's, and tools that read the usual output (PikzelRun) would not see
// them. Old copies are deleted once nothing uses them (RemoveUnusedCopies).
class ScriptBuilder {
public:
   explicit ScriptBuilder(std::filesystem::path projectDirectory);
   ~ScriptBuilder();

   ScriptBuilder(const ScriptBuilder&) = delete;
   ScriptBuilder& operator=(const ScriptBuilder&) = delete;

   // The Scripts folder, which may not exist.
   std::filesystem::path GetScriptsDirectory() const;
   // The project's .csproj, or an empty path if there is not exactly one.
   std::filesystem::path FindProjectFile() const;
   // Whether the project has scripts: a Scripts folder holding one .csproj.
   bool HasScripts() const;
   // Library/Scripts, where builds, the props file and the loaded copies go.
   std::filesystem::path GetLibraryDirectory() const;
   // Where a build puts the game assembly, as an IDE's build does too: what a program that does
   // not build the scripts itself loads.
   std::filesystem::path GetOutputAssemblyPath() const;

   // Writes Library/Scripts/Pikzel.props, which tells the scripts' project where the engine's
   // Pikzel.Managed.dll is. Throws std::runtime_error if it cannot be written.
   void WriteProps() const;

   // Whether the sources differ from those the last build started with (or there has been none).
   bool IsBuildNeeded() const;
   // Looks at the sources, if it has not for a quarter of a second, and returns true once they
   // have changed since the last build started and then stayed the same for a poll (see "Noticing
   // changes" above). Cheap enough to call every frame. False for a project without scripts.
   bool PollForChanges();

   // Starts building the scripts on a background thread. Returns false, with the reason logged,
   // if there is no project, a build is already running, or the build cannot be prepared.
   bool StartBuild();
   bool IsBuilding() const;
   // The result of the build StartBuild started, once it has finished, and nothing before that
   // (or when no build was started). Each result is returned once.
   std::optional<ScriptBuildResult> TakeResult();
   // Waits for the running build to finish, and returns its result. There must be one.
   ScriptBuildResult WaitForResult();

   // Builds the scripts in the Release configuration, into Library/Scripts/bin/Release, on the
   // calling thread, for a game to ship with (see PikzelAssetPipeline/GamePackage.h). The build is not copied to
   // be loaded, and does not count as the last build for IsBuildNeeded: the program plays Debug
   // builds. It reads and changes nothing of the builder's, so it may run on another thread, as
   // the editor runs it. Not while another build of the project runs, by this or any builder: the
   // two would share the project's restore files (obj/project.assets.json).
   ScriptBuildResult BuildRelease() const;

   // Deletes the loaded copies of earlier builds (see "Loading a copy" above), except the one
   // holding assemblyInUse. A copy whose files are still in use, by an assembly that has not
   // unloaded, cannot be deleted yet, and is left for a later call.
   void RemoveUnusedCopies(const std::filesystem::path& assemblyInUse) const;

private:
   std::filesystem::path GetCopiesDirectory() const;
   // Every source file's name, size and time of last change, and the engine assembly's, as text:
   // when it differs from the last build's, something changed.
   std::string ComputeFingerprint() const;

   std::filesystem::path m_ProjectDirectory;
   // The sources as the last build started found them.
   std::string m_BuildFingerprint;
   // Sources seen changed by the last poll, not yet reported, while they settle.
   std::string m_PendingFingerprint;
   std::chrono::steady_clock::time_point m_LastPoll;
   uint32_t m_CopyCount = 0;
   std::future<ScriptBuildResult> m_Build;
};

}
