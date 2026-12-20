#include "Pikzel/Asset/AssetTypes.h"

namespace Pikzel {

std::string_view
GetAssetTypeName(const AssetType type) {
   switch (type) {
      case AssetType::Texture:
         return "texture";
      case AssetType::Material:
         return "material";
      case AssetType::Mesh:
         return "mesh";
      case AssetType::Model:
         return "model";
      case AssetType::Environment:
         return "environment";
      case AssetType::Skeleton:
         return "skeleton";
      case AssetType::Clip:
         return "clip";
      case AssetType::AnimationGraph:
         return "animation graph";
      case AssetType::BoneMask:
         return "bone mask";
      case AssetType::Ragdoll:
         return "ragdoll";
      case AssetType::Scene:
         return "scene";
      case AssetType::Prefab:
         return "prefab";
      case AssetType::AudioClip:
         return "audio clip";
      case AssetType::Font:
         return "font";
      case AssetType::CollisionMesh:
         return "collision mesh";
   }
   return "unknown asset type";
}


MaterialAsset
GetGltfDefaultMaterial() {
   return {.name = "default", .baseColor = {1.0f, 1.0f, 1.0f}, .baseMetalness = 1.0f, .specularRoughness = 1.0f};
}

}
