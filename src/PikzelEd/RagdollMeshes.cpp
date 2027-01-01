#include "PikzelEd/RagdollMeshes.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/RagdollFitting.h"
#include "Pikzel/Core/Log.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <exception>

namespace Pikzel {

std::vector<SkinnedMesh>
FindSkinnedMeshes(const AssetDatabase& database, const AssetId skeleton) {
   std::vector<SkinnedMesh> meshes;
   const AssetInfo* skeletonInfo = database.FindAsset(skeleton);
   const AssetSource* source = skeletonInfo == nullptr ? nullptr : database.FindSource(skeletonInfo->sourceId);
   if (source == nullptr) {
      return meshes;
   }
   for (const AssetInfo& asset : source->assets) {
      if (asset.type != AssetType::Mesh) {
         continue;
      }
      try {
         const MeshAsset mesh = ReadAssetFile<MeshAsset>(database.GetCompiledDirectory(), asset.id);
         if (mesh.skin && mesh.skin->skeleton == skeleton) {
            meshes.push_back({.id = asset.id, .name = asset.name});
         }
      } catch (const std::exception& e) {
         PKZL_LOG_WARN("Cannot read the mesh '{}': {}", asset.name, e.what());
      }
   }
   return meshes;
}


RagdollDefinition
FitRagdollToMeshes(const AssetDatabase& database, const AssetId skeleton, const std::span<const AssetId> meshes, const std::span<const RagdollBone> existing) {
   const SkeletonAsset skeletonAsset = ReadAssetFile<SkeletonAsset>(database.GetCompiledDirectory(), skeleton);
   std::vector<MeshAsset> meshAssets;
   meshAssets.reserve(meshes.size());
   for (const AssetId mesh : meshes) {
      meshAssets.push_back(ReadAssetFile<MeshAsset>(database.GetCompiledDirectory(), mesh));
   }
   std::vector<const MeshAsset*> meshPointers;
   for (const MeshAsset& mesh : meshAssets) {
      meshPointers.push_back(&mesh);
   }
   return FitRagdoll(skeletonAsset.skeleton, meshPointers, existing);
}

}
