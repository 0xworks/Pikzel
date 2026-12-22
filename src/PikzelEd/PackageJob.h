#pragma once

#include "Pikzel/Scripting/ScriptBuilder.h"
#include "PikzelAssetPipeline/GamePackage.h"

#include <atomic>
#include <filesystem>
#include <future>
#include <optional>
#include <string>

namespace Pikzel {

// What packaging a game did (see PackageJob).
struct PackageOutcome {
   bool isSuccess = false;
   // The Release build of the scripts, if the game has scripts and the build was started.
   std::optional<ScriptBuildResult> scriptBuild;
   GamePackageResult package;
   // Why packaging failed, when it did. The script build's errors are in scriptBuild.
   std::string error;
};

// Which step of packaging is running, for the editor to show.
enum class PackageStage {
   BuildingScripts,
   WritingPackage,
};

// The editor's File > Package Game, once its assets are compiled: builds the scripts in Release
// and writes the package (see PikzelAssetPipeline/GamePackage.h), on a background thread, so that the editor
// stays responsive for the few seconds the build and the copying take.
//
// Like a script build (see ScriptBuilder), it is one piece of work with one result, so it runs as
// a std::async task, and the editor polls TakeResult between frames. Nothing it does touches the
// editor's state: it reads only its own copy of what goes into the package, and the files.
//
// The scripts' builder is the editor's, used only for BuildRelease, which reads nothing of the
// builder's. The editor starts none of its own builds while a package is being made, because the
// two builds would share the project's restore files.
class PackageJob {
public:
   PackageJob() = default;
   // Waits for packaging under way: it writes files that the editor may be about to remove, and
   // uses the builder, which must outlive it.
   ~PackageJob();

   PackageJob(const PackageJob&) = delete;
   PackageJob& operator=(const PackageJob&) = delete;

   // Starts packaging contents into outputDirectory. The scripts are built first if the project
   // has any, and contents.scriptAssembly is then their Release build. There must be no
   // packaging running already.
   void Start(GamePackageContents contents, const ScriptBuilder& scripts, std::filesystem::path outputDirectory);
   bool IsRunning() const;
   // The step under way, while packaging is running. Written by the background thread, so it is
   // only a hint for the progress shown: the outcome comes from TakeResult.
   PackageStage GetStage() const;
   // The outcome once packaging has finished, and nothing before that. Each is returned once.
   std::optional<PackageOutcome> TakeResult();
   // Waits for the packaging under way, and returns its outcome. There must be one.
   PackageOutcome Wait();

private:
   std::future<PackageOutcome> m_Job;
   std::atomic<PackageStage> m_Stage = PackageStage::BuildingScripts;
};

}
