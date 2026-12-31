#include "Pikzel/Renderer/SceneView.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Scene.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/matrix4x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-5f;


void
CheckVector(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, s_Tolerance));
}


// Takes a world-space point to view space with the view's matrix (row vectors, p * M).
rtm::vector4f
ToViewSpace(const pk::SceneView& view, const float x, const float y, const float z) {
   return rtm::matrix_mul_vector(rtm::vector_set(x, y, z, 1.0f), view.viewMatrix);
}

}


TEST_CASE("A camera's view follows its entity's world transform", "[renderer][camera]") {
   // Turned a quarter turn left (about +Y), so it looks down world -X, and placed at (1, 2, 3)
   // with a scale that must not affect the view.
   const pk::Transform transform{
      .Translation = rtm::vector_set(1.0f, 2.0f, 3.0f),
      .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), std::numbers::pi_v<float> / 2.0f),
      .Scale = rtm::vector_set(2.0f, 3.0f, 4.0f),
   };
   const pk::Camera camera{.VerticalFov = 1.0f, .NearDistance = 0.25f, .Ev100 = 9.0f};
   const pk::SceneView view = pk::CreateSceneView(camera, pk::MatrixFromTransform(transform));

   CheckVector(view.position, 1.0f, 2.0f, 3.0f);
   CheckVector(view.forward, -1.0f, 0.0f, 0.0f);
   CHECK(view.verticalFov == camera.VerticalFov);
   CHECK(view.nearDistance == camera.NearDistance);
   CHECK(view.ev100 == camera.Ev100);
   CHECK_FALSE(view.isAutoExposureEnabled);

   // The camera's position is the view-space origin, a point ahead of it is down -Z, and a
   // point above it is up +Y, all at their true distances despite the scale.
   CheckVector(ToViewSpace(view, 1.0f, 2.0f, 3.0f), 0.0f, 0.0f, 0.0f);
   CheckVector(ToViewSpace(view, -4.0f, 2.0f, 3.0f), 0.0f, 0.0f, -5.0f);
   CheckVector(ToViewSpace(view, 1.0f, 3.0f, 3.0f), 0.0f, 1.0f, 0.0f);
   // Its right (+X) is world -Z.
   CheckVector(ToViewSpace(view, 1.0f, 2.0f, 1.0f), 2.0f, 0.0f, 0.0f);
}


TEST_CASE("A camera's automatic exposure settings reach its view", "[renderer][camera]") {
   const pk::Camera camera{.IsAutoExposureEnabled = true, .ExposureCompensation = 1.5f, .MinEv100 = 3.0f, .MaxEv100 = 12.0f};
   const pk::SceneView view = pk::CreateSceneView(camera, rtm::matrix_identity());

   CHECK(view.isAutoExposureEnabled);
   CHECK(view.autoExposureSettings.compensation == camera.ExposureCompensation);
   CHECK(view.autoExposureSettings.minEv100 == camera.MinEv100);
   CHECK(view.autoExposureSettings.maxEv100 == camera.MaxEv100);
   // The caller gives the view its state; a camera has none.
   CHECK(view.autoExposure == nullptr);
}


TEST_CASE("A camera's bloom strength reaches its view", "[renderer][camera]") {
   const pk::SceneView view = pk::CreateSceneView({.BloomStrength = 0.2f}, rtm::matrix_identity());
   CHECK(view.bloomStrength == 0.2f);

   // A camera left alone looks as a view does without one.
   const pk::SceneView defaultView = pk::CreateSceneView({}, rtm::matrix_identity());
   CHECK(defaultView.bloomStrength == pk::SceneView{}.bloomStrength);
}


TEST_CASE("A camera follows its parent", "[renderer][camera]") {
   pk::Scene scene;
   const pk::Entity character = scene.CreateEntity("Character");
   const pk::Entity cameraEntity = scene.CreateEntity("Camera", character);
   scene.Add<pk::Camera>(cameraEntity);
   scene.Get<pk::Transform>(character).Translation = rtm::vector_set(10.0f, 0.0f, 0.0f);
   scene.Get<pk::Transform>(cameraEntity).Translation = rtm::vector_set(0.0f, 1.5f, 4.0f);
   scene.UpdateWorldTransforms();

   const pk::SceneView view = pk::CreateSceneView(scene.Get<pk::Camera>(cameraEntity), scene.Get<pk::WorldTransform>(cameraEntity).Matrix);
   CheckVector(view.position, 10.0f, 1.5f, 4.0f);
   CheckVector(view.forward, 0.0f, 0.0f, -1.0f);
}
