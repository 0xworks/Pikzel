#include "Shared/ProjectBuild.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scripting/ScriptBuilder.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <filesystem>
#include <system_error>

namespace Pikzel {

bool
BuildProject(AssetDatabase& database, ScriptBuilder& builder) {
   {
      // Nothing else runs meanwhile, so the pool uses the whole machine.
      JobPool jobs({.name = "Compile worker", .threadCount = JobPool::GetFrameThreadCount()});
      const CompileResult result = database.CompileStale(jobs);
      PKZL_LOG_INFO("Compiled {} of {} sources", result.compiledCount, database.GetSources().size());
   }
   bool isSuccess = database.GetSourcesWithoutId().empty();
   for (const AssetSource& source : database.GetSources()) {
      if (source.state == AssetSourceState::Failed) {
         PKZL_LOG_ERROR("'{}' failed to compile: {}", Filesystem::ToUtf8(source.path.generic_u8string()), source.error);
         isSuccess = false;
      }
   }
   if (builder.HasScripts()) {
      if (builder.StartBuild()) {
         const ScriptBuildResult result = builder.WaitForResult();
         LogScriptBuildResult(result);
         isSuccess = isSuccess && result.isSuccess;
         if (result.isSuccess) {
            // The tools load the build itself, not the copy made for hot reloading.
            std::error_code error;
            std::filesystem::remove_all(result.assemblyPath.parent_path(), error);
         }
      } else {
         isSuccess = false;
      }
   }
   return isSuccess;
}

}
