// PikzelAssetCompiler: compiles a project's source assets.
//
//    PikzelAssetCompiler <project directory> [--force] [--contacts <model> [<clip>...]] [--contact-speed <m/s>] [--trace <joint>]
//
// Finds the source files in the project's Assets folder, creates .meta files for new ones, and compiles every source
// that changed since it was last compiled into the project's Library folder, as the editor does when it opens a
// project (see PikzelAssetPipeline/AssetDatabase.h). --force compiles every source, changed or not.
//
// Sources are imported in parallel, on a worker for each hardware thread but one (the main thread helps), and their
// results logged in the order of their paths, so the output is the same however the work was shared out.
//
// --contacts measures where the clips of a model (its source path, relative to the Assets folder) plant their hands and
// feet (see Animation/ClipContacts.h), once the project is compiled, and prints a table for each clip, or for each clip
// named after it. --contact-speed sets the speed below which a joint counts as planted, and --trace prints a joint's
// path through each clip, frame by frame, for when a contact is not found where one is expected. The editor's clip
// viewer shows the same, for one clip at a time; this is for measuring many at once, and from scripts.
//
// It exits with 1 if any source has failed to compile, including one that failed before and has not changed since, or was
// skipped because its .meta file could not be written, so a build script can stop on a broken asset.
//
// Scenes are compiled by reading them with the engine's components, to list the assets they use (see
// SceneDependencyReader in PikzelAssetPipeline/AssetDatabase.h), so the compiler registers the same components the editor and
// PikzelRun do.

#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/Animation/ClipContacts.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Gameplay/GameplaySystems.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scripting/ScriptSystem.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelAssetPipeline/SceneDependencies.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr std::string_view s_Usage = "Usage: PikzelAssetCompiler <project directory> [--force] [--contacts <model> [<clip>...]] [--contact-speed <m/s>] [--trace <joint>]";

struct Arguments {
   std::filesystem::path projectPath;
   bool isForced = false;
   // The model whose clips' contacts to print, relative to the Assets folder, if any, and the clips to print them for
   // (all of them, if none are named).
   std::filesystem::path contactsModel;
   std::vector<std::string> contactsClips;
   pk::ContactSettings contactSettings;
   // A joint to print the path of through each clip, frame by frame, if any.
   std::string tracedJoint;
};


Arguments
ParseArguments(const std::span<char*> arguments) {
   Arguments result;
   for (std::size_t i = 1; i < arguments.size(); ++i) {
      const std::string_view argument = arguments[i];
      if (argument == "--force") {
         result.isForced = true;
      } else if (argument == "--contact-speed") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--contact-speed needs a speed. {}", s_Usage));
         }
         result.contactSettings.maxSpeed = std::stof(arguments[++i]);
      } else if (argument == "--trace") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--trace needs a joint. {}", s_Usage));
         }
         result.tracedJoint = arguments[++i];
      } else if (argument == "--contacts") {
         if (i + 1 >= arguments.size()) {
            throw std::runtime_error(std::format("--contacts needs a model. {}", s_Usage));
         }
         result.contactsModel = std::filesystem::path(arguments[++i]);
         while (i + 1 < arguments.size() && !std::string_view(arguments[i + 1]).starts_with("--")) {
            result.contactsClips.emplace_back(arguments[++i]);
         }
      } else if (argument.starts_with("--")) {
         throw std::runtime_error(std::format("Unknown option '{}'. {}", argument, s_Usage));
      } else if (result.projectPath.empty()) {
         // argv is in the system's narrow encoding, which path converts from.
         result.projectPath = std::filesystem::path(argument);
      } else {
         throw std::runtime_error(std::format("Unexpected argument '{}'. {}", argument, s_Usage));
      }
   }
   if (result.projectPath.empty()) {
      throw std::runtime_error(std::format("No project given. {}", s_Usage));
   }
   return result;
}


std::string
FormatVector(const rtm::float3f& v) {
   return std::format("{:.2f}, {:.2f}, {:.2f}", v.x, v.y, v.z);
}


