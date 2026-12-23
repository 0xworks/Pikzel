#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <cmath>
#include <numbers>
#include <optional>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

// A character with the default controller, its feet at position.
pk::Entity
AddCharacter(PhysicsFixture& fixture, const rtm::vector4f position) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Get<pk::Transform>(entity).Translation = position;
   fixture.scene.Add<pk::CharacterController>(entity);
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

}


TEST_CASE("A character falls to the ground and stands on it", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 2.0f, 0.0f));

   fixture.Simulate(0.3f);
   CHECK_FALSE(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   CHECK(GetY(fixture, character) < 2.0f);

   fixture.Simulate(2.0f);
   CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A character standing still stays where it is", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(1.0f, 0.0f, 2.0f));
   fixture.Simulate(2.0f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_z(fixture.GetPosition(character)), WithinAbs(2.0f, 1e-4f));
}


TEST_CASE("A character is stopped by a wall", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // The wall's face is at x = 2.
   fixture.AddBox(rtm::vector_set(2.5f, 1.5f, 0.0f), rtm::vector_set(0.5f, 1.5f, 5.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   Walk(fixture, character, rtm::vector_set(3.0f, 0.0f, 0.0f), 2.0f);
   // The capsule's side rests against the wall.
   CHECK_THAT(GetX(fixture, character), WithinAbs(2.0f - 0.3f, 0.02f));

   SECTION("and slides along it when walking into it at an angle") {
      const float z = rtm::vector_get_z(fixture.GetPosition(character));
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 2.0f), 1.0f);
      CHECK_THAT(GetX(fixture, character), WithinAbs(2.0f - 0.3f, 0.02f));
      CHECK_THAT(rtm::vector_get_z(fixture.GetPosition(character)), WithinAbs(z + 2.0f, 0.1f));
   }
}


TEST_CASE("A character walks up steps no taller than its step height", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   SECTION("A low step is climbed") {
      // 0.2 m high, starting at x = 1.
      fixture.AddBox(rtm::vector_set(3.0f, 0.1f, 0.0f), rtm::vector_set(2.0f, 0.1f, 5.0f));
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 1.5f);
      fixture.Simulate(1.0f);
      CHECK(GetX(fixture, character) > 2.5f);
      CHECK_THAT(GetY(fixture, character), WithinAbs(0.2f, 0.02f));
      CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   }

   SECTION("A tall step blocks") {
      // 0.6 m high, starting at x = 1.
      fixture.AddBox(rtm::vector_set(3.0f, 0.3f, 0.0f), rtm::vector_set(2.0f, 0.3f, 5.0f));
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 1.5f);
      CHECK(GetX(fixture, character) < 1.0f);
      CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.02f));
   }
}


TEST_CASE("A character walks up gentle slopes but not steep ones", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   // A ramp rising along +X, its lower edge sunk into the ground near x = 1.
   const auto addRamp = [&](const float angle) {
      const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), angle);
      const rtm::vector4f along = rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f), rotation);
      const rtm::vector4f up = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 1.0f, 0.0f), rotation);
      // The middle of the ramp's top face is 5 m along it from (1, 0, 0); the box's centre is half
      // its thickness below that.
      const rtm::vector4f centre = rtm::vector_sub(rtm::vector_add(rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_mul(along, 5.0f)), rtm::vector_mul(up, 0.5f));
      fixture.AddBox(centre, rtm::vector_set(5.0f, 0.5f, 5.0f), rotation);
   };

   SECTION("30 degrees is walked up") {
      addRamp(std::numbers::pi_v<float> / 6.0f);
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 2.0f);
      // Three metres along the slope from its foot is 3 tan(30) = 1.73 m up.
      CHECK(GetX(fixture, character) > 3.5f);
      CHECK_THAT(GetY(fixture, character), WithinAbs((GetX(fixture, character) - 1.0f) * std::tan(std::numbers::pi_v<float> / 6.0f), 0.1f));
      CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   }

   SECTION("70 degrees is a wall") {
      addRamp(70.0f * std::numbers::pi_v<float> / 180.0f);
      Walk(fixture, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 2.0f);
      CHECK(GetY(fixture, character) < 0.5f);
   }
}


