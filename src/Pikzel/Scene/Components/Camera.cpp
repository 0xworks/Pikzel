#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Scene.h"

namespace Pikzel {

Entity FindPrimaryCamera(const Scene& scene) {
   Entity best;
   bool isBestPrimary = false;
   scene.Each<const Camera>([&](const Entity entity, const Camera& camera) {
      // A marked camera beats an unmarked one. Between equals, EnTT's iteration order is not
      // the order entities were created in, and changes as components are added and removed,
      // so ties are broken by handle.
      const bool isBetter = best.IsNull() || (camera.IsPrimary && !isBestPrimary) || (camera.IsPrimary == isBestPrimary && entity.GetHandle() < best.GetHandle());
      if (isBetter) {
         best = entity;
         isBestPrimary = camera.IsPrimary;
      }
   });
   return best;
}


uint32_t CountPrimaryCameras(const Scene& scene) {
   uint32_t count = 0;
   scene.Each<const Camera>([&](Entity, const Camera& camera) {
      if (camera.IsPrimary) {
         ++count;
      }
   });
   return count;
}

}
