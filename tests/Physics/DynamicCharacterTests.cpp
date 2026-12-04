#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <algorithm>
#include <optional>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

// A character with dynamic movement and otherwise default settings, its feet at position.
pk::Entity
AddDynamicCharacter(PhysicsFixture& fixture, const rtm::vector4f position) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Get<pk::Transform>(entity).Translation = position;
   fixture.scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Movement = pk::CharacterMovement::Dynamic});
   return entity;
}


// Moves the character's Transform by velocity each frame, as root motion or a gameplay system
// would, and lets physics resolve it, for seconds.
void
Walk(PhysicsFixture& fixture, const pk::Entity character, const rtm::vector4f velocity, const float seconds) {
   for (float time = 0.0f; time < seconds; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_mul(velocity, FrameTime));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
}


float
GetX(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_x(fixture.GetPosition(entity));
}


float
GetY(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_y(fixture.GetPosition(entity));
}


const pk::CharacterController&
GetController(const PhysicsFixture& fixture, const pk::Entity entity) {
   return fixture.scene.Get<pk::CharacterController>(entity);
}

}


TEST_CASE("A dynamic character falls to the ground and stands on it", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_set(0.0f, 2.0f, 0.0f));

   fixture.Simulate(0.3f);
   CHECK_FALSE(GetController(fixture, character).IsGrounded);
   CHECK(GetY(fixture, character) < 2.0f);

   fixture.Simulate(2.0f);
   CHECK(GetController(fixture, character).IsGrounded);
   // The pogo is a constraint, not a plain spring, so gravity does not sink the character into the
   // ground.
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A dynamic character standing still stays where it is", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_set(1.0f, 0.0f, 2.0f));
   fixture.Simulate(2.0f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(1.0f, 1e-3f));
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_z(fixture.GetPosition(character)), WithinAbs(2.0f, 1e-3f));
}


TEST_CASE("A dynamic character walks at the speed it is moved at", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   SECTION("at a run") {
      Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), 2.0f);
      // It takes a moment to get up to speed, and so ends a little behind.
      CHECK_THAT(GetX(fixture, character), WithinAbs(8.0f, 0.4f));
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(4.0f, 0.05f));
   }

   SECTION("at a slow walk") {
      Walk(fixture, character, rtm::vector_set(0.5f, 0.0f, 0.0f), 2.0f);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(0.5f, 0.02f));
   }

   SECTION("and stops when no longer moved") {
      Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), 1.0f);
      const float x = GetX(fixture, character);
      fixture.Simulate(1.0f);
      CHECK(GetX(fixture, character) - x < 0.6f);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(0.0f, 1e-3f));
   }
}


TEST_CASE("A dynamic character is stopped by a wall", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // The wall's face is at x = 2.
   fixture.AddBox(rtm::vector_set(2.5f, 1.5f, 0.0f), rtm::vector_set(0.5f, 1.5f, 5.0f));
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   Walk(fixture, character, rtm::vector_set(3.0f, 0.0f, 0.0f), 2.0f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(2.0f - 0.3f, 0.02f));
}


TEST_CASE("A dynamic character walks up steps no taller than its step height", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   SECTION("A low step is climbed") {
      fixture.AddBox(rtm::vector_set(3.0f, 0.1f, 0.0f), rtm::vector_set(2.0f, 0.1f, 5.0f));
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 1.5f);
      fixture.Simulate(1.0f);
      CHECK(GetX(fixture, character) > 2.5f);
      CHECK_THAT(GetY(fixture, character), WithinAbs(0.2f, 0.02f));
      CHECK(GetController(fixture, character).IsGrounded);
   }

   SECTION("A tall step blocks") {
      fixture.AddBox(rtm::vector_set(3.0f, 0.3f, 0.0f), rtm::vector_set(2.0f, 0.3f, 5.0f));
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 1.5f);
      CHECK(GetX(fixture, character) < 1.0f);
      CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.02f));
   }
}


TEST_CASE("A dynamic character stands on a ledge with its centre past the edge", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // A ledge 1 m high, its edge at x = 0.
   fixture.AddBox(rtm::vector_set(-2.0f, 0.5f, 0.0f), rtm::vector_set(2.0f, 0.5f, 2.0f));
   // Centred 0.15 m past the edge: the central ray misses, but the skirt, at the capsule's radius
   // (0.3 m), finds the ledge.
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_set(0.15f, 1.0f, 0.0f));
   fixture.Simulate(2.0f);
   CHECK_THAT(GetY(fixture, character), WithinAbs(1.0f, 0.02f));
   CHECK(GetController(fixture, character).IsGrounded);
}


