#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Renderer/Frustum.h"
#include "Pikzel/Renderer/LightSelection.h"
#include "Pikzel/Scene/Components/Light.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;
constexpr pk::ShadowLimits s_Limits = {.spotCount = 2, .pointCount = 2};


// A camera at the origin looking down -Z, with a 90 degree field of view.
rtm::matrix4x4f
MakeViewProjection() {
   const auto view = pk::CreateLookAtMatrix(rtm::vector_zero(), rtm::vector_set(0.0f, 0.0f, -1.0f), rtm::vector_set(0.0f, 1.0f, 0.0f));
   return rtm::matrix_mul(view, pk::CreatePerspectiveMatrix(s_Pi / 2.0f, 1.0f, 0.1f));
}


pk::SceneLight
MakePoint(const uint32_t id, const rtm::vector4f position, const float intensity, const std::optional<float> range = {}) {
   return {.id = id, .light = pk::ToGpuLight({.Type = pk::LightType::Point, .Intensity = intensity, .Range = range}, rtm::matrix_from_translation(position))};
}


// Turned about Y by yaw, from shining down -Z.
pk::SceneLight
MakeSpot(const uint32_t id, const rtm::vector4f position, const float intensity, const std::optional<float> range = {}, const float yaw = 0.0f, const float outerAngle = s_Pi / 6.0f) {
   const rtm::vqvf transform = {rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw), position, rtm::vector_set(1.0f)};
   return {.id = id, .light = pk::ToGpuLight({.Type = pk::LightType::Spot, .Intensity = intensity, .Range = range, .OuterConeAngle = outerAngle}, rtm::matrix_from_vqv(transform))};
}


pk::SceneLight
MakeDirectional(const uint32_t id, const float intensity) {
   return {.id = id, .light = pk::ToGpuLight({.Type = pk::LightType::Directional, .Intensity = intensity}, rtm::matrix_identity())};
}


pk::LightSelection
Select(const std::vector<pk::SceneLight>& lights, pk::LightHistory& history, const pk::ShadowLimits& limits = s_Limits, const rtm::vector4f cameraPosition = rtm::vector_zero()) {
   return pk::SelectLights(lights, pk::CreateFrustum(MakeViewProjection()), cameraPosition, limits, history);
}


using Ids = std::vector<uint32_t>;


// The history holds the ids of the lights just given shadows, in no particular order.
Ids
Sorted(Ids ids) {
   std::ranges::sort(ids);
   return ids;
}


// Which of the scene's lights were selected, in order. A selection holds copies, so they are told
// apart by their intensities, which must all differ.
Ids
FindIds(const std::vector<pk::SceneLight>& lights, const pk::LightSelection& selection) {
   const auto getIntensity = [](const pk::SceneLight& light) {
      return light.light.intensity;
   };
   Ids ids;
   for (const pk::LightSelection::Entry& entry : selection.lights) {
      ids.push_back(std::ranges::find(lights, entry.light.intensity, getIntensity)->id);
   }
   return ids;
}

}


TEST_CASE("However many lights are in view, all are used, those with the most effect on it first", "[renderer][light]") {
   // Nearly as bright as each other, so the nearest have the most effect.
   std::vector<pk::SceneLight> lights;
   for (uint32_t i = 0; i < 100; ++i) {
      lights.push_back(MakePoint(i, rtm::vector_set(0.0f, 0.0f, -500.0f + 5.0f * static_cast<float>(i)), 100.0f + 0.01f * static_cast<float>(i)));
   }
   pk::LightHistory history;
   const pk::LightSelection selection = Select(lights, history);
   const Ids ids = FindIds(lights, selection);
   REQUIRE(ids.size() == 100);
   CHECK(std::ranges::is_sorted(ids, std::ranges::greater()));
   CHECK(Sorted(history.shadowedLights) == Ids{98, 99});

   SECTION("whatever order the scene gives them in") {
      std::ranges::reverse(lights);
      pk::LightHistory reversedHistory;
      CHECK(FindIds(lights, Select(lights, reversedHistory)) == ids);
      CHECK(reversedHistory.shadowedLights == history.shadowedLights);
   }

   SECTION("and a distant light can come first if it is bright enough") {
      // A hundred times as far as light 99, at 5 m, so it needs over ten thousand times the intensity.
      lights.push_back(MakePoint(100, rtm::vector_set(0.0f, 0.0f, -500.0f), 2e6f));
      pk::LightHistory brightHistory;
      CHECK(FindIds(lights, Select(lights, brightHistory)).front() == 100);
      CHECK(Sorted(brightHistory.shadowedLights) == Ids{99, 100});
   }
}


