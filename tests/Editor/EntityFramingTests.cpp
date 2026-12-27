#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EditorCamera.h"
#include "PikzelEd/EntityFraming.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <optional>
#include <unordered_map>
#include <vector>

namespace pk = Pikzel;

namespace {

using Point = std::array<float, 3>;


Point
ToPoint(const rtm::vector4f& vector) {
   return {rtm::vector_get_x(vector), rtm::vector_get_y(vector), rtm::vector_get_z(vector)};
}


pk::BoundingBox
MakeBox(const Point& min, const Point& max) {
   return {.min = rtm::vector_load3(min.data()), .max = rtm::vector_load3(max.data())};
}


pk::Entity
CreateAt(pk::Scene& scene, const Point& position, const pk::Entity parent = {}) {
   const pk::Entity entity = scene.CreateEntity(parent);
   scene.Get<pk::Transform>(entity).Translation = rtm::vector_load3(position.data());
   scene.UpdateWorldTransforms();
   return entity;
}


void
CheckBounds(const std::optional<pk::BoundingBox>& bounds, const Point& min, const Point& max) {
   REQUIRE(bounds);
   CHECK(ToPoint(bounds->min) == min);
   CHECK(ToPoint(bounds->max) == max);
}

}


TEST_CASE("Framing takes in the meshes of every entity and its descendants", "[Editor][Framing]") {
   pk::Scene scene(1);
   const pk::Entity model = CreateAt(scene, {100.0f, 0.0f, 0.0f});
   const pk::Entity node = CreateAt(scene, {0.0f, 0.0f, 0.0f}, model);
   const pk::Entity mesh = CreateAt(scene, {0.0f, 0.0f, 0.0f}, node);
   const pk::Entity other = CreateAt(scene, {0.0f, 0.0f, 0.0f});
   const std::unordered_map<pk::Entity, pk::BoundingBox> meshes = {
      {mesh, MakeBox({1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f})},
      {other, MakeBox({-1.0f, 3.0f, -1.0f}, {0.0f, 9.0f, 0.0f})},
   };
   const auto getMeshBounds = [&](const pk::Entity entity) {
      const auto found = meshes.find(entity);
      return found != meshes.end() ? std::optional(found->second) : std::nullopt;
   };

   // Where the model's own entity is does not matter, as it draws nothing there.
   CheckBounds(pk::ComputeFramingBounds(scene, std::vector{model}, getMeshBounds), {1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f});
   CheckBounds(pk::ComputeFramingBounds(scene, std::vector{model, other}, getMeshBounds), {-1.0f, 2.0f, -1.0f}, {4.0f, 9.0f, 6.0f});
   CHECK_FALSE(pk::ComputeFramingBounds(scene, {}, getMeshBounds));
}


TEST_CASE("Framing entities without meshes takes in a box around each", "[Editor][Framing]") {
   pk::Scene scene(1);
   const pk::Entity group = CreateAt(scene, {10.0f, 0.0f, 0.0f});
   CreateAt(scene, {5.0f, 2.0f, 0.0f}, group);
   const pk::Entity mesh = CreateAt(scene, {0.0f, 0.0f, 0.0f});
   const auto getMeshBounds = [&](const pk::Entity entity) {
      return entity == mesh ? std::optional(MakeBox({-9.0f, 0.0f, 0.0f}, {-8.0f, 1.0f, 1.0f})) : std::nullopt;
   };

   CheckBounds(pk::ComputeFramingBounds(scene, std::vector{group}, getMeshBounds), {9.5f, -0.5f, -0.5f}, {15.5f, 2.5f, 0.5f});
   // With something that has a mesh, both are in view.
   CheckBounds(pk::ComputeFramingBounds(scene, std::vector{group, mesh}, getMeshBounds), {-9.0f, -0.5f, -0.5f}, {15.5f, 2.5f, 1.0f});
}


TEST_CASE("Focusing the camera keeps its direction and its flying speed", "[Editor][Framing]") {
   pk::EditorCamera camera;
   camera.FrameSphere(rtm::vector_zero(), 100.0f);
   const Point forward = ToPoint(camera.GetForward());
   // How far it flies in a second.
   const auto fly = [](pk::EditorCamera flying) {
      const rtm::vector4f before = flying.GetPosition();
      flying.Update({.isFlying = true, .moveForward = 1.0f, .deltaTime = 1.0f});
      return static_cast<float>(rtm::vector_distance3(before, flying.GetPosition()));
   };
   const float speed = fly(camera);

   const rtm::vector4f center = rtm::vector_set(3.0f, 4.0f, 5.0f);
   camera.FocusSphere(center, 0.5f);
   CHECK(ToPoint(camera.GetForward()) == forward);
   CHECK(fly(camera) == Catch::Approx(speed).epsilon(1e-3));
   // The sphere is in the middle of the view, and just fits its height.
   const rtm::vector4f toCenter = rtm::vector_sub(center, camera.GetPosition());
   const float distance = rtm::vector_length3(toCenter);
   CHECK(static_cast<float>(rtm::vector_dot3(toCenter, camera.GetForward())) == Catch::Approx(distance));
   const float angularSize = 2.0f * std::asin(0.5f / distance);
   CHECK(angularSize < camera.GetVerticalFov());
   CHECK(angularSize > 0.8f * camera.GetVerticalFov());

   // Framing a scene does set the speed.
   camera.FrameSphere(center, 0.5f);
   CHECK(fly(camera) < 0.1f * speed);
}
