#include "PikzelEd/AssetCompileQueue.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"

#include <exception>
#include <format>
#include <utility>

namespace Pikzel {

AssetCompileQueue::AssetCompileQueue(AssetDatabase& database, JobPool& jobs)
: m_Database(database)
, m_Jobs(jobs) {}


void
AssetCompileQueue::RequestRefresh() {
   m_IsRefreshQueued = true;
}


void
AssetCompileQueue::RequestOutsideRefresh() {
   m_IsRefreshQueued = true;
   m_IsOutsideChangeQueued = true;
}


void
AssetCompileQueue::RequestCompile(const std::span<const AssetId> sourceIds) {
   m_QueuedSources.insert(m_QueuedSources.end(), sourceIds.begin(), sourceIds.end());
}


FinishedAssetCompile
AssetCompileQueue::Finish() {
   FinishedAssetCompile finished;
   if (!m_Database.IsCompiling()) {
      return finished;
   }
   try {
      finished.result = m_Database.FinishCompile();
      if (!finished.result) {
         return finished;
      }
      m_CompileProblem.clear();
   } catch (const std::exception& e) {
      // Nothing was committed, so the sources stay stale, to be compiled again with whatever
      // is compiled next.
      finished.problem = MakeProblem(m_CompileProblem, std::format("The project's assets could not be compiled. {}", e.what()), m_IsCompilingOutsideChanges);
   }
   finished.isOutsideChange = std::exchange(m_IsCompilingOutsideChanges, false);
   return finished;
}


std::vector<AssetProblem>
AssetCompileQueue::StartNext() {
   std::vector<AssetProblem> problems;
   if (m_Database.IsCompiling() || (!m_IsRefreshQueued && m_QueuedSources.empty())) {
      return problems;
   }

   // Everything asked for since the last compile started goes into one: the sources asked for
   // by id, and every stale one, which after a refresh includes those changed on disk.
   const bool isOutsideChange = std::exchange(m_IsOutsideChangeQueued, false);
   if (std::exchange(m_IsRefreshQueued, false)) {
      try {
         if (std::optional<AssetProblem> problem = Refresh(isOutsideChange)) {
            problems.push_back(std::move(*problem));
         }
      } catch (const std::exception& e) {
         // The sources found by the last refresh still stand, and those asked for are compiled
         // below as ever. Not queued again: it is tried when something next asks for it, such as
         // the window regaining the focus, rather than every frame.
         problems.push_back(MakeProblem(m_RefreshProblem, std::format("The project's Assets folder could not be checked for changes. {}", e.what()), isOutsideChange));
      }
   }
   std::vector<AssetId> sourceIds = std::exchange(m_QueuedSources, {});
   for (const AssetSource& source : m_Database.GetSources()) {
      if (source.state == AssetSourceState::Stale) {
         sourceIds.push_back(source.id);
      }
   }
   if (!sourceIds.empty()) {
      try {
         m_Database.StartCompile(sourceIds, m_Jobs);
         m_IsCompilingOutsideChanges = isOutsideChange;
      } catch (const std::exception& e) {
         problems.push_back(MakeProblem(m_CompileProblem, std::format("The project's assets could not be compiled. {}", e.what()), isOutsideChange));
      }
   }
   return problems;
}


std::optional<AssetProblem>
AssetCompileQueue::RefreshNow() {
   return Refresh(false);
}


bool
AssetCompileQueue::IsRefreshQueued() const {
   return m_IsRefreshQueued;
}


bool
AssetCompileQueue::IsIdle() const {
   return !m_Database.IsCompiling() && !m_IsRefreshQueued && m_QueuedSources.empty();
}


std::optional<AssetProblem>
AssetCompileQueue::Refresh(const bool isOutsideChange) {
   m_Database.Refresh();
   const std::vector<SourceWithoutId>& sources = m_Database.GetSourcesWithoutId();
   if (sources.empty()) {
      m_RefreshProblem.clear();
      return std::nullopt;
   }
   const std::string first = Filesystem::ToUtf8(sources.front().path.generic_u8string());
   std::string message = sources.size() == 1
                            ? std::format("'{}' is left out of the project, as its .meta file could not be written. {}", first, sources.front().error)
                            : std::format("{} files are left out of the project, as their .meta files could not be written. The first is '{}'. {}", sources.size(), first, sources.front().error);
   return MakeProblem(m_RefreshProblem, std::move(message), isOutsideChange);
}


AssetProblem
AssetCompileQueue::MakeProblem(std::string& lastProblem, std::string message, const bool isOutsideChange) {
   const bool isWorthShowing = !isOutsideChange || message != lastProblem;
   lastProblem = message;
   return {.message = std::move(message), .isWorthShowing = isWorthShowing};
}

}