TEST_CASE("Directional lights come first, however bright the others", "[renderer][light]") {
   std::vector<pk::SceneLight> lights;
   for (uint32_t i = 0; i < 6; ++i) {
      lights.push_back(MakePoint(i, rtm::vector_set(0.0f, 0.0f, -2.0f), 1e6f + 1000.0f * static_cast<float>(i)));
   }
   lights.push_back(MakeDirectional(6, 1.0f));
   lights.push_back(MakeDirectional(7, 2.0f));
   pk::LightHistory history;
   const pk::LightSelection selection = Select(lights, history);
   CHECK(FindIds(lights, selection) == Ids{7, 6, 5, 4, 3, 2, 1, 0});
   // Their shadows are not among those counted here.
   CHECK_FALSE(selection.lights[0].hasShadow);
   CHECK_FALSE(selection.lights[1].hasShadow);
}


TEST_CASE("Lights that reach nothing in view are left out", "[renderer][light]") {
   const auto select = [](const std::vector<pk::SceneLight>& lights) {
      pk::LightHistory history;
      return FindIds(lights, Select(lights, history));
   };

   SECTION("a point light behind the camera, unless its range reaches past it") {
      CHECK(select({MakePoint(0, rtm::vector_set(0.0f, 0.0f, 10.0f), 100.0f, 5.0f), MakePoint(1, rtm::vector_set(0.0f, 0.0f, 10.0f), 200.0f, 15.0f)}) == Ids{1});
   }

   SECTION("but not one with no range, which reaches everything") {
      CHECK(select({MakePoint(0, rtm::vector_set(0.0f, 0.0f, 1000.0f), 100.0f)}) == Ids{0});
   }

   SECTION("nor one in view whose range stops short of the camera") {
      CHECK(select({MakePoint(0, rtm::vector_set(0.0f, 0.0f, -100.0f), 100.0f, 5.0f)}) == Ids{0});
   }

   SECTION("a spot light behind the camera that shines away from it") {
      // Both have the range to reach the view, but only the first shines that way.
      CHECK(select({MakeSpot(0, rtm::vector_set(0.0f, 0.0f, 5.0f), 100.0f, 20.0f), MakeSpot(1, rtm::vector_set(0.0f, 0.0f, 5.0f), 200.0f, 20.0f, s_Pi)}) == Ids{0});
   }
}


// The sphere tested for a spot light has to hold everything the light reaches, or it would go out
// while still in view. A point just inside the cone's reach is put at the centre of a tiny frustum,
// for cones of each kind the test tells apart.
TEST_CASE("A spot light counts as in view wherever its cone reaches", "[renderer][light]") {
   constexpr float range = 10.0f;
   for (const float outerAngle : {0.1f, 0.6f, 0.8f, 1.2f, 1.5f, 1.8f}) {
      const pk::GpuLight light = MakeSpot(0, rtm::vector_zero(), 1.0f, range, 0.0f, outerAngle).light;
      CHECK_THAT(pk::GetSpotOuterAngle(light), WithinAbs(outerAngle, 1e-3f));
      for (const float angleFraction : {0.0f, 0.5f, 0.99f}) {
         for (const float distance : {0.01f, 5.0f, 9.99f}) {
            CAPTURE(outerAngle, angleFraction, distance);
            const float angle = angleFraction * outerAngle;
            const rtm::vector4f point = rtm::vector_set(distance * std::sin(angle), 0.0f, -distance * std::cos(angle));
            const rtm::vector4f eye = rtm::vector_add(point, rtm::vector_set(0.0f, 0.0f, 0.001f));
            const auto view = pk::CreateLookAtMatrix(eye, point, rtm::vector_set(0.0f, 1.0f, 0.0f));
            const auto viewProjection = rtm::matrix_mul(view, pk::CreateOrthographicMatrix(0.001f, 0.001f, 0.0f, 0.002f));
            CHECK(pk::IsLightInView(light, pk::CreateFrustum(viewProjection)));
         }
      }
   }
}


