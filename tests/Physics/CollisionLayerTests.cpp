#include "Pikzel/Physics/CollisionLayers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;
const rtm::vector4f s_Down = rtm::vector_set(0.0f, -1.0f, 0.0f);


pk::Entity AddBoxOnLayer(PhysicsFixture& fixture, const rtm::vector4f position, const rtm::vector4f halfExtents, const uint32_t layer) {
   const pk::Entity entity = fixture.AddBox(position, halfExtents);
   fixture.scene.Get<pk::Collider>(entity).Layer = layer;
   return entity;
}


pk::Entity AddCharacter(PhysicsFixture& fixture, const rtm::vector4f position, const pk::CharacterMovement movement) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Get<pk::Transform>(entity).Translation = position;
   fixture.scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Movement = movement});
   return entity;
}


void Walk(PhysicsFixture& fixture, const pk::Entity character, const rtm::vector4f velocity, const float seconds) {
   for (float time = 0.0f; time < seconds; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_mul(velocity, FrameTime));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
}

}


TEST_CASE("The default collision layers", "[physics][layers]") {
   using namespace pk::CollisionLayer;
   const pk::CollisionLayers layers = pk::CollisionLayers::MakeDefault();
   REQUIRE(layers.GetLayerCount() == 6);
   CHECK(layers.GetName(Player) == "Player");
   CHECK(layers.Find("Trigger") == Trigger);
   CHECK_FALSE(layers.Find("Nothing"));

   CHECK(layers.DoCollide(Default, Default));
   CHECK(layers.DoCollide(Player, Static));
   CHECK_FALSE(layers.DoCollide(Debris, Player));
   CHECK_FALSE(layers.DoCollide(Character, Debris));
   CHECK(layers.DoCollide(Trigger, Player));
   CHECK_FALSE(layers.DoCollide(Trigger, Static));
}


TEST_CASE("Collision layers stay symmetric, and missing layers act as Default", "[physics][layers]") {
   pk::CollisionLayers layers = pk::CollisionLayers::MakeDefault();
   layers.SetCollides(0, 2, false);
   CHECK_FALSE(layers.DoCollide(2, 0));
   CHECK((layers.GetCollisionMask(0) & pk::LayerMask(2)) == 0);

   // Layer 20 does not exist: it collides as Default does.
   CHECK(layers.Resolve(20) == 0);
   CHECK(layers.GetCollisionMask(20) == layers.GetCollisionMask(0));

   const std::optional<uint32_t> added = layers.AddLayer("Water");
   REQUIRE(added == 6u);
   CHECK(layers.DoCollide(6, 1));
   layers.RemoveLastLayer();
   CHECK(layers.GetLayerCount() == 6);
   CHECK(layers.names == pk::CollisionLayers::MakeDefault().names);
   // No layer still collides with the removed one.
   for (uint32_t layer = 0; layer < pk::MaxCollisionLayers; ++layer) {
      CHECK((layers.collisionMasks[layer] & pk::LayerMask(6)) == 0);
   }
}


TEST_CASE("Bodies on layers that do not collide pass through each other", "[physics][layers]") {
   using namespace pk::CollisionLayer;
   PhysicsFixture fixture;
   fixture.AddGround();
   // A platform on the Player layer, which Debris does not collide with, and one on Default.
   AddBoxOnLayer(fixture, rtm::vector_set(-2.0f, 2.0f, 0.0f), rtm::vector_set(1.0f, 0.1f, 1.0f), Player);
   AddBoxOnLayer(fixture, rtm::vector_set(2.0f, 2.0f, 0.0f), rtm::vector_set(1.0f, 0.1f, 1.0f), Default);
   const pk::Entity throughPlayer = fixture.AddDynamicBox(rtm::vector_set(-2.0f, 4.0f, 0.0f), 0.25f);
   const pk::Entity onDefault = fixture.AddDynamicBox(rtm::vector_set(2.0f, 4.0f, 0.0f), 0.25f);
   fixture.scene.Get<pk::Collider>(throughPlayer).Layer = Debris;
   fixture.scene.Get<pk::Collider>(onDefault).Layer = Debris;

   fixture.Simulate(3.0f);
   // Through the Player platform, onto the ground (Debris collides with Default).
   CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(throughPlayer)), WithinAbs(0.25f, 0.02f));
   CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(onDefault)), WithinAbs(2.35f, 0.02f));
}


