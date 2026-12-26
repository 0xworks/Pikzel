#pragma once

#include "Pikzel/Asset/AssetId.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Pikzel {

class JobPool;

// Why the project's assets are not up to date, for telling the user: its sources could not be looked
// at or compiled, or some were left out.
struct AssetProblem {
   std::string message;
   // Whether to tell the user. False if it is what they were last told, and only the window regaining
   // the focus asked. That asks every time, so while a problem lasts, it would be reported again and
   // again. Anything the user did is told each time that it had no effect.
   bool isWorthShowing = true;
};

// What AssetCompileQueue::Finish found: a result or a problem, or neither while the compile runs.
struct FinishedAssetCompile {
   std::optional<CompileResult> result;
   std::optional<AssetProblem> problem;
   // Whether the window regaining the focus asked for the compile, and so whether the changes were
   // made outside the editor.
   bool isOutsideChange = false;
};

// The compiles the editor has been asked for, run one after another in the background (see
// "Compiling in the background" in PikzelAssetPipeline/AssetDatabase.h).
//
// The database runs one compile at a time, and can neither look for changed sources nor start
// another meanwhile. So those asked for while one runs (the window regaining focus, a saved graph or
// material, a reimport) are queued, and merged into one that starts once the running one is committed.
//
// Between frames, the editor calls Finish, reloads what the compile changed, and then calls StartNext.
// They are apart so that the reloading comes between them: it reads the sources and compiled files
// of the compile just committed, and may itself ask for more to be compiled.
//
// Looking for changed sources, or starting a compile, can fail as a whole, such as when the Assets
// folder cannot be read. The database then goes on with the sources and compiled assets it had, and
// what failed is tried again the next time something asks, rather than every frame.
class AssetCompileQueue {
public:
   // database and jobs, which the imports run on, must outlive the queue.
   AssetCompileQueue(AssetDatabase& database, JobPool& jobs);

   // Asks for the project to be looked at again for changed sources, and for them to be compiled.
   void RequestRefresh();
   // The same, as the window has regained the focus, so the changes will be from outside the editor.
   void RequestOutsideRefresh();
   // Asks for the sources with the given ids to be compiled, changed or not.
   void RequestCompile(std::span<const AssetId> sourceIds);

   // Commits the running compile if its imports are done.
   FinishedAssetCompile Finish();
   // Starts one compile of everything asked for since the last one started, unless one is running.
   // Returns what went wrong, if anything did.
   std::vector<AssetProblem> StartNext();

   // Looks for changed sources at once, for when the project opens. Returns the problem if some were
   // left out. Throws std::runtime_error if the Assets folder cannot be read. Not while compiling.
   std::optional<AssetProblem> RefreshNow();

   // Whether a refresh has been asked for and not yet made.
   bool IsRefreshQueued() const;
   // Whether nothing is running or asked for, so the compiled assets are as up to date as they get.
   bool IsIdle() const;

private:
   // Refreshes the database, and says which sources that left out, if any.
   std::optional<AssetProblem> Refresh(bool isOutsideChange);
   // Notes the problem in lastProblem, and whether it differs from what was there.
   static AssetProblem MakeProblem(std::string& lastProblem, std::string message, bool isOutsideChange);

   AssetDatabase& m_Database;
   JobPool& m_Jobs;
   // What has been asked for since the last compile started: whether to look for changed sources
   // first, and sources to compile whether or not they changed.
   bool m_IsRefreshQueued = false;
   std::vector<AssetId> m_QueuedSources;
   // Whether the window regaining the focus asked for the next compile, and for the running one.
   bool m_IsOutsideChangeQueued = false;
   bool m_IsCompilingOutsideChanges = false;
   // Why the last refresh, and the last compile, failed, or what the refresh left out. Empty once
   // one succeeds.
   std::string m_RefreshProblem;
   std::string m_CompileProblem;
};

}
