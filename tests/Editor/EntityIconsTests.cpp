#include "Pikzel/Core/Guid.h"
#include "Pikzel/Renderer/Camera.h"
#include "Pikzel/Scene/Components/AudioEmitter.h"
#include "Pikzel/Scene/Components/AudioListener.h"
#include "Pikzel/Scene/Components/Camera.h"
#include "Pikzel/Scene/Components/Light.h"
#include "Pikzel/Scene/Components/MeshInstance.h"
#include "Pikzel/Scene/Components/SkyLight.h"
#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/EntityIcons.h"
#include "PikzelEd/EntityPicking.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <rtm/matrix4x4f.h>
#include <rtm/vector4f.h>

#include <array>
#include <cstdint>
#include <numbers>
#include <unordered_set>
#include <vector>

namespace pk = Pikzel;

namespace {

// 200 by 100, from the origin looking down -Z. With a field of view of 90 degrees, something as far to
// the side as it is in front is 50 from the middle.
pk::EntityIconView
MakeView() {
   constexpr float fov = 0.5f * std::numbers::pi_v<float>;
   constexpr float nearDistance = 0.1f;
   const rtm::matrix4x4f view = pk::CreateLookAtMatrix(rtm::vector_zero(), rtm::vector_set(0.0f, 0.0f, -1.0f), rtm::vector_set(0.0f, 1.0f, 0.0f));
   return {
      .viewProjection = rtm::matrix_mul(view, pk::CreatePerspectiveMatrix(fov, 2.0f, nearDistance)),
      .verticalFov = fov,
      .nearDistance = nearDistance,
      .width = 200.0f,
      .height = 100.0f,
      .minRadius = 2.0f,
      .maxRadius = 10.0f,
   };
}


pk::Entity
CreateLight(pk::Scene& scene, const std::array<float, 3>& position) {
   const pk::Entity entity = scene.CreateEntity("Light");
   scene.Get<pk::Transform>(entity).Translation = rtm::vector_load3(position.data());
   scene.Add<pk::Light>(entity);
   return entity;
}


std::vector<pk::Entity>
GetEntities(const std::vector<pk::EntityIcon>& icons) {
   std::vector<pk::Entity> entities;
   for (const pk::EntityIcon& icon : icons) {
      entities.push_back(icon.entity);
   }
   return entities;
}

}


TEST_CASE("Entities that draw no mesh have an icon for what they are", "[Editor][Icons]") {
   pk::Scene scene(1);
   const pk::Entity entity = scene.CreateEntity("Entity");
   CHECK_FALSE(pk::GetEntityIconKind(scene, entity));

   // The first in the order of EntityIconKind counts.
   scene.Add<pk::AudioListener>(entity);
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::AudioListener);
   scene.Add<pk::AudioEmitter>(entity);
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::AudioEmitter);
   scene.Add<pk::SkyLight>(entity);
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::SkyLight);
   scene.Add<pk::Light>(entity, pk::Light{.Type = pk::LightType::Directional});
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::DirectionalLight);
   scene.Get<pk::Light>(entity).Type = pk::LightType::Point;
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::PointLight);
   scene.Get<pk::Light>(entity).Type = pk::LightType::Spot;
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::SpotLight);
   scene.Add<pk::Camera>(entity);
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::Camera);
   // It is still found once.
   scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(0.0f, 0.0f, -5.0f);
   CHECK(pk::FindEntityIcons(scene, MakeView()).size() == 1);

   // One with no mesh chosen yet draws nothing.
   scene.Add<pk::MeshInstance>(entity);
   CHECK(pk::GetEntityIconKind(scene, entity) == pk::EntityIconKind::Camera);
   scene.Get<pk::MeshInstance>(entity).Mesh = pk::GenerateGuid();
   CHECK_FALSE(pk::GetEntityIconKind(scene, entity));
   CHECK(pk::FindEntityIcons(scene, MakeView()).empty());
}