TEST_CASE("A character pushes dynamic bodies it walks into, up to its MaxPushForce", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   REQUIRE(fixture.scene.Get<pk::CharacterController>(character).MaxPushForce == 1500.0f);

   SECTION("A light crate is shoved along at walking speed") {
      // 0.5 m across: 125 kg, held back by 740 N of friction with the floor.
      const pk::Entity crate = fixture.AddDynamicBox(rtm::vector_set(1.5f, 0.25f, 0.0f), 0.25f);
      fixture.Simulate(0.5f);
      Walk(fixture, character, rtm::vector_set(1.5f, 0.0f, 0.0f), 3.0f);
      CHECK(GetX(fixture, crate) > 4.0f);
      // The character is still behind the crate.
      CHECK(GetX(fixture, character) < GetX(fixture, crate));
   }

   SECTION("A heavy one does not move, and stops the character") {
      // 1 m across: a tonne, held back by 5,900 N of friction.
      const pk::Entity cube = fixture.AddDynamicBox(rtm::vector_set(1.5f, 0.5f, 0.0f), 0.5f);
      fixture.Simulate(0.5f);
      Walk(fixture, character, rtm::vector_set(1.5f, 0.0f, 0.0f), 3.0f);
      CHECK_THAT(GetX(fixture, cube), WithinAbs(1.5f, 0.02f));
      // Against its face: 1.0 = 1.5 - 0.5, less the capsule's radius of 0.3.
      CHECK_THAT(GetX(fixture, character), WithinAbs(0.7f, 0.02f));
      CHECK_THAT(fixture.scene.Get<pk::CharacterController>(character).GroundVelocity.x, WithinAbs(0.0f, 0.05f));

      SECTION("unless the character is strong enough") {
         fixture.scene.Get<pk::CharacterController>(character).MaxPushForce = 20000.0f;
         Walk(fixture, character, rtm::vector_set(1.5f, 0.0f, 0.0f), 2.0f);
         CHECK(GetX(fixture, cube) > 3.0f);
      }
   }
}


TEST_CASE("A door held by a motor resists a character pushing with less torque", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // A door 1.2 m wide and 2 m tall, across the character's path at z = 2, hinged at x = 0. The
   // character walks into it 0.9 m from the hinge, where its 1,500 N turn the door with 1,350 N m.
   const pk::Entity door = fixture.AddBox(rtm::vector_set(0.6f, 1.05f, 2.0f), rtm::vector_set(0.6f, 1.0f, 0.05f));
   fixture.scene.Add<pk::RigidBody>(door);
   fixture.scene.Add<pk::HingeJoint>(door, pk::HingeJoint{.Anchor = rtm::vector_set(-0.6f, 0.0f, 0.0f), .IsMotorEnabled = true, .MotorSpeed = 0.0f});
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.9f, 0.0f, 0.0f));

   const auto pushDoor = [&](const float maxMotorTorque) {
      fixture.scene.Get<pk::HingeJoint>(door).MaxMotorTorque = maxMotorTorque;
      fixture.Simulate(0.5f);
      Walk(fixture, character, rtm::vector_set(0.0f, 0.0f, 1.5f), 3.0f);
      return std::abs(fixture.scene.Get<pk::HingeJoint>(door).CurrentAngle);
   };

   SECTION("A motor of 3,000 N m holds it shut") {
      // More than the push's 1,350 N m, with a margin: see "Pushing" in docs/Physics.md for why
      // a motor only just stronger yields, slowly.
      CHECK(pushDoor(3000.0f) < 0.01f);
      // The character is stopped against it: 1.95 = 2.0 - 0.05, less the radius.
      CHECK_THAT(rtm::vector_get_z(fixture.GetPosition(character)), WithinAbs(1.65f, 0.03f));
   }

   SECTION("A motor of 1,000 N m gives way") {
      CHECK(pushDoor(1000.0f) > 0.5f);
   }
}


