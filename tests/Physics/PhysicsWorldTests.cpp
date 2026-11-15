#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <numbers>
#include <optional>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

const rtm::vector4f s_Down = rtm::vector_set(0.0f, -1.0f, 0.0f);
const rtm::vector4f s_Right = rtm::vector_set(1.0f, 0.0f, 0.0f);

}


TEST_CASE("A dynamic box falls and comes to rest on a static floor", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 3.0f, 0.0f));

   fixture.Simulate(0.25f);
   CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 3.0f);

   fixture.Simulate(3.0f);
   // Its bottom face rests on the floor's top, at y = 0.
   CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(0.5f, 0.02f));
   CHECK_THAT(rtm::vector_length3(fixture.physics.GetLinearVelocity(box)), WithinAbs(0.0f, 0.01f));
}


TEST_CASE("A collider without a rigid body is static", "[physics]") {
   PhysicsFixture fixture;
   const pk::Entity box = fixture.AddBox(rtm::vector_set(0.0f, 3.0f, 0.0f), rtm::vector_set(0.5f));

   fixture.Simulate(1.0f);
   CHECK(fixture.physics.HasBody(box));
   CHECK(rtm::vector_get_y(fixture.GetPosition(box)) == 3.0f);
}


TEST_CASE("A ray hits the first collider in its way", "[physics][query]") {
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   const pk::Entity box = fixture.AddBox(rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.physics.Update(fixture.scene, 0.0f);

   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 10.0f);
   REQUIRE(hit);
   CHECK(hit->entity == box);
   CHECK_THAT(hit->distance, WithinAbs(3.5f, 1e-3f));
   CHECK_THAT(rtm::vector_get_y(hit->point), WithinAbs(1.5f, 1e-3f));
   CHECK_THAT(rtm::vector_get_y(hit->normal), WithinAbs(1.0f, 1e-4f));

   SECTION("An ignored entity is passed through") {
      const std::optional<pk::PhysicsHit> through = fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 10.0f, box);
      REQUIRE(through);
      CHECK(through->entity == ground);
      CHECK_THAT(through->distance, WithinAbs(5.0f, 1e-3f));
   }

   SECTION("A ray too short to reach misses") {
      CHECK_FALSE(fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 3.0f));
   }
}


TEST_CASE("Queries find nothing before the first update", "[physics][query]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   CHECK_FALSE(fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 10.0f));
   CHECK(fixture.physics.OverlapSphere(rtm::vector_zero(), 1.0f).empty());
}


TEST_CASE("Rotations mean the same to physics as to the scene", "[physics][query]") {
   // A long, thin box along X, turned 45 degrees about +Z, which lifts its +X end. With the
   // rotation applied the other way round, its +X end would point down instead.
   PhysicsFixture fixture;
   const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), std::numbers::pi_v<float> / 4.0f);
   fixture.AddBox(rtm::vector_zero(), rtm::vector_set(3.0f, 0.05f, 0.5f), rotation);
   fixture.physics.Update(fixture.scene, 0.0f);

   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_set(1.0f, 5.0f, 0.0f), s_Down, 10.0f);
   REQUIRE(hit);
   // The box's top face passes through x = 1 at y = 1 + 0.05 * sqrt(2).
   CHECK_THAT(rtm::vector_get_y(hit->point), WithinAbs(1.0f + 0.05f * std::numbers::sqrt2_v<float>, 1e-3f));
}


TEST_CASE("A sphere cast stops where the sphere first touches", "[physics][query]") {
   PhysicsFixture fixture;
   const pk::Entity wall = fixture.AddBox(rtm::vector_set(5.0f, 0.0f, 0.0f), rtm::vector_set(0.5f, 2.0f, 2.0f));
   fixture.physics.Update(fixture.scene, 0.0f);

   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastSphere(rtm::vector_zero(), 0.5f, s_Right, 10.0f);
   REQUIRE(hit);
   CHECK(hit->entity == wall);
   // The wall's face is at x = 4.5, and the sphere's centre stops a radius short of it.
   CHECK_THAT(hit->distance, WithinAbs(4.0f, 0.02f));
   CHECK_THAT(rtm::vector_get_x(hit->point), WithinAbs(4.5f, 0.02f));
}