TEST_CASE("Shadows go to the lights with the most effect of each type", "[renderer][light]") {
   // The brightest of each type is far away, and has the least effect.
   const std::vector<pk::SceneLight> lights = {
      MakePoint(0, rtm::vector_set(0.0f, 0.0f, -100.0f), 1000.0f),
      MakePoint(1, rtm::vector_set(0.0f, 0.0f, -3.0f), 100.0f),
      MakePoint(2, rtm::vector_set(0.0f, 0.0f, -4.0f), 100.0f),
      MakeSpot(3, rtm::vector_set(0.0f, 0.0f, -100.0f), 1000.0f),
      MakeSpot(4, rtm::vector_set(0.0f, 0.0f, -5.0f), 100.0f),
      MakeSpot(5, rtm::vector_set(0.0f, 0.0f, -6.0f), 100.0f),
   };
   pk::LightHistory history;
   const pk::LightSelection selection = Select(lights, history);
   CHECK(selection.lights.size() == 6);
   CHECK(std::ranges::count(selection.lights, true, &pk::LightSelection::Entry::hasShadow) == 4);
   CHECK(Sorted(history.shadowedLights) == Ids{1, 2, 4, 5});
}


TEST_CASE("A light with shadows gives them up only to one with clearly more effect", "[renderer][light]") {
   constexpr pk::ShadowLimits limits = {.spotCount = 0, .pointCount = 1};
   const auto makeLights = [](const float secondIntensity) {
      return std::vector{MakePoint(0, rtm::vector_set(0.0f, 0.0f, -5.0f), 100.0f), MakePoint(1, rtm::vector_set(0.0f, 0.0f, -5.0f), secondIntensity)};
   };
   pk::LightHistory history;
   Select(makeLights(90.0f), history, limits);
   REQUIRE(history.shadowedLights == Ids{0});

   // A little more is not enough...
   Select(makeLights(110.0f), history, limits);
   CHECK(history.shadowedLights == Ids{0});
   // ...and a lot more is.
   Select(makeLights(150.0f), history, limits);
   CHECK(history.shadowedLights == Ids{1});
   // The new one then holds its place in the same way.
   Select(makeLights(90.0f), history, limits);
   CHECK(history.shadowedLights == Ids{1});

   // Without a history, the one with more effect is chosen at once.
   pk::LightHistory newHistory;
   Select(makeLights(110.0f), newHistory, limits);
   CHECK(newHistory.shadowedLights == Ids{1});
}


TEST_CASE("Being very close to the camera does not make a faint light outrank a bright one", "[renderer][light]") {
   pk::LightHistory history;
   Select({MakePoint(0, rtm::vector_set(0.0f, 0.0f, -0.01f), 1.0f), MakePoint(1, rtm::vector_set(0.0f, 0.0f, -5.0f), 100.0f)}, history, {.spotCount = 0, .pointCount = 1});
   CHECK(history.shadowedLights == Ids{1});
}


TEST_CASE("A scene without lights selects none", "[renderer][light]") {
   pk::LightHistory history = {.shadowedLights = {1}};
   const pk::LightSelection selection = Select({}, history);
   CHECK(selection.lights.empty());
   CHECK(history.shadowedLights.empty());
}
