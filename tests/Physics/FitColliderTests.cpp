#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/vector4f.h>

#include <optional>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

// A box 0.6 wide (X), 1.8 tall (Y) and 0.4 deep (Z), standing on the origin, offset a little in X:
// roughly a person.
const rtm::vector4f s_Min = rtm::vector_set(-0.2f, 0.0f, -0.2f);
const rtm::vector4f s_Max = rtm::vector_set(0.4f, 1.8f, 0.2f);
const rtm::vector4f s_Unscaled = rtm::vector_set(1.0f);

pk::Collider Fit(const pk::ColliderShape shape, const rtm::vector4f scale = s_Unscaled) {
   pk::Collider collider{.Shape = shape};
   pk::FitCollider(collider, s_Min, s_Max, scale);
   return collider;
}

void CheckVector(const rtm::vector4f actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, 1e-5f));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, 1e-5f));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, 1e-5f));
}

}


TEST_CASE("A collider is fitted around a box by its shape", "[physics][collider]") {
   SECTION("A box takes the box") {
      const pk::Collider collider = Fit(pk::ColliderShape::Box);
      CheckVector(collider.Center, 0.1f, 0.9f, 0.0f);
      CheckVector(collider.HalfExtents, 0.3f, 0.9f, 0.2f);
   }

   SECTION("A sphere touches its faces") {
      const pk::Collider collider = Fit(pk::ColliderShape::Sphere);
      CheckVector(collider.Center, 0.1f, 0.9f, 0.0f);
      CHECK_THAT(collider.Radius, WithinAbs(0.9f, 1e-5f));
   }

   SECTION("A capsule stands as tall as the box, as wide as its wider side") {
      const pk::Collider collider = Fit(pk::ColliderShape::Capsule);
      CheckVector(collider.Center, 0.1f, 0.9f, 0.0f);
      CHECK_THAT(collider.Radius, WithinAbs(0.3f, 1e-5f));
      CHECK_THAT(collider.Height, WithinAbs(1.8f, 1e-5f));
   }

   SECTION("A capsule is never shorter than it is wide") {
      pk::Collider collider{.Shape = pk::ColliderShape::Capsule};
      pk::FitCollider(collider, rtm::vector_set(-1.0f, 0.0f, -1.0f), rtm::vector_set(1.0f, 0.5f, 1.0f), s_Unscaled);
      CHECK_THAT(collider.Radius, WithinAbs(1.0f, 1e-5f));
      CHECK_THAT(collider.Height, WithinAbs(2.0f, 1e-5f));
   }

   SECTION("A torus lies around it") {
      pk::Collider collider{.Shape = pk::ColliderShape::Torus};
      pk::FitCollider(collider, rtm::vector_set(-1.0f, -0.25f, -1.0f), rtm::vector_set(1.0f, 0.25f, 1.0f), s_Unscaled);
      CHECK_THAT(collider.TubeRadius, WithinAbs(0.25f, 1e-5f));
      CHECK_THAT(collider.Radius, WithinAbs(0.75f, 1e-5f));
   }

   SECTION("Only the fields the shape uses change") {
      const pk::Collider collider = Fit(pk::ColliderShape::Sphere);
      CheckVector(collider.HalfExtents, 0.5f, 0.5f, 0.5f);
      CHECK(collider.Height == pk::Collider{}.Height);
   }

   SECTION("A zero scale leaves it alone") {
      const pk::Collider collider = Fit(pk::ColliderShape::Box, rtm::vector_set(1.0f, 0.0f, 1.0f));
      CheckVector(collider.Center, 0.0f, 0.0f, 0.0f);
      CheckVector(collider.HalfExtents, 0.5f, 0.5f, 0.5f);
   }
}


TEST_CASE("A collider fitted to a scaled entity fits once scaled", "[physics][collider]") {
   // The entity is scaled 2x along Y, so the box above is 3.6 m tall in the world. A capsule's
   // radius takes the largest axis of the scale, so it is fitted smaller to come out right.
   const rtm::vector4f scale = rtm::vector_set(1.0f, 2.0f, 1.0f);
   const pk::Collider collider = Fit(pk::ColliderShape::Capsule, scale);
   CHECK_THAT(collider.Radius * 2.0f, WithinAbs(0.3f, 1e-5f));
   CHECK_THAT(collider.Height * 2.0f, WithinAbs(3.6f, 1e-5f));

   // And the physics world builds it so: a ray down onto it hits the box's top.
   PhysicsFixture fixture;
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(entity).Scale = scale;
   fixture.scene.Add<pk::Collider>(entity, collider);
   fixture.physics.Update(fixture.scene, 0.0f);
   const std::optional<pk::PhysicsHit> top = fixture.physics.CastRay(rtm::vector_set(0.1f, 10.0f, 0.0f), rtm::vector_set(0.0f, -1.0f, 0.0f), 20.0f);
   REQUIRE(top);
   CHECK_THAT(rtm::vector_get_y(top->point), WithinAbs(3.6f, 1e-3f));
   const std::optional<pk::PhysicsHit> side = fixture.physics.CastRay(rtm::vector_set(-5.0f, 1.8f, 0.0f), rtm::vector_set(1.0f, 0.0f, 0.0f), 10.0f);
   REQUIRE(side);
   CHECK_THAT(rtm::vector_get_x(side->point), WithinAbs(-0.2f, 1e-3f));
}


TEST_CASE("A character controller is fitted to its model", "[physics][collider]") {
   pk::CharacterController controller;
   pk::FitCharacterController(controller, s_Min, s_Max, s_Unscaled);
   // As tall as the model above its feet, and as thick as its narrower side.
   CHECK_THAT(controller.Height, WithinAbs(1.8f, 1e-5f));
   CHECK_THAT(controller.Radius, WithinAbs(0.2f, 1e-5f));
   CHECK(controller.StepHeight == pk::CharacterController{}.StepHeight);
   CHECK_THAT(pk::GetCharacterFootOffset(s_Min, s_Unscaled), WithinAbs(0.0f, 1e-5f));

   SECTION("In world units, as its capsule is not scaled") {
      pk::FitCharacterController(controller, s_Min, s_Max, rtm::vector_set(0.2f));
      CHECK_THAT(controller.Height, WithinAbs(0.36f, 1e-5f));
      CHECK_THAT(controller.Radius, WithinAbs(0.04f, 1e-5f));
      // The default step would leave the capsule no room to be round.
      CHECK_THAT(controller.StepHeight, WithinAbs(0.28f, 1e-5f));
   }

   SECTION("A model whose feet are below its origin is reported") {
      const rtm::vector4f sunk = rtm::vector_set(-0.2f, -0.1f, -0.2f);
      CHECK_THAT(pk::GetCharacterFootOffset(sunk, rtm::vector_set(2.0f)), WithinAbs(-0.2f, 1e-5f));
   }

   SECTION("Standing on the ground, its feet are at the model's feet") {
      PhysicsFixture fixture;
      fixture.AddGround();
      const pk::Entity character = fixture.scene.CreateEntity();
      fixture.scene.Get<pk::Transform>(character).Translation = rtm::vector_set(0.0f, 0.5f, 0.0f);
      fixture.scene.Add<pk::CharacterController>(character, controller);
      fixture.Simulate(2.0f);
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(character)), WithinAbs(0.0f, 0.01f));
      CHECK(fixture.scene.Get<pk::CharacterController>(character).IsGrounded);
   }
}
