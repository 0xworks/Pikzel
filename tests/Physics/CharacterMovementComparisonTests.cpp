#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>

#include <rtm/vector4f.h>

// The same situations with kinematic and dynamic movement, showing where the two differ (see
// CharacterMovement). Each case runs both, so that the difference is checked, not just each
// behaviour on its own.
namespace pk = Pikzel;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

pk::Entity AddCharacter(PhysicsFixture& fixture, const pk::CharacterMovement movement) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Movement = movement});
   return entity;
}


float GetX(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_x(fixture.GetPosition(entity));
}


float GetY(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_y(fixture.GetPosition(entity));
}


// How far a 1 m ball, thrown at a character standing still at 6 m/s, knocks it.
float KnockedDistance(const pk::CharacterMovement movement) {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, movement);
   const pk::Entity ball = fixture.scene.CreateEntity("Ball");
   fixture.scene.Get<pk::Transform>(ball).Translation = rtm::vector_set(-3.0f, 0.8f, 0.0f);
   // 524 kg: a ball of water.
   fixture.scene.Add<pk::Collider>(ball, pk::Collider{.Shape = pk::ColliderShape::Sphere, .Radius = 0.5f});
   fixture.scene.Add<pk::RigidBody>(ball);
   fixture.Simulate(0.2f);
   fixture.physics.SetLinearVelocity(ball, rtm::vector_set(6.0f, 0.0f, 0.0f));
   fixture.Simulate(2.0f);
   return GetX(fixture, character);
}


// How far a character walking at 3 m/s for 2 s pushes a 1 m cube weighing a tonne.
float PushedDistance(const pk::CharacterMovement movement) {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = AddCharacter(fixture, movement);
   const pk::Entity cube = fixture.AddDynamicBox(rtm::vector_set(1.5f, 0.5f, 0.0f), 0.5f);
   fixture.Simulate(0.5f);
   for (float time = 0.0f; time < 2.0f; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(3.0f * FrameTime, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
   return GetX(fixture, cube) - 1.5f;
}

}


TEST_CASE("Both kinds of character hold up a crate dropped on them", "[physics][character]") {
   // Not a difference: the kinematic character's push (step 4 in KinematicCharacterMover.h) cancels the
   // crate's fall into the capsule every frame, as the dynamic character's contact does.
   for (const pk::CharacterMovement movement : {pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic}) {
      PhysicsFixture fixture;
      fixture.AddGround();
      AddCharacter(fixture, movement);
      const pk::Entity crate = fixture.AddDynamicBox(rtm::vector_set(0.0f, 3.0f, 0.0f), 0.25f);
      fixture.Simulate(2.0f);
      // Resting on the top of the 1.8 m capsule.
      CHECK(GetY(fixture, crate) > 1.95f);
   }
}


TEST_CASE("A kinematic character is immovable; a dynamic one is knocked aside", "[physics][character]") {
   // The kinematic character pushes as if infinitely heavy: the ball bounces off it.
   CHECK(KnockedDistance(pk::CharacterMovement::Kinematic) < 0.1f);
   // The dynamic character's mover joint has only MaxGroundForce to resist with.
   CHECK(KnockedDistance(pk::CharacterMovement::Dynamic) > 0.5f);
}


TEST_CASE("A kinematic character shoves anything; a dynamic one strains against heavy things", "[physics][character]") {
   // The kinematic character moves the tonne at the speed it walks: 6 m in 2 s, less the gap.
   CHECK(PushedDistance(pk::CharacterMovement::Kinematic) > 4.5f);
   // The dynamic character's 6000 N barely beats the cube's 5900 N of friction with the floor.
   CHECK(PushedDistance(pk::CharacterMovement::Dynamic) < 1.5f);
}
