#include "Pikzel/Renderer/ShadowCascades.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;
using Catch::Matchers::WithinRel;

namespace {

constexpr float s_VerticalFov = std::numbers::pi_v<float> / 4.0f;
constexpr float s_AspectRatio = 16.0f / 9.0f;


// The eight corners of a slice of the view frustum, for a camera at the origin looking
// down -Z.
std::array<rtm::vector4f, 8>
GetSliceCorners(const float nearDistance, const float farDistance) {
   const float tanHalfFov = std::tan(s_VerticalFov * 0.5f);
   std::array<rtm::vector4f, 8> corners;
   std::size_t i = 0;
   for (const float distance : {nearDistance, farDistance}) {
      const float halfHeight = distance * tanHalfFov;
      const float halfWidth = halfHeight * s_AspectRatio;
      for (const float sx : {-1.0f, 1.0f}) {
         for (const float sy : {-1.0f, 1.0f}) {
            corners[i++] = rtm::vector_set(sx * halfWidth, sy * halfHeight, -distance, 1.0f);
         }
      }
   }
   return corners;
}


pk::ShadowCascadeSettings
MakeSettings(const float nearDistance, const float farDistance) {
   return {
      .cameraPosition = rtm::vector_zero(),
      .cameraForward = rtm::vector_set(0.0f, 0.0f, -1.0f),
      .verticalFov = s_VerticalFov,
      .aspectRatio = s_AspectRatio,
      .nearDistance = nearDistance,
      .farDistance = farDistance,
      .lightDirection = rtm::vector_normalize3(rtm::vector_set(0.3f, -1.0f, -0.4f)),
      .casterCenter = rtm::vector_set(0.0f, 0.0f, -50.0f),
      .casterRadius = 60.0f,
      .mapSize = 1024,
   };
}

}


TEST_CASE("Cascade splits run from near to far, blending uniform and logarithmic", "[renderer][shadows]") {
   SECTION("The ends are exact and the splits increase") {
      const auto splits = pk::ComputeCascadeSplits(0.1f, 100.0f, 4, 0.75f);
      REQUIRE(splits.size() == 5);
      CHECK(splits.front() == 0.1f);
      CHECK(splits.back() == 100.0f);
      for (std::size_t i = 1; i < splits.size(); ++i) {
         CHECK(splits[i] > splits[i - 1]);
      }
   }

   SECTION("Weight 0 is uniform") {
      const auto splits = pk::ComputeCascadeSplits(1.0f, 9.0f, 4, 0.0f);
      CHECK_THAT(splits[1], WithinAbs(3.0f, 1e-5f));
      CHECK_THAT(splits[2], WithinAbs(5.0f, 1e-5f));
      CHECK_THAT(splits[3], WithinAbs(7.0f, 1e-5f));
   }

   SECTION("Weight 1 is logarithmic: each cascade ends the same multiple of its start") {
      const auto splits = pk::ComputeCascadeSplits(1.0f, 10000.0f, 4, 1.0f);
      CHECK_THAT(splits[1], WithinRel(10.0f, 1e-5f));
      CHECK_THAT(splits[2], WithinRel(100.0f, 1e-5f));
      CHECK_THAT(splits[3], WithinRel(1000.0f, 1e-5f));
   }
}


TEST_CASE("Frustum slice sphere encloses the slice and touches its farthest corners", "[renderer][shadows]") {
   // A thin slice, whose centre lies inside it, and a deep one, whose centre would lie
   // beyond the far plane and is clamped to it.
   for (const auto& [nearDistance, farDistance] : {std::pair(10.0f, 12.0f), std::pair(0.01f, 50.0f)}) {
      const pk::FrustumSliceSphere sphere = pk::ComputeFrustumSliceSphere(s_VerticalFov, s_AspectRatio, nearDistance, farDistance);
      CHECK(sphere.distance >= nearDistance);
      CHECK(sphere.distance <= farDistance);

      const auto center = rtm::vector_set(0.0f, 0.0f, -sphere.distance, 1.0f);
      float farthest = 0.0f;
      for (const rtm::vector4f& corner : GetSliceCorners(nearDistance, farDistance)) {
         const float distance = rtm::vector_distance3(corner, center);
         CHECK(distance <= sphere.radius * (1.0f + 1e-5f));
         farthest = std::max(farthest, distance);
      }
      // Smallest: no larger than it needs to be to reach the farthest corner.
      CHECK_THAT(farthest, WithinRel(sphere.radius, 1e-5f));
   }
}


