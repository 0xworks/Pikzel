#pragma once

#include "PikzelEd/PackageJob.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>

namespace Pikzel {

class AssetCompileQueue;
class AssetDatabase;
class FileDialogs;
class ScriptProject;
class Toasts;
struct ProjectSettings;

// File > Package Game: writes the project as a game that runs without the editor, as
// PikzelPackager does (see PikzelAssetPipeline/GamePackage.h and "Packaging" in docs/Player.md).
//
// It asks for a folder, and writes the package into a folder named after the game inside it, or into
// the folder itself if that holds an earlier package, so that packaging again replaces it. The
// package is made from what the editor compiles and builds anyway, once that has caught up: the
// request waits (Update) until the assets have been refreshed and compiled and no script build
// is running. The Release build of the scripts and the copying then run in the background
// (PackageJob). A card over the bottom of the editor shows each step as it happens, and a toast
// says where the package is once it is done. The folder is not opened: that would take the user
// out of the editor, which they can carry on using all the while.
//
// The editor starts no script builds while the job runs, and play waits for it, as the two builds
// would share files.
class GamePackaging {
public:
   // Everything must outlive this: the job uses the scripts' builder until it ends, which this
   // object's destructor waits for.
   GamePackaging(const AssetDatabase& database, const ProjectSettings& settings, AssetCompileQueue& compiles, ScriptProject& scripts, FileDialogs& dialogs, Toasts& toasts);

   // Asks where to write the package, and queues the request. isSceneModified is whether to warn
   // that the open scene's changes will not be in it.
   void Ask(bool isSceneModified);
   // Called once a frame, between frames: starts the package asked for once the assets and scripts
   // have caught up, and reports the outcome of one that has finished.
   void Update();
   // Gives up on a package asked for but not started, if there is one, reporting why.
   void CancelRequest(std::string reason);
   // Waits for the job, if one is running, and reports its outcome.
   void WaitForJob();

   // Whether a package is under way: asked for, or being made.
   bool IsPackaging() const;
   // Whether the job is running, which no script build may do at the same time.
   bool IsJobRunning() const;

   // The card showing packaging's progress, drawn over the editor while it is under way.
   void DrawProgress();

private:
   void Finish(const PackageOutcome& outcome);

   const AssetDatabase& m_AssetDatabase;
   const ProjectSettings& m_ProjectSettings;
   AssetCompileQueue& m_AssetCompiles;
   ScriptProject& m_ScriptProject;
   FileDialogs& m_FileDialogs;
   Toasts& m_Toasts;

   // A package asked for, by the directory to write it to, waiting for the assets and scripts to
   // catch up.
   std::optional<std::filesystem::path> m_Request;
   // The directory the last package was asked for in, where the next one's dialog starts.
   std::filesystem::path m_LastParent;
   // Where the package under way is being written, and when it was asked for, for its progress.
   std::filesystem::path m_Directory;
   std::chrono::steady_clock::time_point m_StartTime;
   PackageJob m_Job;
};

}
