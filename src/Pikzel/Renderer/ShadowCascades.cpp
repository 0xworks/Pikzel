#include "Pikzel/Renderer/ShadowCascades.h"
#include "Pikzel/Core/Assert.h"
#include "Pikzel/Renderer/Camera.h"

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>

namespace Pikzel {

std::vector<float>
ComputeCascadeSplits(const float nearDistance, const float farDistance, const uint32_t cascadeCount, const float logarithmicWeight) {
   PKZL_CORE_ASSERT(nearDistance > 0.0f && farDistance > nearDistance, "Need 0 < nearDistance < farDistance");
   PKZL_CORE_ASSERT(cascadeCount > 0, "Need at least one cascade");
   PKZL_CORE_ASSERT(logarithmicWeight >= 0.0f && logarithmicWeight <= 1.0f, "logarithmicWeight blends between 0 and 1");

   // The logarithmic split puts boundary i at near * (far / near)^(i / count), so every
   // cascade's far distance is the same multiple of its near distance. The uniform split
   // puts it at near + (far - near) * i / count. The practical split blends the two.
   std::vector<float> splits(cascadeCount + 1);
   for (uint32_t i = 0; i <= cascadeCount; ++i) {
      const float fraction = static_cast<float>(i) / static_cast<float>(cascadeCount);
      const float logarithmic = nearDistance * std::pow(farDistance / nearDistance, fraction);
      const float uniform = nearDistance + (farDistance - nearDistance) * fraction;
      splits[i] = logarithmicWeight * logarithmic + (1.0f - logarithmicWeight) * uniform;
   }
   // Exactly the requested range, whatever the rounding above.
   splits.front() = nearDistance;
   splits.back() = farDistance;
   return splits;
}


FrustumSliceSphere
ComputeFrustumSliceSphere(const float verticalFov, const float aspectRatio, const float nearDistance, const float farDistance) {
   PKZL_CORE_ASSERT(farDistance > nearDistance && nearDistance >= 0.0f, "Need 0 <= nearDistance < farDistance");

   // At distance z in front of the camera, the frustum's corners are z * k from the view
   // axis, where k is the half-diagonal of the view at distance 1:
   //
   //    k^2 = tan^2(fov / 2) * (1 + aspectRatio^2)
   //
   // By symmetry the smallest enclosing sphere is centred on the axis. At distance s it is
   // equally far from the near and far corners when
   //
   //    (s - n)^2 + (n k)^2 = (f - s)^2 + (f k)^2,  so  s = (n + f)(1 + k^2) / 2
   //
   // For a wide or deep slice that point lies beyond the far plane. The far face's corners
   // are then the farthest points from any centre on the axis, and the smallest sphere is
   // centred on the far face, through its corners.
   const float tanHalfFov = std::tan(verticalFov * 0.5f);
   const float kSquared = tanHalfFov * tanHalfFov * (1.0f + aspectRatio * aspectRatio);
   const float distance = std::min(0.5f * (nearDistance + farDistance) * (1.0f + kSquared), farDistance);
   const float alongAxis = farDistance - distance;
   const float radius = std::sqrt(alongAxis * alongAxis + farDistance * farDistance * kSquared);
   return {.distance = distance, .radius = radius};
}


ShadowCascade
FitShadowCascade(const ShadowCascadeSettings& settings) {
   const FrustumSliceSphere slice = ComputeFrustumSliceSphere(settings.verticalFov, settings.aspectRatio, settings.nearDistance, settings.farDistance);

   // The slice's radius changes whenever its distances do, which they do as the camera
   // moves if the caller fits them to the scene. Each change rescales the map and moves
   // every texel, so shadow edges would crawl. Rounding the radius up to the next of eight
   // steps per doubling keeps it fixed through small changes, for up to 9% more area.
   const float radius = std::exp2(std::ceil(std::log2(slice.radius) * 8.0f) / 8.0f);
   const float texelSize = 2.0f * radius / static_cast<float>(settings.mapSize);

   // The light's axes. Any up direction will do, as long as it is not parallel to the light.
   // They depend only on the light, so they stay fixed while the camera moves.
   const rtm::vector4f direction = settings.lightDirection;
   const rtm::vector4f up = std::abs(rtm::vector_get_y(direction)) < 0.99f ? rtm::vector_set(0.0f, 1.0f, 0.0f) : rtm::vector_set(0.0f, 0.0f, 1.0f);
   const rtm::vector4f right = rtm::vector_normalize3(rtm::vector_cross3(direction, up));
   const rtm::vector4f lightUp = rtm::vector_cross3(right, direction);

   // Snap the centre, across the light's view, to a whole number of texels. As the camera
   // moves, the map then moves in whole texels too, so every caster is rasterised onto the
   // same texel grid each frame and its shadow's edges stay still. Without snapping they
   // shimmer, because the map's texels slide over the scene by fractions of a texel.
   const rtm::vector4f sliceCenter = rtm::vector_mul_add(settings.cameraForward, slice.distance, settings.cameraPosition);
   const float x = rtm::vector_dot3(sliceCenter, right);
   const float y = rtm::vector_dot3(sliceCenter, lightUp);
   const float snappedX = std::round(x / texelSize) * texelSize;
   const float snappedY = std::round(y / texelSize) * texelSize;
   rtm::vector4f center = rtm::vector_mul_add(right, snappedX - x, sliceCenter);
   center = rtm::vector_mul_add(lightUp, snappedY - y, center);

   // Depth, as distance along the light's direction from the centre. Receivers lie within
   // the sphere, from -radius to +radius. Casters can be further towards the light, so the
   // near end reaches back to the caster sphere where that is further.
   const float casterNear = rtm::vector_dot3(rtm::vector_sub(settings.casterCenter, center), direction) - settings.casterRadius;
   const float nearOffset = std::min(-radius, casterNear);
   const float farOffset = radius;

   const rtm::vector4f eye = rtm::vector_mul_add(direction, nearOffset, center);
   const rtm::matrix4x4f view = CreateLookAtMatrix(eye, rtm::vector_add(eye, direction), up);
   const rtm::matrix4x4f projection = CreateOrthographicMatrix(2.0f * radius, 2.0f * radius, 0.0f, farOffset - nearOffset);
   return {.viewProjection = rtm::matrix_mul(view, projection), .texelSize = texelSize, .halfSize = radius, .depthRange = farOffset - nearOffset};
}


bool
IsSphereInShadowCascade(const ShadowCascade& cascade, const rtm::vector4f center, const float radius) {
   // In the cascade's clip space the box is x and y from -1 to +1 and depth from 0 to 1, and
   // the projection is orthographic, so a sphere stays a sphere, only scaled differently
   // across the light (1 / halfSize) and along it (1 / depthRange). Testing the centre
   // against the box grown by the scaled radius is the classic sphere-against-box test,
   // done separately on each axis.
   const rtm::vector4f clip = rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(center), rtm::vector_get_y(center), rtm::vector_get_z(center), 1.0f), cascade.viewProjection);
   const float acrossRadius = radius / cascade.halfSize;
   const float depthRadius = radius / cascade.depthRange;
   return std::abs(rtm::vector_get_x(clip)) <= 1.0f + acrossRadius && std::abs(rtm::vector_get_y(clip)) <= 1.0f + acrossRadius && rtm::vector_get_z(clip) >= -depthRadius && rtm::vector_get_z(clip) <= 1.0f + depthRadius;
}

}