// Prints the contacts of the model's clips (see --contacts), as a Markdown table for each clip.
void
PrintContacts(const pk::AssetDatabase& database, const Arguments& arguments) {
   const pk::AssetSource* source = database.FindSource(arguments.contactsModel);
   if (source == nullptr) {
      throw std::runtime_error(std::format("No source '{}' in the project's Assets folder", pk::Filesystem::ToUtf8(arguments.contactsModel.generic_u8string())));
   }
   if (source->state != pk::AssetSourceState::Compiled) {
      throw std::runtime_error(std::format("'{}' is not compiled", pk::Filesystem::ToUtf8(source->path.generic_u8string())));
   }

   // No workers: each load is read straight away, on this thread.
   pk::JobPool loadJobs({.name = "Load worker"});
   pk::AssetManager assets({.directory = database.GetCompiledDirectory()}, loadJobs);
   std::size_t printedCount = 0;
   bool isFirst = true;
   for (const pk::AssetInfo& info : source->assets) {
      if (info.type != pk::AssetType::Clip || (!arguments.contactsClips.empty() && !std::ranges::contains(arguments.contactsClips, info.name))) {
         continue;
      }
      const pk::AssetHandle<pk::ClipAsset> clipHandle = assets.Load<pk::ClipAsset>(info.id);
      const pk::ClipAsset& clip = clipHandle.Wait();
      const pk::AssetHandle<pk::SkeletonAsset> skeletonHandle = assets.Load<pk::SkeletonAsset>(clip.skeleton);
      const pk::Skeleton& skeleton = skeletonHandle.Wait().skeleton;
      const std::vector<uint16_t> joints = pk::FindLikelyContactJoints(skeleton);
      if (isFirst) {
         std::string names;
         for (const uint16_t joint : joints) {
            names += std::format("{}{}", names.empty() ? "" : ", ", skeleton.GetJointNames()[joint]);
         }
         std::cout << std::format("Planted: below {} m/s across the ground and {} m/s up or down, for {} s or more. Joints: {}.\n", arguments.contactSettings.maxSpeed, arguments.contactSettings.maxVerticalSpeed, arguments.contactSettings.minDuration, names);
         isFirst = false;
      }
      const std::vector<pk::ClipContact> contacts = pk::FindClipContacts(clip.clip, skeleton, joints, arguments.contactSettings);

      const uint32_t frameCount = clip.clip.GetFrameCount();
      std::cout << std::format("\n## {} ({:.2f} s, {} frames{})\n\n", clip.name, clip.clip.GetDuration(), frameCount, clip.clip.HasRootMotion() ? "" : ", no root motion");
      if (contacts.empty()) {
         std::cout << "No contacts.\n";
      } else {
         std::cout << "| Joint | Frames | Seconds | From root (x, y, z) | In clip (x, y, z) | Slide |\n|---|---|---|---|---|---|\n";
         for (const pk::ClipContact& contact : contacts) {
            std::cout << std::format("| {} | {}-{} | {:.2f}-{:.2f} | {} | {} | {:.2f} |\n", skeleton.GetJointNames()[contact.joint], contact.startFrame, contact.endFrame, contact.startTime, contact.endTime, FormatVector(contact.rootOffset), FormatVector(contact.position), contact.slide);
         }
      }
      if (!arguments.tracedJoint.empty()) {
         const std::optional<uint16_t> traced = skeleton.FindJoint(arguments.tracedJoint);
         if (!traced) {
            throw std::runtime_error(std::format("The skeleton has no joint '{}'", arguments.tracedJoint));
         }
         std::cout << std::format("\n{} at each frame:\n\n| Frame | From root (x, y, z) | In clip (x, y, z) | Speed | Vertical |\n|---|---|---|---|---|\n", arguments.tracedJoint);
         const std::vector<pk::JointPathFrame> path = pk::MeasureJointPath(clip.clip, skeleton, *traced);
         for (std::size_t frame = 0; frame < path.size(); ++frame) {
            std::cout << std::format("| {} | {} | {} | {:.2f} | {:.2f} |\n", frame, FormatVector(path[frame].rootOffset), FormatVector(path[frame].position), path[frame].speed, path[frame].verticalSpeed);
         }
      }
      ++printedCount;
   }
   if (printedCount == 0) {
      throw std::runtime_error(std::format("'{}' has no clips of those names", pk::Filesystem::ToUtf8(source->path.generic_u8string())));
   }
}


// Compiles the project, and returns whether every source is compiled.
bool
CompileProject(const Arguments& arguments) {
   // Before the database, which reads scenes with them, and must not outlive them.
   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);
   pk::RegisterGameplayComponents(components);
   pk::RegisterAiComponents(components);
   pk::RegisterScriptComponents(components);

   pk::AssetDatabase database(arguments.projectPath, pk::MakeSceneDependencyReader(components));
   database.Refresh();
   for (const std::filesystem::path& path : database.GetOrphanedMetaFiles()) {
      PKZL_LOG_WARN("'{}' has no source file beside it", pk::Filesystem::ToUtf8(path));
   }

   // Compiling is all this program does, so its pool uses the whole machine.
   pk::JobPool jobs({.name = "Compile worker", .threadCount = pk::JobPool::GetFrameThreadCount()});
   const pk::CompileResult result = arguments.isForced ? database.CompileAll(jobs) : database.CompileStale(jobs);

   std::size_t failedCount = 0;
   for (const pk::AssetSource& source : database.GetSources()) {
      if (source.state == pk::AssetSourceState::Failed) {
         ++failedCount;
         PKZL_LOG_ERROR("'{}' failed to compile: {}", pk::Filesystem::ToUtf8(source.path.generic_u8string()), source.error);
      }
   }
   PKZL_LOG_INFO("{} sources: compiled {}, {} up to date, {} failed", database.GetSources().size(), result.compiledCount, database.GetSources().size() - result.compiledCount - failedCount, failedCount);
   if (!arguments.contactsModel.empty()) {
      PrintContacts(database, arguments);
   }
   // Refresh has logged those it skipped.
   return failedCount == 0 && database.GetSourcesWithoutId().empty();
}

}


int
main(const int argc, char* argv[]) {
   pk::Log::Init();

   int exitCode = 0;
   try {
      if (!CompileProject(ParseArguments(std::span(argv, static_cast<std::size_t>(argc))))) {
         exitCode = 1;
      }
   } catch (const std::exception& e) {
      PKZL_LOG_FATAL("{}", e.what());
      exitCode = 1;
   }

   pk::Log::Shutdown();
   return exitCode;
}
