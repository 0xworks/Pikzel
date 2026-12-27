#include "PikzelEd/EntityFraming.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/vector4f.h>

namespace Pikzel {

namespace {

// Half the width of the box that stands for an entity with no mesh, in metres.
constexpr float s_PointHalfExtent = 0.5f;


void
Grow(std::optional<BoundingBox>& bounds, const std::optional<BoundingBox>& box) {
   if (!box) {
      return;
   }
   if (bounds) {
      bounds->min = rtm::vector_min(bounds->min, box->min);
      bounds->max = rtm::vector_max(bounds->max, box->max);
   } else {
      bounds = box;
   }
}

}


std::optional<BoundingBox>
ComputeFramingBounds(const Scene& scene, const std::span<const Entity> entities, const MeshBoundsLookup& getMeshBounds) {
   std::optional<BoundingBox> bounds;
   for (const Entity entity : entities) {
      std::optional<BoundingBox> meshes;
      std::optional<BoundingBox> points;
      const auto visit = [&](this const auto& self, const Entity current) -> void {
         Grow(meshes, getMeshBounds(current));
         const rtm::vector4f position = scene.Get<WorldTransform>(current).Matrix.w_axis;
         const rtm::vector4f halfExtent = rtm::vector_set(s_PointHalfExtent);
         Grow(points, BoundingBox{.min = rtm::vector_sub(position, halfExtent), .max = rtm::vector_add(position, halfExtent)});
         scene.ForEachChild(current, self);
      };
      visit(entity);
      Grow(bounds, meshes ? meshes : points);
   }
   return bounds;
}

}
