#include "PikzelEd/EntityPicking.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EntitySelection.h"

#include <algorithm>
#include <cmath>

namespace Pikzel {

ScissorRect
GetPickRegion(const std::array<float, 2>& from, const std::array<float, 2>& to, const uint32_t width, const uint32_t height) {
   PKZL_ASSERT(width > 0 && height > 0, "An empty image has no pixels to pick from");
   const auto toPixel = [](const float position, const uint32_t size) {
      return static_cast<uint32_t>(std::clamp(std::floor(position), 0.0f, static_cast<float>(size - 1)));
   };
   const uint32_t left = toPixel(std::min(from[0], to[0]), width);
   const uint32_t right = toPixel(std::max(from[0], to[0]), width);
   const uint32_t top = toPixel(std::min(from[1], to[1]), height);
   const uint32_t bottom = toPixel(std::max(from[1], to[1]), height);
   return {
      .x = static_cast<int32_t>(left),
      .y = static_cast<int32_t>(top),
      .width = right - left + 1,
      .height = bottom - top + 1,
   };
}


// The handle plus one, as 0 is empty space.
uint32_t
GetPickId(const Entity entity) {
   return entity.GetHandle() + 1;
}


// A box can cover millions of pixels, but neighbours mostly show the same entity, so only where the
// id changes is the set looked at.
void
CollectEntityIds(const std::span<const uint32_t> pixels, std::unordered_set<uint32_t>& ids) {
   uint32_t previous = 0;
   for (const uint32_t id : pixels) {
      if (id != previous && id != 0) {
         ids.insert(id);
      }
      previous = id;
   }
}


std::vector<Entity>
FindPickedEntities(const Scene& scene, const std::unordered_set<uint32_t>& ids) {
   std::vector<Entity> entities;
   entities.reserve(ids.size());
   for (const uint32_t id : ids) {
      // See GetPickId.
      if (const Entity entity = scene.FindEntityByHandle(id - 1); !entity.IsNull()) {
         entities.push_back(entity);
      }
   }
   return SortByHierarchy(scene, entities);
}

}
