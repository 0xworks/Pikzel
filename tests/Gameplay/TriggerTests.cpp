#include "Pikzel/Gameplay/PlayerCharacter.h"
#include "Pikzel/Gameplay/Triggers.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include "GameplayTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;


pk::Entity
AddGround(pk::Scene& scene) {
   const pk::Entity entity = scene.CreateEntity("Ground");
   scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(0.0f, -0.5f, 0.0f);
   scene.Add<pk::Collider>(entity, pk::Collider{.HalfExtents = rtm::vector_set(20.0f, 0.5f, 20.0f)});
   return entity;
}


pk::Entity
AddTrigger(pk::Scene& scene, const char* name, const rtm::vector4f position, const rtm::vector4f halfExtents) {
   const pk::Entity entity = scene.CreateEntity(name);
   scene.Get<pk::Transform>(entity).Translation = position;
   scene.Add<pk::Collider>(entity, pk::Collider{.HalfExtents = halfExtents, .Layer = pk::CollisionLayer::Trigger, .IsSensor = true});
   return entity;
}


// A player character that moves itself, walking forward (-Z, with no camera) while W is held.
pk::Entity
AddPlayer(pk::Scene& scene) {
   const pk::Entity entity = scene.CreateEntity("Player");
   scene.Add<pk::PlayerCharacter>(entity, pk::PlayerCharacter{.WalkSpeed = 2.0f, .Acceleration = 0.0f, .TurnRate = 0.0f});
   scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Layer = pk::CollisionLayer::Player});
   return entity;
}


void
Run(GameplayFixture& fixture, const float seconds, const bool isWalking) {
   for (float time = 0.0f; time < seconds; time += FrameTime) {
      fixture.world.Update(isWalking ? WithKeysDown({pk::Key::W}) : pk::InputFrame{}, FrameTime);
   }
}

}


TEST_CASE("A player walking into a pickup collects it", "[gameplay][triggers]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   AddGround(scene);
   const pk::Entity coin = AddTrigger(scene, "Coin", rtm::vector_set(0.0f, 1.0f, -2.0f), rtm::vector_set(0.3f));
   scene.Add<pk::Pickup>(coin);
   // Something else that is not a player, sitting in a second coin, does not collect it.
   const pk::Entity otherCoin = AddTrigger(scene, "Other Coin", rtm::vector_set(5.0f, 0.5f, 0.0f), rtm::vector_set(0.3f));
   scene.Add<pk::Pickup>(otherCoin);
   const pk::Entity crate = scene.CreateEntity("Crate");
   scene.Get<pk::Transform>(crate).Translation = rtm::vector_set(5.0f, 0.5f, 0.0f);
   scene.Add<pk::Collider>(crate);
   scene.Add<pk::RigidBody>(crate);
   AddPlayer(scene);

   Run(fixture, 0.2f, false);
   CHECK(scene.IsValid(coin));
   Run(fixture, 2.0f, true);
   CHECK_FALSE(scene.IsValid(coin));
   CHECK(scene.IsValid(otherCoin));
}


TEST_CASE("A kill zone respawns characters and destroys everything else", "[gameplay][triggers]") {
   GameplayFixture fixture;
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity respawn = scene.CreateEntity("Respawn");
   scene.Get<pk::Transform>(respawn).Translation = rtm::vector_set(10.0f, 3.0f, 0.0f);
   const pk::Entity zone = AddTrigger(scene, "Pit", rtm::vector_set(0.0f, -5.0f, 0.0f), rtm::vector_set(50.0f, 1.0f, 50.0f));
   scene.Add<pk::KillZone>(zone, pk::KillZone{.Respawn = scene.Get<const pk::Id>(respawn)});
   // A ground for the respawn point only: the player and the crate start over nothing.
   const pk::Entity ledge = scene.CreateEntity("Ledge");
   scene.Get<pk::Transform>(ledge).Translation = rtm::vector_set(10.0f, -0.5f, 0.0f);
   scene.Add<pk::Collider>(ledge, pk::Collider{.HalfExtents = rtm::vector_set(2.0f, 0.5f, 2.0f)});
   const pk::Entity crate = scene.CreateEntity("Crate");
   scene.Add<pk::Collider>(crate);
   scene.Add<pk::RigidBody>(crate);
   const pk::Entity player = AddPlayer(scene);

   Run(fixture, 3.0f, false);
   CHECK_FALSE(scene.IsValid(crate));
   REQUIRE(scene.IsValid(player));
   // Respawned over the ledge, and landed on it.
   const rtm::vector4f position = scene.Get<pk::Transform>(player).Translation;
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(10.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(0.0f, 0.05f));
}
