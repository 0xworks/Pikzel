#include "PikzelEd/GamePackaging.h"
#include "Pikzel/Asset/ProjectSettings.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/AssetCompileQueue.h"
#include "PikzelEd/FileDialogs.h"
#include "PikzelEd/ScriptProject.h"
#include "PikzelEd/Toasts.h"
#include "PikzelImGui/LogicalPixels.h"
#include "PikzelImGui/Scoped.h"
#include "PikzelImGui/Theme.h"

// BringWindowToDisplayFront is part of ImGui's internal API.
#include <imgui_internal.h>

#include <cfloat>
#include <exception>
#include <format>
#include <utility>

namespace Pikzel {

GamePackaging::GamePackaging(const AssetDatabase& database, const ProjectSettings& settings, AssetCompileQueue& compiles, ScriptProject& scripts, FileDialogs& dialogs, Toasts& toasts)
: m_AssetDatabase(database)
, m_ProjectSettings(settings)
, m_AssetCompiles(compiles)
, m_ScriptProject(scripts)
, m_FileDialogs(dialogs)
, m_Toasts(toasts) {}


void
GamePackaging::Ask(const bool isSceneModified) {
   if (m_ProjectSettings.startupScene.IsNull()) {
      m_Toasts.Show("Choose a startup scene before packaging the game: open the scene, then File > Startup Scene.", ToastKind::Warning);
      return;
   }
   const std::filesystem::path& projectDirectory = m_AssetDatabase.GetProjectDirectory();
   const std::filesystem::path start = m_LastParent.empty() ? projectDirectory : m_LastParent;
   const std::optional<std::filesystem::path> picked = m_FileDialogs.PickFolder(start);
   if (!picked) {
      return;
   }
   m_Request = ChoosePackageDirectory(*picked, Filesystem::ToUtf8(projectDirectory.filename()));
   // The folder chosen, or if that is itself a package, the one it is in.
   m_LastParent = m_Request->parent_path();
   if (isSceneModified) {
      m_Toasts.Show("The scene has unsaved changes, which the package will not have. It is made from the files as saved.", ToastKind::Warning);
   }
   m_Directory = *m_Request;
   m_StartTime = std::chrono::steady_clock::now();
   // The package is made from what is compiled, so whatever changed on disk is compiled first.
   m_AssetCompiles.RequestRefresh();
   PKZL_LOG_INFO("Packaging the game into '{}'", Filesystem::ToUtf8(*m_Request));
}


void
GamePackaging::Update() {
   if (std::optional<PackageOutcome> outcome = m_Job.TakeResult()) {
      Finish(*outcome);
   }
   // Waits for the compile the request queued, and any running, and for a script build, which
   // would share files with the Release build.
   const bool isCaughtUp = m_AssetCompiles.IsIdle() && !m_ScriptProject.GetBuilder().IsBuilding();
   if (!m_Request || !isCaughtUp) {
      return;
   }
   std::filesystem::path outputDirectory = *std::exchange(m_Request, std::nullopt);
   const std::filesystem::path& projectDirectory = m_AssetDatabase.GetProjectDirectory();
   GamePackageContents contents{
      .name = Filesystem::ToUtf8(projectDirectory.filename()),
      .projectDirectory = projectDirectory,
      .compiledAssetsDirectory = m_AssetDatabase.GetCompiledDirectory(),
   // The one built with the editor, beside it.
#if defined(_WIN32)
      .playerExecutable = Filesystem::GetExecutableDirectory() / "PikzelPlayer.exe",
#else
      .playerExecutable = Filesystem::GetExecutableDirectory() / "PikzelPlayer",
#endif
   };
   try {
      contents.assets = CollectPackageAssets(m_AssetDatabase, m_ProjectSettings.startupScene);
      // Here, on the main thread, where the editor's own .NET is hosted: hostfxr resolves the
      // runtime the player would run on, which is the one the editor runs on too.
      contents.dotnetRuntime = FindDotnetRuntime({.assemblyDirectory = contents.playerExecutable.parent_path() / "Managed"});
   } catch (const std::exception& e) {
      Finish({.error = e.what()});
      return;
   }
   m_Job.Start(std::move(contents), m_ScriptProject.GetBuilder(), std::move(outputDirectory));
}


void
GamePackaging::Finish(const PackageOutcome& outcome) {
   if (outcome.scriptBuild) {
      LogScriptBuildResult(*outcome.scriptBuild);
   }
   if (!outcome.isSuccess) {
      PKZL_LOG_ERROR("{}", outcome.error);
      m_Toasts.Show("The game could not be packaged. See the console.", ToastKind::Error, false);
      return;
   }
   const std::filesystem::path directory = outcome.package.executable.parent_path();
   PKZL_LOG_INFO("Packaged the game: {} files, {:.1f} MB, in '{}'", outcome.package.fileCount, static_cast<double>(outcome.package.byteCount) / (1024.0 * 1024.0), Filesystem::ToUtf8(directory));
   m_Toasts.Show(std::format("Packaged the game into {}. Start it with {}.", Filesystem::ToUtf8(directory), Filesystem::ToUtf8(outcome.package.executable.filename())), ToastKind::Info, false);
}


void
GamePackaging::CancelRequest(std::string reason) {
   if (std::exchange(m_Request, std::nullopt)) {
      Finish({.error = std::move(reason)});
   }
}


void
GamePackaging::WaitForJob() {
   if (m_Job.IsRunning()) {
      Finish(m_Job.Wait());
   }
}


bool
GamePackaging::IsPackaging() const {
   return m_Request.has_value() || m_Job.IsRunning();
}


bool
GamePackaging::IsJobRunning() const {
   return m_Job.IsRunning();
}


// A card in the bottom-right corner of the editor, above the panels, naming the step under way
// with a bar for it. Only compiling the assets can be counted; the Release build is a dotnet
// process that reports nothing until it finishes, and writing the package is mostly one pack, so
// those bars only move to show that something is happening, with the elapsed time beside them.
//
// It takes no input, so the editor can be used, and clicked, through and around it.
void
GamePackaging::DrawProgress() {
   if (!IsPackaging()) {
      return;
   }
   const bool hasScripts = m_ScriptProject.GetBuilder().HasScripts();
   const int stepCount = hasScripts ? 3 : 2;
   int step = 1;
   const char* label = "Compiling the assets";
   // Negative for a bar that moves without measuring anything (ImGui's indeterminate bar).
   float fraction = -static_cast<float>(ImGui::GetTime());
   std::string overlay;
   if (m_Job.IsRunning()) {
      if (m_Job.GetStage() == PackageStage::BuildingScripts) {
         step = 2;
         label = "Building the scripts in Release";
      } else {
         step = stepCount;
         label = "Writing the package";
      }
   } else if (m_AssetDatabase.IsCompiling()) {
      const CompileProgress progress = m_AssetDatabase.GetCompileProgress();
      if (progress.sourceCount > 0) {
         fraction = static_cast<float>(progress.importedCount) / static_cast<float>(progress.sourceCount);
         overlay = std::format("{} of {} sources", progress.importedCount, progress.sourceCount);
      }
   } else if (m_ScriptProject.GetBuilder().IsBuilding()) {
      label = "Waiting for the scripts' build to finish";
   }

   const ImGuiViewport* viewport = ImGui::GetMainViewport();
   const float margin = 16_lp;
   ImGui::SetNextWindowViewport(viewport->ID);
   ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - margin, viewport->WorkPos.y + viewport->WorkSize.y - margin), ImGuiCond_Always, ImVec2(1.0f, 1.0f));
   const float width = 360_lp;
   ImGui::SetNextWindowSize(ImVec2(width, 0.0f));
   const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize;
   const ScopedStyle padding(ImGuiStyleVar_WindowPadding, ImVec2(12_lp, 10_lp));
   if (ImGui::Begin("Packaging Progress", nullptr, flags)) {
      // Drawn after the panels, but a floating panel clicked since would otherwise cover it.
      ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
      ImGui::TextUnformatted(std::format("Packaging {}", Filesystem::ToUtf8(m_AssetDatabase.GetProjectDirectory().filename())).c_str());
      {
         const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
         ImGui::TextUnformatted(std::format("Step {} of {}: {}", step, stepCount, label).c_str());
      }
      {
         const ScopedColor bar(ImGuiCol_PlotHistogram, Theme::Accent);
         ImGui::ProgressBar(fraction, ImVec2(-FLT_MIN, 0.0f), overlay.c_str());
      }
      const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - m_StartTime).count();
      const ScopedColor color(ImGuiCol_Text, Theme::TextMuted);
      ImGui::PushTextWrapPos(0.0f);
      ImGui::TextWrapped("%d:%02d  %s", static_cast<int>(seconds / 60), static_cast<int>(seconds % 60), Filesystem::ToUtf8(m_Directory).c_str());
      ImGui::PopTextWrapPos();
   }
   ImGui::End();
}

}