TEST_CASE("A character stands on a ledge with its centre past the edge", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // A ledge 1 m high, its edge at x = 0.
   fixture.AddBox(rtm::vector_set(-2.0f, 0.5f, 0.0f), rtm::vector_set(2.0f, 0.5f, 2.0f));
   // Centred 0.15 m past the edge: the central ray misses, but the skirt, at the capsule's radius
   // (0.3 m), finds the ledge.
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.15f, 1.0f, 0.0f));
   fixture.Simulate(2.0f);
   CHECK_THAT(GetY(fixture, character), WithinAbs(1.0f, 0.02f));
   CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);

   SECTION("and falls once its centre is further out than its radius") {
      Walk(fixture, character, rtm::vector_set(1.0f, 0.0f, 0.0f), 0.5f);
      fixture.Simulate(1.0f);
      CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.02f));
   }
}


TEST_CASE("A character given an upward speed jumps and lands", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   pk::CharacterController& controller = fixture.scene.Get<pk::CharacterController>(character);
   controller.VerticalSpeed = 4.5f;
   float highest = 0.0f;
   for (int frame = 0; frame < 120; ++frame) {
      fixture.physics.Update(fixture.scene, FrameTime);
      highest = std::max(highest, GetY(fixture, character));
   }
   // v^2 / 2g = 1.03 m, less about v dt / 2 = 4 cm, because each frame applies gravity to the
   // speed before moving by it (semi-implicit Euler integration).
   const float expected = 4.5f * 4.5f / (2.0f * pk::PhysicsWorld::Gravity) - 0.5f * 4.5f * FrameTime;
   CHECK_THAT(highest, WithinAbs(expected, 0.02f));
   CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A character hitting a ceiling stops rising", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   // The ceiling's underside is at y = 2.2, 0.4 m above the character's head.
   fixture.AddBox(rtm::vector_set(0.0f, 2.7f, 0.0f), rtm::vector_set(5.0f, 0.5f, 5.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   fixture.scene.Get<pk::CharacterController>(character).VerticalSpeed = 6.0f;
   float highest = 0.0f;
   for (int frame = 0; frame < 60; ++frame) {
      fixture.physics.Update(fixture.scene, FrameTime);
      highest = std::max(highest, GetY(fixture, character));
   }
   CHECK(highest < 0.41f);
   CHECK_THAT(GetY(fixture, character), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A character moved while paused is teleported", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   fixture.AddBox(rtm::vector_set(2.5f, 1.5f, 0.0f), rtm::vector_set(0.5f, 1.5f, 5.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);

   // Dragged past the wall in an editor, with the world paused...
   fixture.scene.Get<pk::Transform>(character).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
   fixture.physics.Update(fixture.scene, 0.0f);
   // ...and still there when it resumes.
   fixture.Simulate(0.5f);
   CHECK_THAT(GetX(fixture, character), WithinAbs(5.0f, 1e-4f));
}


TEST_CASE("A character's ground probe can be inspected", "[physics][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(1.0f, 0.0f, 0.0f));

   // Not before it has moved.
   fixture.physics.Update(fixture.scene, FrameTime);
   CHECK_FALSE(fixture.physics.InspectGroundProbe(character));

   fixture.Simulate(1.0f);
   const std::optional<pk::CharacterGroundProbe> probe = fixture.physics.InspectGroundProbe(character);
   REQUIRE(probe);
   // Standing at rest, the ray hits the ground where the spring wants it: under the feet.
   const pk::CharacterCapsule capsule = pk::GetCharacterCapsule(fixture.scene.Get<pk::CharacterController>(character));
   CHECK_THAT(rtm::vector_get_x(probe->origin), WithinAbs(1.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(probe->origin), WithinAbs(capsule.lowerCenter, 0.01f));
   CHECK_THAT(rtm::vector_get_y(probe->rest), WithinAbs(0.0f, 0.01f));
   REQUIRE(probe->hit);
   CHECK_THAT(rtm::vector_get_y(*probe->hit), WithinAbs(0.0f, 1e-3f));
   CHECK(rtm::vector_get_y(probe->end) < 0.0f);
   CHECK(probe->isWalkable);

   SECTION("It is kept while paused") {
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK(fixture.physics.InspectGroundProbe(character));
   }

   SECTION("It is dropped when the character is teleported") {
      fixture.scene.Get<pk::Transform>(character).Translation = rtm::vector_set(5.0f, 0.0f, 0.0f);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_FALSE(fixture.physics.InspectGroundProbe(character));
   }
}


TEST_CASE("A suspended character is put back moving as its Transform was", "[physics][character]") {
   // A move such as a step up suspends the controller and moves the character by root motion,
   // then puts it back. Gameplay reads GroundVelocity to carry on from there.
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.Simulate(0.5f);
   Walk(fixture, character, rtm::vector_set(1.0f, 0.0f, 0.0f), 0.5f);
   const pk::CharacterController& controller = fixture.scene.Get<pk::CharacterController>(character);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(1.0f, 0.01f));

   fixture.physics.SetCharacterSuspended(character, true);
   Walk(fixture, character, rtm::vector_set(4.0f, 1.0f, 0.0f), 0.3f);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(4.0f, 0.01f));
   CHECK_THAT(controller.GroundVelocity.y, WithinAbs(1.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(4.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_y(fixture.physics.GetLinearVelocity(character)), WithinAbs(1.0f, 0.01f));

   // Put back with its Transform on the ground, the first frame reports the move's speed across
   // the ground, not the speed it had before it was suspended.
   pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
   transform.Translation = rtm::vector_set(GetX(fixture, character), 0.0f, 0.0f);
   fixture.physics.SetCharacterSuspended(character, false);
   Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), FrameTime);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(4.0f, 0.01f));
   CHECK_THAT(controller.GroundVelocity.y, WithinAbs(0.0f, 0.01f));

   Walk(fixture, character, rtm::vector_set(4.0f, 0.0f, 0.0f), FrameTime);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(4.0f, 0.01f));
}


