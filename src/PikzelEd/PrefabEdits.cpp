#include "PikzelEd/PrefabEdits.h"
#include "Pikzel/Core/Filesystem.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Scene/Components/Prefab.h"
#include "Pikzel/Scene/EntitySnapshot.h"
#include "Pikzel/Scene/Prefab.h"
#include "Pikzel/Scene/PrefabLibrary.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/SceneSerializer.h"
#include "PikzelAssetPipeline/AssetDatabase.h"
#include "PikzelEd/EditorContext.h"
#include "PikzelEd/EntityEdits.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <format>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace Pikzel {

void
UpdateLoadedPrefabInstances(EditorContext& context, Scene& loaded) {
   const auto findPrefab = [&](const AssetId id) {
      return context.prefabs.Find(id);
   };
   if (UpdatePrefabInstances(loaded, context.components, findPrefab) > 0) {
      loaded.UpdateWorldTransforms();
   }
}


// Each instance's overrides are found against the version of the prefab it last followed, which
// the library still holds, before the new version is loaded: once loaded, there would be nothing
// left to tell what the instance changed from what the prefab did.
PrefabUpdateCounts
UpdateChangedPrefabInstances(EditorContext& context, const std::span<const AssetId> prefabs) {
   Scene& scene = context.scene;
   std::vector<Entity> roots;
   for (const AssetId prefab : prefabs) {
      std::ranges::copy(FindPrefabInstances(scene, prefab), std::back_inserter(roots));
   }
   if (roots.empty()) {
      // Nothing follows them, but a version held is out of date now.
      for (const AssetId prefab : prefabs) {
         context.prefabs.Take(prefab);
      }
      return {};
   }

   std::vector<EntitySnapshot> before;
   for (const Entity root : roots) {
      std::ranges::move(CaptureSubtree(scene, context.components, root), std::back_inserter(before));
   }
   PrefabUpdateCounts counts;
   for (const AssetId prefab : prefabs) {
      const std::vector<Entity> instances = FindPrefabInstances(scene, prefab);
      if (const std::optional<Scene> old = context.prefabs.Take(prefab)) {
         for (const Entity root : instances) {
            try {
               RecordPrefabOverrides(scene, context.components, root, *old);
            } catch (const std::exception& e) {
               PKZL_LOG_WARN("What instance '{}' of a prefab changes could not be recorded: {}", GetEntityLabel(scene, root), e.what());
            }
         }
      }
      const Scene* current = context.prefabs.Find(prefab);
      if (current == nullptr) {
         continue;
      }
      for (const Entity root : instances) {
         try {
            UpdatePrefabInstance(scene, context.components, root, *current);
            ++counts.updatedCount;
         } catch (const std::exception& e) {
            ++counts.failedCount;
            PKZL_LOG_WARN("Instance '{}' of a prefab was not updated: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   scene.UpdateWorldTransforms();
   std::vector<EntitySnapshot> after;
   for (const Entity root : roots) {
      if (scene.IsValid(root)) {
         std::ranges::move(CaptureSubtree(scene, context.components, root), std::back_inserter(after));
      }
   }
   // An undoable step, so that undoing earlier edits does not skip over the update.
   RecordEntitiesEdit(context, "Update Prefab Instances", std::move(before), std::move(after));
   context.selection.RemoveInvalid(scene);
   return counts;
}


std::size_t
RecordAllPrefabOverrides(EditorContext& context) {
   std::size_t failedCount = 0;
   Scene& scene = context.scene;
   for (const Entity root : FindPrefabInstances(scene)) {
      if (const Scene* prefab = context.prefabs.Find(scene.Get<const PrefabInstance>(root).Prefab)) {
         try {
            RecordPrefabOverrides(scene, context.components, root, *prefab);
         } catch (const std::exception& e) {
            ++failedCount;
            PKZL_LOG_ERROR("What instance '{}' of a prefab changes could not be recorded: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   return failedCount;
}


CreatedPrefab
CreatePrefabFromEntity(EditorContext& context, const Entity entity) {
   Scene& scene = context.scene;
   MadePrefab made = MakePrefab(scene, context.components, entity);

   // A name that is a valid file name on every platform, and not yet taken.
   std::string name = GetEntityLabel(scene, entity);
   const auto isInvalid = [](const char c) {
      return std::string_view(R"(<>:"/\|?*)").contains(c) || static_cast<unsigned char>(c) < 32;
   };
   std::ranges::replace_if(name, isInvalid, '_');
   const std::filesystem::path directory = context.assetDatabase.GetAssetsDirectory() / "Prefabs";
   std::filesystem::create_directories(directory);
   std::filesystem::path path = directory / Filesystem::FromUtf8(name + std::string(PrefabFileExtension));
   for (int number = 2; std::filesystem::exists(path); ++number) {
      path = directory / Filesystem::FromUtf8(std::format("{} {}{}", name, number, PrefabFileExtension));
   }
   SaveScene(made.prefab, context.components, path);
   const AssetId prefabId = context.assetDatabase.ReadOrCreateSourceId(path);

   std::vector<EntitySnapshot> before = CaptureSubtree(scene, context.components, entity);
   ConvertToPrefabInstance(scene, entity, made, prefabId);
   RecordEntitiesEdit(context, std::format("Create Prefab {}", name), std::move(before), CaptureSubtree(scene, context.components, entity));
   context.prefabs.Set(prefabId, std::move(made.prefab));
   PKZL_LOG_INFO("Created prefab '{}'", Filesystem::ToUtf8(path));
   return {.id = prefabId, .name = std::move(name), .unpackedInstanceCount = made.unpackedInstanceCount};
}


PrefabApplyResult
ApplyInstanceToPrefab(EditorContext& context, const Entity instanceRoot) {
   Scene& scene = context.scene;
   const AssetId prefabId = scene.Get<const PrefabInstance>(instanceRoot).Prefab;
   const AssetSource* source = context.assetDatabase.FindSource(prefabId);
   const Scene* old = context.prefabs.Find(prefabId);
   if (source == nullptr || old == nullptr) {
      throw std::runtime_error(std::format("Cannot apply '{}': its prefab cannot be found", GetEntityLabel(scene, instanceRoot)));
   }
   const std::filesystem::path path = context.assetDatabase.GetAssetsDirectory() / source->path;
   // Compared as scenes written out again, not as text, so that only what they hold matters: a file
   // written by hand, or by an older version of the engine, may say the same thing differently.
   std::string saved;
   try {
      saved = SerializeScene(LoadScene(path, context.components), context.components, path.parent_path());
   } catch (const std::exception& e) {
      throw std::runtime_error(std::format("Cannot apply '{}': its prefab's file cannot be read, and applying would replace it. {}", GetEntityLabel(scene, instanceRoot), e.what()));
   }
   if (saved != SerializeScene(*old, context.components, {})) {
      return {};
   }
   const std::vector<Entity> instances = FindPrefabInstances(scene, prefabId);

   std::vector<EntitySnapshot> before;
   for (const Entity root : instances) {
      std::ranges::move(CaptureSubtree(scene, context.components, root), std::back_inserter(before));
      if (root != instanceRoot) {
         RecordPrefabOverrides(scene, context.components, root, *old);
      }
   }
   Scene applied = ApplyPrefabInstance(scene, context.components, instanceRoot, *old);
   // Written before anything else changes, so a file that cannot be written leaves the other
   // instances as they were.
   SaveScene(applied, context.components, path);
   std::size_t failedCount = 0;
   for (const Entity root : instances) {
      if (root != instanceRoot) {
         try {
            UpdatePrefabInstance(scene, context.components, root, applied);
         } catch (const std::exception& e) {
            ++failedCount;
            PKZL_LOG_ERROR("Instance '{}' of a prefab was not updated: {}", GetEntityLabel(scene, root), e.what());
         }
      }
   }
   scene.UpdateWorldTransforms();
   std::vector<EntitySnapshot> after;
   for (const Entity root : instances) {
      std::ranges::move(CaptureSubtree(scene, context.components, root), std::back_inserter(after));
   }
   RecordEntitiesEdit(context, std::format("Apply {} to Prefab", GetEntityLabel(scene, instanceRoot)), std::move(before), std::move(after));
   context.prefabs.Set(prefabId, std::move(applied));
   PKZL_LOG_INFO("Applied '{}' to prefab '{}'", GetEntityLabel(scene, instanceRoot), Filesystem::ToUtf8(source->path.generic_u8string()));
   return {.isApplied = true, .failedCount = failedCount};
}

}
