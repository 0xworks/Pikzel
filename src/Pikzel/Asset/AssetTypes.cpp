#include "Pikzel/Asset/AssetTypes.h"

namespace Pikzel {

std::string_view GetAssetTypeName(const AssetType type) {
   switch (type) {
      case AssetType::Texture:
         return "texture";
      case AssetType::Material:
         return "material";
      case AssetType::Mesh:
         return "mesh";
      case AssetType::Model:
         return "model";
   }
   return "unknown asset type";
}

}
