#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <algorithm>

// The same situations with kinematic and dynamic movement, showing where the two differ (see
// CharacterMovement). Each case runs both, so that the difference is checked, not just each
// behaviour on its own.
namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

pk::Entity
AddCharacter(PhysicsFixture& fixture, const pk::CharacterMovement movement) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Movement = movement});
   return entity;
}


float
GetX(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_x(fixture.GetPosition(entity));
}


float
GetY(const PhysicsFixture& fixture, const pk::Entity entity) {
   return rtm::vector_get_y(fixture.GetPosition(entity));
}


// How far a 1 m ball, thrown at a character standing still at 6 m/s, knocks it.
float
KnockedDistance(const pk::CharacterMovement movement) {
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


// How fast the character measured itself going along X at the last physics step.
float
GetGroundSpeed(const PhysicsFixture& fixture, const pk::Entity character) {
   return fixture.scene.Get<pk::CharacterController>(character).GroundVelocity.x;
}


struct PushResult {
   float distance;
   float groundSpeed;
};


// How far a character walking at 3 m/s for 2 s pushes a 1 m cube weighing a tonne, and how fast
// it measured itself going at the end. maxPushForce is for a kinematic character.
PushResult
Push(const pk::CharacterMovement movement, const float maxPushForce = pk::CharacterController{}.MaxPushForce) {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity character = fixture.scene.CreateEntity("Character");
   fixture.scene.Add<pk::CharacterController>(character, pk::CharacterController{.Movement = movement, .MaxPushForce = maxPushForce});
   const pk::Entity cube = fixture.AddDynamicBox(rtm::vector_set(1.5f, 0.5f, 0.0f), 0.5f);
   fixture.Simulate(0.5f);
   for (float time = 0.0f; time < 2.0f; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(3.0f * FrameTime, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
   return {.distance = GetX(fixture, cube) - 1.5f, .groundSpeed = GetGroundSpeed(fixture, character)};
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


TEST_CASE("A kinematic character shoves up to its MaxPushForce; a dynamic one strains against heavy things", "[physics][character]") {
   // The kinematic character's 1,500 N cannot shift the tonne's 5,900 N of friction, and it
   // measures itself standing still.
   const PushResult kinematic = Push(pk::CharacterMovement::Kinematic);
   CHECK(kinematic.distance < 0.05f);
   CHECK(kinematic.groundSpeed < 0.1f);
   // With no real limit, it moves the tonne at the speed it walks: 6 m in 2 s, less the gap,
   // nearly at the speed it walks (the cube's contact lets it fall a little behind each frame).
   const PushResult unlimited = Push(pk::CharacterMovement::Kinematic, 1e7f);
   CHECK(unlimited.distance > 4.5f);
   CHECK_THAT(unlimited.groundSpeed, WithinAbs(3.0f, 0.2f));
   // The dynamic character's 6000 N barely beats the cube's 5900 N of friction with the floor,
   // and its measured speed says so: animation driven by it shows a slow, straining walk.
   const PushResult dynamic = Push(pk::CharacterMovement::Dynamic);
   CHECK(dynamic.distance < 1.5f);
   CHECK(dynamic.groundSpeed < 1.0f);
}


TEST_CASE("Both kinds of character measure how fast they walk over open ground", "[physics][character]") {
   for (const pk::CharacterMovement movement : {pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic}) {
      PhysicsFixture fixture;
      fixture.AddGround();
      const pk::Entity character = AddCharacter(fixture, movement);
      fixture.Simulate(0.5f);
      CHECK_THAT(GetGroundSpeed(fixture, character), WithinAbs(0.0f, 1e-3f));
      for (float time = 0.0f; time < 1.0f; time += FrameTime) {
         pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(2.0f * FrameTime, 0.0f, 0.0f));
         fixture.physics.Update(fixture.scene, FrameTime);
      }
      CHECK_THAT(GetGroundSpeed(fixture, character), WithinAbs(2.0f, 0.1f));
   }
}


TEST_CASE("Both kinds of character run up stairs without slowing at each step", "[physics][character]") {
   // Ten steps, 0.2 m high and 0.35 m deep, the first rising at x = 2: treads barely deeper than
   // the default capsule is wide, so its front reaches each riser almost as soon as its centre is
   // over the step below, long before the ground spring has lifted it. Without stepping up, the
   // riser stopped the capsule for a frame or so at every step.
   constexpr int stepCount = 10;
   constexpr float rise = 0.2f;
   constexpr float tread = 0.35f;
   constexpr float firstRiser = 2.0f;
   constexpr float speed = 5.3f;
   constexpr float top = firstRiser + stepCount * tread;
   for (const pk::CharacterMovement movement : {pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic}) {
      INFO((movement == pk::CharacterMovement::Kinematic ? "Kinematic" : "Dynamic"));
      PhysicsFixture fixture;
      fixture.AddGround();
      for (int i = 0; i < stepCount; ++i) {
         // Each step is solid from its riser to the top of the flight, and from the ground up.
         const float start = firstRiser + static_cast<float>(i) * tread;
         const float height = static_cast<float>(i + 1) * rise;
         fixture.AddBox(rtm::vector_set((start + top + 1.0f) * 0.5f, height * 0.5f, 0.0f), rtm::vector_set((top + 1.0f - start) * 0.5f, height * 0.5f, 2.0f));
      }
      const pk::Entity character = AddCharacter(fixture, movement);
      fixture.scene.Get<pk::Transform>(character).Translation = rtm::vector_set(-4.0f, 0.0f, 0.0f);
      fixture.Simulate(0.5f);

      // Run at speed, and measure the slowest frame on the stairs, by how far the character got
      // and by how fast it measured itself going.
      float slowestAdvance = speed;
      float slowestGroundSpeed = speed;
      for (float time = 0.0f; time < 3.0f && GetX(fixture, character) < top - 0.5f; time += FrameTime) {
         const float x = GetX(fixture, character);
         pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(speed * FrameTime, 0.0f, 0.0f));
         fixture.physics.Update(fixture.scene, FrameTime);
         if (x > firstRiser - 0.5f) {
            slowestAdvance = std::min(slowestAdvance, (GetX(fixture, character) - x) / FrameTime);
            slowestGroundSpeed = std::min(slowestGroundSpeed, GetGroundSpeed(fixture, character));
         }
      }
      CHECK(GetX(fixture, character) >= top - 0.5f);
      CHECK(GetY(fixture, character) > (stepCount - 3) * rise);
      CHECK(slowestAdvance > 0.9f * speed);
      CHECK(slowestGroundSpeed > 0.9f * speed);
   }
}
