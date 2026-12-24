#include "PikzelEd/PackageJob.h"

#include "Pikzel/Core/Assert.h"
#include "Pikzel/Core/Profiler.h"

#include <chrono>
#include <exception>
#include <utility>

namespace Pikzel {

namespace {

// Runs on the background thread. Logs nothing, as a script build does not, so that the outcome is
// logged in order with everything else, on the editor's thread.
PackageOutcome
Package(GamePackageContents contents, const ScriptBuilder& scripts, const std::filesystem::path& outputDirectory, std::atomic<PackageStage>& stage) {
   PackageOutcome outcome;
   try {
      if (scripts.HasScripts()) {
         stage = PackageStage::BuildingScripts;
         outcome.scriptBuild = scripts.BuildRelease();
         if (!outcome.scriptBuild->isSuccess) {
            outcome.error = "The scripts failed to build, so the game is not packaged";
            return outcome;
         }
         contents.scriptAssembly = outcome.scriptBuild->assemblyPath;
      }
      stage = PackageStage::WritingPackage;
      outcome.package = WriteGamePackage(contents, outputDirectory);
      outcome.isSuccess = true;
   } catch (const std::exception& e) {
      outcome.error = e.what();
   }
   return outcome;
}

}


PackageJob::~PackageJob() {
   if (m_Job.valid()) {
      m_Job.wait();
   }
}


void
PackageJob::Start(GamePackageContents contents, const ScriptBuilder& scripts, std::filesystem::path outputDirectory) {
   PKZL_ASSERT(!IsRunning(), "a game is already being packaged");
   m_Stage = scripts.HasScripts() ? PackageStage::BuildingScripts : PackageStage::WritingPackage;
   m_Job = std::async(std::launch::async, [this, contents = std::move(contents), &scripts, outputDirectory = std::move(outputDirectory)]() mutable {
      PKZL_PROFILE_SCOPE("Package game");
      return Package(std::move(contents), scripts, outputDirectory, m_Stage);
   });
}


bool
PackageJob::IsRunning() const {
   return m_Job.valid();
}


PackageStage
PackageJob::GetStage() const {
   return m_Stage;
}


std::optional<PackageOutcome>
PackageJob::TakeResult() {
   if (!m_Job.valid() || m_Job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      return std::nullopt;
   }
   return m_Job.get();
}


PackageOutcome
PackageJob::Wait() {
   PKZL_ASSERT(m_Job.valid(), "no game is being packaged");
   return m_Job.get();
}

}