TEST_CASE("An overlap finds every collider touching the sphere", "[physics][query]") {
   PhysicsFixture fixture;
   const pk::Entity near = fixture.AddBox(rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.5f));
   const pk::Entity alsoNear = fixture.AddBox(rtm::vector_set(-1.0f, 0.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.AddBox(rtm::vector_set(10.0f, 0.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.physics.Update(fixture.scene, 0.0f);

   std::vector<pk::Entity> found = fixture.physics.OverlapSphere(rtm::vector_zero(), 0.75f);
   REQUIRE(found.size() == 2);
   CHECK(std::ranges::contains(found, near));
   CHECK(std::ranges::contains(found, alsoNear));
}


TEST_CASE("Bodies follow changes to their components", "[physics]") {
   PhysicsFixture fixture;
   const pk::Entity box = fixture.AddBox(rtm::vector_zero(), rtm::vector_set(0.5f));
   fixture.physics.Update(fixture.scene, 0.0f);
   const auto castDown = [&] {
      return fixture.physics.CastRay(rtm::vector_set(0.0f, 5.0f, 0.0f), s_Down, 10.0f);
   };

   SECTION("A changed collider is rebuilt") {
      fixture.scene.Get<pk::Collider>(box).HalfExtents = rtm::vector_set(1.0f);
      fixture.physics.Update(fixture.scene, 0.0f);
      REQUIRE(castDown());
      CHECK_THAT(castDown()->distance, WithinAbs(4.0f, 1e-3f));
   }

   SECTION("A changed scale resizes the collider") {
      fixture.scene.Get<pk::Transform>(box).Scale = rtm::vector_set(1.0f, 3.0f, 1.0f);
      fixture.physics.Update(fixture.scene, 0.0f);
      REQUIRE(castDown());
      CHECK_THAT(castDown()->distance, WithinAbs(3.5f, 1e-3f));
   }

   SECTION("A moved static body is teleported") {
      fixture.scene.Get<pk::Transform>(box).Translation = rtm::vector_set(0.0f, 2.0f, 0.0f);
      fixture.physics.Update(fixture.scene, 1.0f / 60.0f);
      REQUIRE(castDown());
      CHECK_THAT(castDown()->distance, WithinAbs(2.5f, 1e-3f));
   }

   SECTION("A static body follows its moving parent") {
      const pk::Entity parent = fixture.scene.CreateEntity();
      fixture.scene.SetParent(box, parent);
      fixture.scene.Get<pk::Transform>(parent).Translation = rtm::vector_set(0.0f, 2.0f, 0.0f);
      fixture.physics.Update(fixture.scene, 1.0f / 60.0f);
      REQUIRE(castDown());
      CHECK_THAT(castDown()->distance, WithinAbs(2.5f, 1e-3f));
   }

   SECTION("Removing the collider removes the body") {
      fixture.scene.Remove<pk::Collider>(box);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_FALSE(fixture.physics.HasBody(box));
      CHECK_FALSE(castDown());
   }

   SECTION("Destroying the entity removes the body") {
      fixture.scene.DestroyEntity(box);
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK_FALSE(castDown());
   }

   SECTION("Clearing throws the bodies away until the next update") {
      fixture.physics.Clear();
      CHECK_FALSE(fixture.physics.HasBody(box));
      CHECK_FALSE(castDown());
      fixture.physics.Update(fixture.scene, 0.0f);
      CHECK(fixture.physics.HasBody(box));
   }
}


TEST_CASE("Setting a dynamic body's Transform teleports it", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.5f, 0.0f));
   fixture.Simulate(0.5f);

   fixture.scene.Get<pk::Transform>(box).Translation = rtm::vector_set(5.0f, 0.5f, 0.0f);
   fixture.Simulate(0.5f);
   CHECK_THAT(rtm::vector_get_x(fixture.GetPosition(box)), WithinAbs(5.0f, 0.01f));
}


TEST_CASE("Gameplay can launch dynamic bodies", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.5f, 0.0f));
   fixture.Simulate(0.1f);

   SECTION("By setting their velocity") {
      fixture.physics.SetLinearVelocity(box, rtm::vector_set(0.0f, 5.0f, 0.0f));
      fixture.Simulate(0.2f);
      CHECK(rtm::vector_get_y(fixture.GetPosition(box)) > 1.0f);
   }

   SECTION("By an impulse, which changes the velocity by impulse / mass") {
      // A 1 m box of water: 1000 kg.
      fixture.physics.ApplyImpulse(box, rtm::vector_set(0.0f, 5000.0f, 0.0f));
      fixture.Simulate(1.0f / 60.0f);
      // One step of gravity has taken 9.81 / 60 m/s off the 5 m/s it was given.
      CHECK_THAT(rtm::vector_get_y(fixture.physics.GetLinearVelocity(box)), WithinAbs(5.0f - 9.81f / 60.0f, 0.05f));
   }

   SECTION("But not static ones") {
      const pk::Entity wall = fixture.AddBox(rtm::vector_set(5.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
      fixture.Simulate(1.0f / 60.0f);
      fixture.physics.SetLinearVelocity(wall, rtm::vector_set(0.0f, 5.0f, 0.0f));
      fixture.Simulate(0.2f);
      CHECK(rtm::vector_get_y(fixture.GetPosition(wall)) == 1.0f);
   }
}


TEST_CASE("A kinematic body moved by its Transform pushes dynamic bodies", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity pusher = fixture.AddBox(rtm::vector_set(-2.0f, 0.5f, 0.0f), rtm::vector_set(0.5f));
   fixture.scene.Add<pk::RigidBody>(pusher, pk::RigidBody{.Type = pk::BodyType::Kinematic});
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.5f, 0.0f));
   fixture.Simulate(0.2f);

   // Slide the pusher 3 m along +X over a second, through where the box is.
   for (int frame = 0; frame < 60; ++frame) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(pusher);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(0.05f, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, 1.0f / 60.0f);
   }
   // The pusher is where it was told to be, and the box was pushed ahead of it.
   CHECK_THAT(rtm::vector_get_x(fixture.GetPosition(pusher)), WithinAbs(1.0f, 1e-4f));
   CHECK(rtm::vector_get_x(fixture.GetPosition(box)) > 1.9f);
}


TEST_CASE("Dynamic bodies are drawn between the last two steps", "[physics]") {
   PhysicsFixture fixture;
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 10.0f, 0.0f));
   fixture.Simulate(0.5f, pk::PhysicsWorld::FixedDeltaTime);

   // Half a step: the simulation does not advance, but the box is drawn part way to where it will
   // be after the next step.
   const float before = rtm::vector_get_y(fixture.GetPosition(box));
   fixture.physics.Update(fixture.scene, 0.5f * pk::PhysicsWorld::FixedDeltaTime);
   const float halfway = rtm::vector_get_y(fixture.GetPosition(box));
   fixture.physics.Update(fixture.scene, 0.5f * pk::PhysicsWorld::FixedDeltaTime);
   const float after = rtm::vector_get_y(fixture.GetPosition(box));
   CHECK(halfway < before);
   CHECK(after < halfway);
}
