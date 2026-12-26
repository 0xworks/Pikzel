#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Frustum.h"
#include "Pikzel/Renderer/LightClusters.h"
#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Scene/Components/Light.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <span>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;


pk::GpuLight
MakePoint(const rtm::vector4f position, const float range) {
   return pk::ToGpuLight({.Type = pk::LightType::Point, .Range = range}, rtm::matrix_from_translation(position));
}


// Shines down -Z, turned by rotation.
pk::GpuLight
MakeSpot(const rtm::vector4f position, const float range, const float outerAngle, const rtm::quatf rotation = rtm::quat_identity()) {
   const rtm::vqvf transform = {rotation, position, rtm::vector_set(1.0f)};
   return pk::ToGpuLight({.Type = pk::LightType::Spot, .Range = range, .OuterConeAngle = outerAngle}, rtm::matrix_from_vqv(transform));
}


// Whether the light gives a point any light: Model.slang's DistanceAttenuation and SpotAttenuation
// are both above 0.
bool
IsReached(const pk::GpuLight& light, const rtm::vector4f point) {
   const rtm::vector4f toPoint = rtm::vector_sub(point, rtm::vector_load3(light.position.data()));
   const float distance = rtm::vector_length3(toPoint);
   if (distance * light.inverseRange >= 1.0f) {
      return false;
   }
   const float cosAngle = static_cast<float>(rtm::vector_dot3(toPoint, rtm::vector_load3(light.direction.data()))) / std::max(distance, 1e-4f);
   return light.type != pk::GpuLightType::Spot || cosAngle * light.spotScale + light.spotOffset > 0.0f;
}


std::span<const uint32_t>
GetLights(const pk::LightClusters& clusters, const std::size_t cluster) {
   return std::span(clusters.lightIndices).subspan(clusters.clusters[cluster].firstIndex, clusters.clusters[cluster].lightCount);
}


// How many clusters list a light.
std::ptrdiff_t
CountClusters(const pk::LightClusters& clusters, const uint32_t light) {
   return std::ranges::count(clusters.lightIndices, light);
}

}


// The property everything rests on: no light may be missing from a cluster it reaches. Random points
// of random views, of every shape, are looked up as the shader does, among lights of all sizes, in
// front of the camera, around it and behind it.
TEST_CASE("Every light that reaches a point is listed in the point's cluster", "[renderer][light][clusters]") {
   std::mt19937 random(7);
   const auto uniform = [&](const float min, const float max) {
      return std::uniform_real_distribution(min, max)(random);
   };
   const auto logUniform = [&](const float min, const float max) {
      return std::exp(uniform(std::log(min), std::log(max)));
   };
   const auto randomVector = [&](const float size) {
      return rtm::vector_set(uniform(-size, size), uniform(-size, size), uniform(-size, size));
   };

   int reachedCount = 0;
   int listedCount = 0;
   int missingCount = 0;
   for (int viewIndex = 0; viewIndex < 60; ++viewIndex) {
      const rtm::vector4f eye = randomVector(200.0f);
      const rtm::vector4f forward = rtm::vector_normalize3(rtm::vector_add(randomVector(1.0f), rtm::vector_set(0.0f, 0.0f, -1.5f)));
      const pk::LightClusterView view = {
         .viewMatrix = pk::CreateLookAtMatrix(eye, rtm::vector_add(eye, forward), rtm::vector_set(0.0f, 1.0f, 0.0f)),
         .verticalFov = uniform(0.1f, 2.8f),
         .aspectRatio = logUniform(0.05f, 20.0f),
         .nearDistance = logUniform(0.001f, 1.0f),
      };
      std::vector<pk::GpuLight> lights;
      for (int i = 0; i < 50; ++i) {
         const rtm::vector4f position = rtm::vector_add(eye, randomVector(logUniform(0.1f, 100.0f)));
         const float range = logUniform(0.05f, 100.0f);
         if (i % 2 == 0) {
            lights.push_back(MakePoint(position, range));
         } else {
            const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_normalize3(randomVector(1.0f)), uniform(0.0f, s_Pi));
            // Past 90 degrees too, where the cone wraps around behind the light.
            lights.push_back(MakeSpot(position, range, uniform(0.02f, 3.0f), rotation));
         }
      }
      const pk::LightClusters clusters = pk::BuildLightClusters(view, lights, 0);

      const rtm::matrix4x4f toWorld = rtm::matrix_inverse(view.viewMatrix);
      const float halfHeight = std::tan(view.verticalFov * 0.5f);
      for (int i = 0; i < 2000; ++i) {
         const float u = uniform(0.0f, 1.0f);
         const float v = uniform(0.0f, 1.0f);
         const float depth = logUniform(view.nearDistance, 300.0f);
         const rtm::vector4f viewPoint = rtm::vector_set((2.0f * u - 1.0f) * halfHeight * view.aspectRatio * depth, (1.0f - 2.0f * v) * halfHeight * depth, -depth, 1.0f);
         const rtm::vector4f point = rtm::matrix_mul_vector(viewPoint, toWorld);
         const std::span<const uint32_t> listed = GetLights(clusters, pk::FindLightCluster(clusters, u, v, depth));
         listedCount += static_cast<int>(listed.size());
         for (uint32_t light = 0; light < lights.size(); ++light) {
            if (IsReached(lights[light], point)) {
               ++reachedCount;
               missingCount += std::ranges::contains(listed, light) ? 0 : 1;
            }
         }
      }
   }
   CHECK(missingCount == 0);
   // The test means nothing unless lights do reach the points, and the lists are of use only if most
   // of the lights in them do.
   CHECK(reachedCount > 10'000);
   CHECK(listedCount < 2 * reachedCount);
}