TEST_CASE("A dynamic character given an upward speed jumps and lands", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);
   REQUIRE(GetController(fixture, character).IsGrounded);

   // As PlayerCharacter does.
   fixture.scene.Get<pk::CharacterController>(character).VerticalSpeed = 4.5f;
   float highest = 0.0f;
   for (int frame = 0; frame < 120; ++frame) {
      fixture.physics.Update(fixture.scene, FrameTime);
      highest = std::max(highest, GetY(fixture, character));
   }
   // v^2 / 2g = 1.03 m, less a little for gravity being applied at the start of each step.
   CHECK_THAT(highest, WithinAbs(4.5f * 4.5f / (2.0f * pk::PhysicsWorld::Gravity), 0.06f));
   CHECK(GetController(fixture, character).IsGrounded);
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A dynamic character is knocked aside and recovers", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   // 8 m/s sideways, for an 80 kg character.
   fixture.physics.ApplyImpulse(character, rtm::vector_set(0.0f, 0.0f, 640.0f));
   fixture.Simulate(2.0f);
   // Friction wears the speed away rather than the character stopping dead.
   const float z = rtm::vector_get_z(fixture.GetPosition(character));
   CHECK(z > 0.5f);
   CHECK(z < 3.0f);
   CHECK_THAT(rtm::vector_get_z(fixture.physics.GetLinearVelocity(character)), WithinAbs(0.0f, 1e-3f));
   CHECK(GetController(fixture, character).IsGrounded);
}


TEST_CASE("A dynamic character is a body other things collide with", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());

   SECTION("A crate dropped on it lands on its head") {
      const pk::Entity crate = fixture.AddDynamicBox(rtm::vector_set(0.0f, 3.0f, 0.0f), 0.2f);
      fixture.Simulate(1.0f);
      CHECK(GetY(fixture, crate) > 1.8f);
   }

   SECTION("Queries find it") {
      fixture.Simulate(0.5f);
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(-2.0f, 1.0f, 0.0f), rtm::vector_set(1.0f, 0.0f, 0.0f), 5.0f);
      REQUIRE(hit);
      CHECK(hit->entity == character);
   }
}


TEST_CASE("A dynamic character rides a moving platform", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // A kinematic platform, its top at y = 0.5.
   const pk::Entity platform = fixture.AddBox(rtm::vector_set(0.0f, 0.4f, 0.0f), rtm::vector_set(1.5f, 0.1f, 1.5f));
   fixture.scene.Add<pk::RigidBody>(platform, pk::RigidBody{.Type = pk::BodyType::Kinematic});
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_set(0.0f, 0.5f, 0.0f));
   fixture.Simulate(0.5f);
   REQUIRE_THAT(GetY(fixture, character), WithinAbs(0.5f, 0.02f));

   // The platform slides 2 m along +X over 2 s; the character is not moved by gameplay at all.
   for (float time = 0.0f; time < 2.0f; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(platform);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(FrameTime, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
   CHECK_THAT(GetX(fixture, character), WithinAbs(GetX(fixture, platform), 0.1f));
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.5f, 0.02f));
   // Carried, but not walking: over the platform, it is standing still.
   CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(1.0f, 0.05f));
   CHECK(rtm::vector_length3(rtm::vector_load3(&GetController(fixture, character).GroundVelocity)) < 0.05f);
}


TEST_CASE("A dynamic character moved while paused is teleported", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   fixture.AddBox(rtm::vector_set(2.5f, 1.5f, 0.0f), rtm::vector_set(0.5f, 1.5f, 5.0f));
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   fixture.scene.Get<pk::Transform>(character).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
   fixture.physics.Update(fixture.scene, 0.0f);
   fixture.Simulate(0.5f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(5.0f, 1e-3f));
   CHECK_FALSE(fixture.physics.InspectGroundProbe(character) == std::nullopt);
}


TEST_CASE("A character can change its movement while the world runs", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);
   CHECK(fixture.physics.HasBody(character));

   fixture.scene.Get<pk::CharacterController>(character).Movement = pk::CharacterMovement::Kinematic;
   fixture.Simulate(0.5f);
   // A kinematic character is not a body.
   CHECK_FALSE(fixture.physics.HasBody(character));
   Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 0.5f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(1.0f, 0.02f));

   fixture.scene.Get<pk::CharacterController>(character).Movement = pk::CharacterMovement::Dynamic;
   fixture.Simulate(0.5f);
   CHECK(fixture.physics.HasBody(character));
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A suspended dynamic character is put back moving as its Transform was", "[physics][character][dynamic]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddDynamicCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);
   Walk(fixture, character, rtm::vector_set(1.0f, 0.0f, 0.0f), 1.0f);

   fixture.physics.SetCharacterSuspended(character, true);
   Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), 0.3f);
   CHECK_THAT(GetController(fixture, character).GroundVelocity.x, WithinAbs(4.0f, 0.01f));

   // Its body is built again already moving, rather than at rest, and keeps up with the move.
   fixture.physics.SetCharacterSuspended(character, false);
   Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), FrameTime);
   CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(4.0f, 0.05f));
   CHECK_THAT(GetController(fixture, character).GroundVelocity.x, WithinAbs(4.0f, 0.05f));
   Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), 0.1f);
   CHECK_THAT(GetController(fixture, character).GroundVelocity.x, WithinAbs(4.0f, 0.05f));
}
