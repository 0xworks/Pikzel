#include "PikzelEd/AssetPreviewScene.h"
#include "PikzelEd/SunLight.h"
#include "Pikzel/Asset/AssetFile.h"
#include "Pikzel/Asset/PrimitiveMeshes.h"
#include "Pikzel/Renderer/Exposure.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/ModelInstantiation.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelAssetPipeline/AssetDatabase.h"

#include <rtm/vector4f.h>

#include <span>
#include <stdexcept>
#include <vector>

namespace Pikzel {

namespace {

// The model a mesh or skeleton was compiled with: its source's main asset, if that is a model.
const AssetInfo*
FindModel(const AssetDatabase& database, const AssetId id) {
   const AssetInfo* asset = database.FindAsset(id);
   const AssetSource* source = asset != nullptr ? database.FindSource(asset->sourceId) : nullptr;
   if (source == nullptr || source->assets.empty() || source->assets.front().type != AssetType::Model) {
      return nullptr;
   }
   return &source->assets.front();
}


}


float
GetPreviewEv100() {
   return ComputeMeteredEv100(SunIlluminance) - 0.5f;
}


void
AddPreviewLighting(Scene& scene, const std::optional<AssetId> panorama, const bool isBackgroundVisible) {
   if (panorama) {
      scene.Add<SkyLight>(scene.CreateEntity("Sky Light"), SkyLight{.Panorama = *panorama});
      return;
   }
   AddSun(scene, rtm::vector_set(0.45f, -0.6f, -0.65f));
   // A studio's fill: cooler and much weaker than the key, low, from the other side of the
   // camera. The renderer shadows only the brightest directional light, so it casts none.
   const Entity fill = scene.CreateEntity("Fill Light");
   scene.Get<Transform>(fill).Rotation = GetLightRotation(rtm::vector_set(-0.7f, -0.15f, -0.7f));
   scene.Add<Light>(fill, Light{.Type = LightType::Directional, .Color = {0.9f, 0.95f, 1.0f}, .Intensity = SunIlluminance * 0.35f});
   scene.Add<SkyLight>(scene.CreateEntity("Sky Light"), SkyLight{.IsBackgroundVisible = isBackgroundVisible});
}


bool
CanPlaceInPreview(const AssetType type) {
   return type == AssetType::Material || type == AssetType::Mesh || type == AssetType::Model || type == AssetType::Skeleton || type == AssetType::Environment;
}


void
PlaceAssetInScene(Scene& scene, const AssetDatabase& database, const AssetId id, const AssetType type) {
   const std::filesystem::path& compiled = database.GetCompiledDirectory();
   switch (type) {
      case AssetType::Material:
         scene.Add<MeshInstance>(scene.CreateEntity("Sphere"), MeshInstance{.Mesh = GetPrimitiveMeshId(PrimitiveShape::Sphere), .Materials = {MaterialOverride{.Material = id}}});
         break;
      case AssetType::Environment:
         // The default material: a plain, rough surface that shows the light falling on it.
         scene.Add<MeshInstance>(scene.CreateEntity("Sphere"), MeshInstance{.Mesh = GetPrimitiveMeshId(PrimitiveShape::Sphere)});
         break;
      case AssetType::Model:
         InstantiateModel(scene, ReadAssetFile<ModelAsset>(compiled, id));
         break;
      case AssetType::Skeleton: {
         const AssetInfo* model = FindModel(database, id);
         if (model == nullptr) {
            throw std::runtime_error("its model cannot be found");
         }
         InstantiateModel(scene, ReadAssetFile<ModelAsset>(compiled, model->id));
         break;
      }
      case AssetType::Mesh: {
         bool isPlaced = false;
         if (const AssetInfo* model = FindModel(database, id)) {
            InstantiateModel(scene, ReadAssetFile<ModelAsset>(compiled, model->id));
            std::vector<Entity> others;
            scene.Each<MeshInstance>([&](const Entity entity, const MeshInstance& instance) {
               if (instance.Mesh == id) {
                  isPlaced = true;
               } else {
                  others.push_back(entity);
               }
            });
            for (const Entity entity : others) {
               scene.Remove<MeshInstance>(entity);
            }
         }
         if (!isPlaced) {
            scene.Add<MeshInstance>(scene.CreateEntity("Mesh"), MeshInstance{.Mesh = id});
         }
         break;
      }
      default:
         throw std::runtime_error("it is not something that can be drawn");
   }

   // Nothing plays on the skeletons, so they are given their rest poses, which an animation
   // system would otherwise have worked out.
   scene.Each<SkeletonPose>([&](const Entity, SkeletonPose& pose) {
      const SkeletonAsset skeleton = ReadAssetFile<SkeletonAsset>(compiled, pose.Skeleton);
      const std::span<const rtm::vqvf> restPose = skeleton.skeleton.GetModelRestPose();
      pose.ModelPose.assign(restPose.begin(), restPose.end());
      pose.PoseSkeleton = pose.Skeleton;
   });
   scene.UpdateWorldTransforms();
}

}