TEST_CASE("A light is listed only near what it reaches", "[renderer][light][clusters]") {
   const pk::LightClusterView view = {.verticalFov = s_Pi / 3.0f, .aspectRatio = 16.0f / 9.0f};
   // Something far away, so that the slices span a street.
   const pk::GpuLight distant = MakePoint(rtm::vector_set(0.0f, 0.0f, -95.0f), 5.0f);

   SECTION("a small light in the middle of the view, in the few clusters around it") {
      const std::vector lights = {distant, MakePoint(rtm::vector_set(0.0f, 0.0f, -20.0f), 1.0f)};
      const pk::LightClusters clusters = pk::BuildLightClusters(view, lights, 0);
      CHECK(std::ranges::contains(GetLights(clusters, pk::FindLightCluster(clusters, 0.5f, 0.5f, 20.0f)), 1u));
      CHECK(CountClusters(clusters, 1) <= 12);
      // In the same tile, but nearer the camera, and further away.
      CHECK(GetLights(clusters, pk::FindLightCluster(clusters, 0.5f, 0.5f, 10.0f)).empty());
      CHECK(GetLights(clusters, pk::FindLightCluster(clusters, 0.5f, 0.5f, 40.0f)).empty());
   }

   SECTION("a light around the camera, in every cluster nearby") {
      const std::vector lights = {distant, MakePoint(rtm::vector_zero(), 10.0f)};
      const pk::LightClusters clusters = pk::BuildLightClusters(view, lights, 0);
      for (const float u : {0.0f, 0.5f, 1.0f}) {
         for (const float v : {0.0f, 0.5f, 1.0f}) {
            CHECK(std::ranges::contains(GetLights(clusters, pk::FindLightCluster(clusters, u, v, 0.1f)), 1u));
            CHECK(GetLights(clusters, pk::FindLightCluster(clusters, u, v, 30.0f)).empty());
         }
      }
   }

   SECTION("a light behind the camera, in none") {
      const std::vector lights = {distant, MakePoint(rtm::vector_set(0.0f, 0.0f, 10.0f), 5.0f)};
      CHECK(CountClusters(pk::BuildLightClusters(view, lights, 0), 1) == 0);
   }

   SECTION("a spot light, along its beam and not around it") {
      // Across the view, from the left.
      const rtm::quatf towardsRight = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), -s_Pi / 2.0f);
      const rtm::vector4f position = rtm::vector_set(-10.0f, 0.0f, -20.0f);
      const std::vector lights = {MakePoint(position, 20.0f), MakeSpot(position, 20.0f, 0.2f, towardsRight)};
      const pk::LightClusters clusters = pk::BuildLightClusters(view, lights, 0);
      CHECK(std::ranges::contains(GetLights(clusters, pk::FindLightCluster(clusters, 0.6f, 0.5f, 20.0f)), 1u));
      CHECK_FALSE(std::ranges::contains(GetLights(clusters, pk::FindLightCluster(clusters, 0.6f, 0.05f, 20.0f)), 1u));
      CHECK(CountClusters(clusters, 1) * 8 < CountClusters(clusters, 0));
   }
}


TEST_CASE("Lights that reach everywhere are left out of the clusters", "[renderer][light][clusters]") {
   const pk::GpuLight sun = pk::ToGpuLight({.Type = pk::LightType::Directional}, rtm::matrix_identity());
   const pk::GpuLight endless = pk::ToGpuLight({.Type = pk::LightType::Point}, rtm::matrix_identity());
   const pk::GpuLight lamp = MakePoint(rtm::vector_set(0.0f, 0.0f, -5.0f), 1.0f);
   CHECK(pk::IsUnboundedLight(sun));
   CHECK(pk::IsUnboundedLight(endless));
   CHECK_FALSE(pk::IsUnboundedLight(lamp));

   // The lists' indices count from the first light, not the first with a range.
   const pk::LightClusters clusters = pk::BuildLightClusters({}, std::vector{sun, endless, lamp}, 2);
   CHECK(CountClusters(clusters, 2) > 0);
   CHECK(CountClusters(clusters, 2) == std::ssize(clusters.lightIndices));

   // With no others there is nothing to list, but the shader still looks its clusters up.
   for (const pk::LightClusters& empty : {pk::BuildLightClusters({}, std::vector{sun, endless}, 2), pk::BuildLightClusters({}, {}, 0)}) {
      CHECK(empty.lightIndices.empty());
      REQUIRE(empty.clusters.size() == pk::s_LightClusterCount);
      CHECK(GetLights(empty, pk::FindLightCluster(empty, 0.5f, 0.5f, 10.0f)).empty());
   }
}


TEST_CASE("Lights that do not fit in the lists are left out whole, the last first", "[renderer][light][clusters]") {
   // Each reaches every cluster.
   const std::vector lights(5, MakePoint(rtm::vector_zero(), 100.0f));
   const pk::LightClusters clusters = pk::BuildLightClusters({}, lights, 0, 3 * pk::s_LightClusterCount + 1);
   CHECK(clusters.droppedLightCount == 2);
   for (const uint32_t light : {0u, 1u, 2u}) {
      CHECK(CountClusters(clusters, light) == pk::s_LightClusterCount);
   }
   CHECK(CountClusters(clusters, 3) == 0);
   CHECK(pk::BuildLightClusters({}, lights, 0).droppedLightCount == 0);
}
