#include "Pikzel/Renderer/LevelOfDetail.h"

#include <cmath>

namespace Pikzel {

float
GetPixelSize(const float verticalFov, const uint32_t height) {
   return 2.0f * std::tan(0.5f * verticalFov) / static_cast<float>(height);
}


const MeshLod*
SelectLod(const std::span<const MeshLod> lods, const float maxError) {
   const MeshLod* selected = nullptr;
   for (const MeshLod& lod : lods) {
      if (lod.error > maxError) {
         break;
      }
      selected = &lod;
   }
   return selected;
}

}