TEST_CASE("Icons are where their entities are seen, the furthest first", "[Editor][Icons]") {
   pk::Scene scene(1);
   const pk::Entity close = CreateLight(scene, {-1.0f, 0.5f, -1.0f});
   const pk::Entity distant = CreateLight(scene, {0.0f, 0.0f, -100.0f});
   const pk::Entity middle = CreateLight(scene, {0.0f, 0.0f, -2.5f});
   CreateLight(scene, {0.0f, 0.0f, 5.0f});
   CreateLight(scene, {0.0f, 0.0f, -0.05f});
   CreateLight(scene, {0.0f, 3.0f, -1.0f});
   // Half in view.
   const pk::Entity edge = CreateLight(scene, {2.0f, 0.0f, -1.0f});
   // Where a parent puts it, though world transforms have not been updated.
   const pk::Entity child = CreateLight(scene, {0.0f, 1.0f, 0.0f});
   scene.SetParent(child, middle);

   const std::vector<pk::EntityIcon> icons = pk::FindEntityIcons(scene, MakeView());
   REQUIRE(GetEntities(icons) == std::vector{distant, middle, child, close, edge});
   CHECK(icons[0].center[0] == Catch::Approx(100.0f));
   CHECK(icons[0].center[1] == Catch::Approx(50.0f));
   CHECK(icons[2].center[1] == Catch::Approx(30.0f));
   CHECK(icons[3].center[0] == Catch::Approx(50.0f));
   CHECK(icons[3].center[1] == Catch::Approx(25.0f));
   // Never too small to see or too big to see past, and in proportion to the distance between.
   CHECK(icons[0].radius == 2.0f);
   CHECK(icons[1].radius == Catch::Approx(5.0f));
   CHECK(icons[3].radius == 10.0f);
}


TEST_CASE("A click finds the icon on top, and a box those it touches", "[Editor][Icons]") {
   pk::Scene scene(1);
   // Created out of order, so that it is not the order of creation that decides.
   const pk::Entity front = CreateLight(scene, {0.0f, 0.0f, -2.5f});
   const pk::Entity behind = CreateLight(scene, {0.0f, 0.0f, -3.0f});
   const pk::Entity side = CreateLight(scene, {2.5f, 0.0f, -2.5f});
   const std::vector<pk::EntityIcon> icons = pk::FindEntityIcons(scene, MakeView());
   REQUIRE(icons.size() == 3);

   CHECK(pk::FindIconAt(icons, {100.0f, 50.0f}) == front);
   CHECK(pk::FindIconAt(icons, {154.0f, 50.0f}) == side);
   // In the corner of the square around it.
   CHECK(pk::FindIconAt(icons, {154.5f, 54.5f}).IsNull());
   CHECK(pk::FindIconAt(icons, {125.0f, 50.0f}).IsNull());
   CHECK(pk::FindIconAt({}, {100.0f, 50.0f}).IsNull());

   using Ids = std::unordered_set<uint32_t>;
   const auto collect = [&](const std::array<float, 2>& from, const std::array<float, 2>& to) {
      Ids ids;
      pk::CollectIconIds(icons, from, to, ids);
      return ids;
   };
   // Dragged up and to the left. One hidden behind another icon is in the box all the same.
   CHECK(collect({110.0f, 60.0f}, {90.0f, 40.0f}) == Ids{pk::GetPickId(front), pk::GetPickId(behind)});
   CHECK(collect({153.0f, 0.0f}, {200.0f, 100.0f}) == Ids{pk::GetPickId(side)});
   CHECK(collect({154.5f, 54.5f}, {200.0f, 100.0f}).empty());
   CHECK(collect({110.0f, 0.0f}, {140.0f, 100.0f}).empty());

   // As picks of meshes are, they are turned back into entities.
   CHECK(pk::FindPickedEntities(scene, collect({0.0f, 0.0f}, {200.0f, 100.0f})).size() == 3);
}