TEST_CASE("A character's velocity in the world includes the ground's", "[physics][character]") {
   // A kinematic character is not carried by a platform. Standing still on one that slides away, it
   // moves backwards over it, but not in the world.
   PhysicsFixture fixture;
   const pk::Entity platform = fixture.AddBox(rtm::vector_set(0.0f, -0.1f, 0.0f), rtm::vector_set(3.0f, 0.1f, 3.0f));
   fixture.scene.Add<pk::RigidBody>(platform, pk::RigidBody{.Type = pk::BodyType::Kinematic});
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   CHECK(rtm::vector_length3(fixture.physics.GetLinearVelocity(character)) == 0.0f);
   fixture.Simulate(0.5f);
   const pk::CharacterController& controller = fixture.scene.Get<pk::CharacterController>(character);

   const auto walkOnPlatform = [&](const float speed) {
      for (int frame = 0; frame < 30; ++frame) {
         pk::Transform& transform = fixture.scene.Get<pk::Transform>(platform);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(FrameTime, 0.0f, 0.0f));
         Walk(fixture, character, rtm::vector_set(speed, 0.0f, 0.0f), 0.5f * FrameTime);
      }
   };
   walkOnPlatform(0.0f);
   REQUIRE(controller.IsGrounded);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(-1.0f, 0.05f));
   CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(0.0f, 0.01f));

   walkOnPlatform(3.0f);
   CHECK_THAT(controller.GroundVelocity.x, WithinAbs(2.0f, 0.05f));
   CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(character)), WithinAbs(3.0f, 0.01f));

   fixture.physics.Teleport(fixture.scene, character, rtm::vector_zero());
   CHECK(rtm::vector_length3(fixture.physics.GetLinearVelocity(character)) == 0.0f);
}