TEST_CASE("Changing the collision layers takes effect while the simulation runs", "[physics][layers]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 2.0f, 0.0f));
   fixture.Simulate(2.0f);
   REQUIRE_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(0.5f, 0.02f));

   pk::CollisionLayers layers = pk::CollisionLayers::MakeDefault();
   layers.SetCollides(pk::CollisionLayer::Default, pk::CollisionLayer::Default, false);
   fixture.physics.SetCollisionLayers(layers);
   fixture.Simulate(1.0f);
   CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < -1.0f);
}


TEST_CASE("Characters walk through what their layer does not collide with", "[physics][layers][character]") {
   using namespace pk::CollisionLayer;
   const pk::CharacterMovement movement = GENERATE(pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic);
   PhysicsFixture fixture;
   fixture.AddGround();
   // A wall of Debris, and a solid wall beyond it.
   AddBoxOnLayer(fixture, rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(0.1f, 1.0f, 2.0f), Debris);
   AddBoxOnLayer(fixture, rtm::vector_set(5.0f, 1.0f, 0.0f), rtm::vector_set(0.1f, 1.0f, 2.0f), Static);
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 0.0f, 0.0f), movement);
   fixture.Simulate(0.5f);

   Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 4.0f);
   const float x = rtm::vector_get_x(fixture.GetPosition(character));
   // Past the debris, stopped by the solid wall, a radius short of it.
   CHECK(x > 2.5f);
   CHECK(x < 4.95f);
}


TEST_CASE("Characters find no ground on layers they do not collide with", "[physics][layers][character]") {
   const pk::CharacterMovement movement = GENERATE(pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic);
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   fixture.scene.Get<pk::Collider>(ground).Layer = pk::CollisionLayer::Debris;
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 0.5f, 0.0f), movement);
   fixture.Simulate(1.0f);
   CHECK(rtm::vector_get_y(fixture.GetPosition(character)) < -1.0f);
}


TEST_CASE("Queries hit only the layers in their mask", "[physics][layers][query]") {
   using namespace pk::CollisionLayer;
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   const pk::Entity debris = AddBoxOnLayer(fixture, rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f), Debris);
   fixture.physics.Update(fixture.scene, 0.0f);
   const rtm::vector4f above = rtm::vector_set(0.0f, 5.0f, 0.0f);

   SECTION("Every layer by default") {
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(above, s_Down, 10.0f);
      REQUIRE(hit);
      CHECK(hit->entity == debris);
   }

   SECTION("A ray") {
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(above, s_Down, 10.0f, {}, pk::AllCollisionLayers & ~pk::LayerMask(Debris));
      REQUIRE(hit);
      CHECK(hit->entity == ground);
      const std::optional<pk::PhysicsHit> onlyDebris = fixture.physics.CastRay(above, s_Down, 10.0f, {}, pk::LayerMask(Debris));
      REQUIRE(onlyDebris);
      CHECK(onlyDebris->entity == debris);
      CHECK_FALSE(fixture.physics.CastRay(above, s_Down, 10.0f, {}, pk::LayerMask(Player)));
   }

   SECTION("A sphere cast") {
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastSphere(above, 0.2f, s_Down, 10.0f, {}, pk::LayerMask(Default));
      REQUIRE(hit);
      CHECK(hit->entity == ground);
   }

   SECTION("An overlap") {
      const rtm::vector4f centre = rtm::vector_set(0.0f, 0.25f, 0.0f);
      CHECK(fixture.physics.OverlapSphere(centre, 0.5f).size() == 2);
      const std::vector<pk::Entity> found = fixture.physics.OverlapSphere(centre, 0.5f, pk::LayerMask(Debris));
      REQUIRE(found.size() == 1);
      CHECK(found[0] == debris);
   }
}


TEST_CASE("Queries pass through sensors, and so do characters", "[physics][layers][query]") {
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   const pk::Entity sensor = fixture.AddBox(rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.scene.Get<pk::Collider>(sensor).IsSensor = true;
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(-2.0f, 0.0f, 0.0f), pk::CharacterMovement::Kinematic);
   fixture.physics.Update(fixture.scene, 0.0f);

   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 10.0f);
   REQUIRE(hit);
   CHECK(hit->entity == ground);
   CHECK_FALSE(std::ranges::contains(fixture.physics.OverlapSphere(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.3f), sensor));

   Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 2.0f);
   CHECK(rtm::vector_get_x(fixture.GetPosition(character)) > 1.5f);
}
