#include "Pikzel/Scene/MeshBounds.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include <rtm/matrix3x3f.h>
#include <rtm/matrix3x4f.h>
#include <rtm/vector4f.h>

#include <cmath>
#include <exception>

namespace Pikzel {

namespace {

// Whether a transform squashes space flat (a zero scale), so that it has no inverse.
bool IsFlattening(const rtm::matrix3x4f& matrix) {
   const float determinant = rtm::scalar_cast(rtm::matrix_determinant(rtm::matrix_set(matrix.x_axis, matrix.y_axis, matrix.z_axis)));
   return std::abs(determinant) < 1e-12f;
}


// Grows bounds by box, carried by transform: by each of its corners, since a turned box is no
// longer lined up with the axes.
void GrowByBox(std::optional<BoundingBox>& bounds, const BoundingBox& box, const rtm::matrix3x4f& transform) {
   for (int corner = 0; corner < 8; ++corner) {
      const rtm::vector4f local = rtm::vector_set(
         corner & 1 ? rtm::vector_get_x(box.max) : rtm::vector_get_x(box.min),
         corner & 2 ? rtm::vector_get_y(box.max) : rtm::vector_get_y(box.min),
         corner & 4 ? rtm::vector_get_z(box.max) : rtm::vector_get_z(box.min)
      );
      const rtm::vector4f point = rtm::matrix_mul_point3(local, transform);
      if (bounds) {
         bounds->min = rtm::vector_min(bounds->min, point);
         bounds->max = rtm::vector_max(bounds->max, point);
      } else {
         bounds = BoundingBox{point, point};
      }
   }
}


// The entity whose space a skinned mesh on entity is posed in: the nearest one at or above it
// with a SkeletonPose of the mesh's skeleton, as the renderer finds it. Null if there is none.
Entity FindSkeletonEntity(const Scene& scene, const Entity entity, const AssetId skeleton) {
   for (Entity current = entity; !current.IsNull(); current = scene.GetParent(current)) {
      const SkeletonPose* pose = scene.TryGet<SkeletonPose>(current);
      if (pose != nullptr && pose->Skeleton == skeleton) {
         return current;
      }
   }
   return Entity();
}


// The mesh, once loaded, or null if it failed to load. A mesh that will not load is not drawn
// either, so there is nothing of it to measure.
const MeshAsset* Wait(const AssetHandle<MeshAsset>& handle) {
   try {
      return &handle.Wait();
   } catch (const std::exception&) {
      return nullptr;
   }
}

}


std::optional<BoundingBox> ComputeMeshBounds(const Scene& scene, const Entity root, AssetManager& assets) {
   const rtm::matrix3x4f& rootWorld = scene.Get<WorldTransform>(root).Matrix;
   if (IsFlattening(rootWorld)) {
      return std::nullopt;
   }
   const rtm::matrix3x4f worldToRoot = rtm::matrix_inverse(rootWorld);

   std::optional<BoundingBox> bounds;
   const auto grow = [&](this const auto& self, const Entity entity) -> void {
      if (const MeshInstance* instance = scene.TryGet<MeshInstance>(entity)) {
         // The renderer keeps only the GPU copy of a mesh, so the asset is loaded again.
         const AssetHandle<MeshAsset> handle = assets.Load<MeshAsset>(instance->Mesh);
         if (const MeshAsset* mesh = Wait(handle)) {
            // A skinned mesh's vertices are its bind pose, in the space of the entity its skeleton
            // hangs from: skinning them with the bind pose leaves them where they are.
            const Entity space = mesh->skin ? FindSkeletonEntity(scene, entity, mesh->skin->skeleton) : entity;
            if (!space.IsNull()) {
               GrowByBox(bounds, mesh->bounds, rtm::matrix_mul(scene.Get<WorldTransform>(space).Matrix, worldToRoot));
            }
         }
      }
      scene.ForEachChild(entity, self);
   };
   grow(root);
   return bounds;
}

}