TEST_CASE("A fitted cascade covers its slice and the casters in front of it", "[renderer][shadows]") {
   const pk::ShadowCascadeSettings settings = MakeSettings(2.0f, 8.0f);
   const pk::ShadowCascade cascade = pk::FitShadowCascade(settings);

   SECTION("Every corner of the slice lands inside the map and its depth range") {
      for (const rtm::vector4f& corner : GetSliceCorners(settings.nearDistance, settings.farDistance)) {
         const auto clip = rtm::matrix_mul_vector(corner, cascade.viewProjection);
         CHECK_THAT(rtm::vector_get_w(clip), WithinAbs(1.0f, 1e-6f));
         CHECK(std::abs(rtm::vector_get_x(clip)) <= 1.0f);
         CHECK(std::abs(rtm::vector_get_y(clip)) <= 1.0f);
         CHECK(rtm::vector_get_z(clip) >= 0.0f);
         CHECK(rtm::vector_get_z(clip) <= 1.0f);
      }
   }

   SECTION("The caster sphere's point nearest the light is not clipped by the near plane") {
      const auto nearestCaster = rtm::vector_mul_add(settings.lightDirection, -settings.casterRadius, settings.casterCenter);
      const auto clip = rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(nearestCaster), rtm::vector_get_y(nearestCaster), rtm::vector_get_z(nearestCaster), 1.0f), cascade.viewProjection);
      CHECK(rtm::vector_get_z(clip) <= 1.0f + 1e-5f);
   }

   SECTION("Depth is greater nearer the light, as reversed-Z wants") {
      const auto point = rtm::vector_set(0.0f, 0.0f, -5.0f, 1.0f);
      const auto towardsLight = rtm::vector_mul_add(settings.lightDirection, -1.0f, point);
      const float depth = rtm::vector_get_z(rtm::matrix_mul_vector(point, cascade.viewProjection));
      const float nearerDepth = rtm::vector_get_z(rtm::matrix_mul_vector(rtm::vector_set(rtm::vector_get_x(towardsLight), rtm::vector_get_y(towardsLight), rtm::vector_get_z(towardsLight), 1.0f), cascade.viewProjection));
      CHECK(nearerDepth > depth);
   }
}


TEST_CASE("Casters are culled only when they cannot shadow the cascade", "[renderer][shadows]") {
   const pk::ShadowCascadeSettings settings = MakeSettings(2.0f, 8.0f);
   const pk::ShadowCascade cascade = pk::FitShadowCascade(settings);
   const auto direction = settings.lightDirection;
   const auto up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   const auto across = rtm::vector_normalize3(rtm::vector_cross3(direction, up));
   const auto inSlice = rtm::vector_set(0.0f, 0.0f, -5.0f);

   SECTION("A caster in the slice, or up the light's direction from it, is kept") {
      CHECK(pk::IsSphereInShadowCascade(cascade, inSlice, 0.1f));
      // Far towards the light, but still inside the depth range, which reaches back to
      // include every caster.
      CHECK(pk::IsSphereInShadowCascade(cascade, rtm::vector_mul_add(direction, -40.0f, inSlice), 0.1f));
   }

   SECTION("A caster off to the side is culled, unless it is big enough to reach in") {
      const auto aside = rtm::vector_mul_add(across, 3.0f * cascade.halfSize, inSlice);
      CHECK_FALSE(pk::IsSphereInShadowCascade(cascade, aside, 0.1f));
      CHECK(pk::IsSphereInShadowCascade(cascade, aside, 2.5f * cascade.halfSize));
   }

   SECTION("A caster beyond the far end, away from the light, is culled") {
      const auto beyond = rtm::vector_mul_add(direction, 3.0f * cascade.depthRange, inSlice);
      CHECK_FALSE(pk::IsSphereInShadowCascade(cascade, beyond, 0.1f));
   }
}


TEST_CASE("A cascade moves in whole texels as the camera moves", "[renderer][shadows]") {
   // Shadow edges stay still only if a fixed world point lands at the same position within
   // its texel whichever way the camera has moved.
   pk::ShadowCascadeSettings settings = MakeSettings(1.0f, 6.0f);
   const pk::ShadowCascade before = pk::FitShadowCascade(settings);
   settings.cameraPosition = rtm::vector_set(0.137f, 0.021f, -0.291f);
   const pk::ShadowCascade after = pk::FitShadowCascade(settings);
   REQUIRE(before.texelSize == after.texelSize);

   const auto point = rtm::vector_set(0.4f, -0.2f, -3.0f, 1.0f);
   const auto clipBefore = rtm::matrix_mul_vector(point, before.viewProjection);
   const auto clipAfter = rtm::matrix_mul_vector(point, after.viewProjection);
   // Clip space spans 2 units over mapSize texels.
   const float texelsPerClipUnit = static_cast<float>(settings.mapSize) / 2.0f;
   const float movedX = (rtm::vector_get_x(clipAfter) - rtm::vector_get_x(clipBefore)) * texelsPerClipUnit;
   const float movedY = (rtm::vector_get_y(clipAfter) - rtm::vector_get_y(clipBefore)) * texelsPerClipUnit;
   CHECK(std::abs(movedX) + std::abs(movedY) > 1.0f); // it did move
   CHECK_THAT(movedX, WithinAbs(std::round(movedX), 1e-3f));
   CHECK_THAT(movedY, WithinAbs(std::round(movedY), 1e-3f));
}
