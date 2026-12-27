#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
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


TEST_CASE("A capsule cast stops where any part of the capsule first touches", "[physics][query]") {
   PhysicsFixture fixture;
   // A beam at the height of the capsule's middle, which spheres at its two ends would pass.
   const pk::Entity beam = fixture.AddBox(rtm::vector_set(5.0f, 1.0f, 0.0f), rtm::vector_set(0.5f, 0.05f, 2.0f));
   const pk::Entity wall = fixture.AddBox(rtm::vector_set(8.0f, 1.0f, 0.0f), rtm::vector_set(0.5f, 2.0f, 2.0f));
   fixture.physics.Update(fixture.scene, 0.0f);
   const rtm::vector4f bottom = rtm::vector_set(0.0f, 0.3f, 0.0f);
   const rtm::vector4f top = rtm::vector_set(0.0f, 1.7f, 0.0f);
   REQUIRE(fixture.physics.CastSphere(bottom, 0.3f, s_Right, 10.0f)->entity == wall);
   REQUIRE(fixture.physics.CastSphere(top, 0.3f, s_Right, 10.0f)->entity == wall);

   SECTION("The nearest collider is hit") {
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastCapsule(bottom, top, 0.3f, s_Right, 10.0f);
      REQUIRE(hit);
      CHECK(hit->entity == beam);
      // The beam's face is at x = 4.5, and the capsule's axis stops a radius short of it.
      CHECK_THAT(hit->distance, WithinAbs(4.2f, 0.02f));
      CHECK_THAT(rtm::vector_get_x(hit->normal), WithinAbs(-1.0f, 1e-3f));
   }

   SECTION("The ignored entity is passed through") {
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastCapsule(bottom, top, 0.3f, s_Right, 10.0f, beam);
      REQUIRE(hit);
      CHECK(hit->entity == wall);
   }

   SECTION("Nothing beyond the distance is hit") {
      CHECK_FALSE(fixture.physics.CastCapsule(bottom, top, 0.3f, s_Right, 4.0f));
   }

   SECTION("A capsule that starts overlapping hits at once") {
      const rtm::vector4f inside = rtm::vector_set(4.4f, 0.0f, 0.0f);
      const std::optional<pk::PhysicsHit> hit = fixture.physics.CastCapsule(rtm::vector_add(bottom, inside), rtm::vector_add(top, inside), 0.3f, s_Right, 1.0f);
      REQUIRE(hit);
      CHECK(hit->entity == beam);
      CHECK(hit->distance == 0.0f);
   }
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


TEST_CASE("A dynamic body teleported after coming to rest falls from where it is put", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.5f, 0.0f));
   // Long enough for Box3D to put it to sleep.
   fixture.Simulate(3.0f);

   fixture.physics.Teleport(fixture.scene, box, rtm::vector_set(0.0f, 5.0f, 0.0f));
   fixture.Simulate(0.5f);
   CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 4.5f);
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


TEST_CASE("A body made this frame starts with the velocity gameplay gave it before it was built", "[physics]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   fixture.Simulate(0.1f);

   // As a spawned bullet is: added and fired before physics has seen it.
   const pk::Entity bullet = fixture.AddDynamicBox(rtm::vector_set(0.0f, 5.0f, 0.0f), 0.1f);
   fixture.scene.Get<pk::RigidBody>(bullet).GravityScale = 0.0f;
   fixture.physics.SetLinearVelocity(bullet, rtm::vector_set(10.0f, 0.0f, 0.0f));
   fixture.physics.SetAngularVelocity(bullet, rtm::vector_set(0.0f, 2.0f, 0.0f));
   fixture.Simulate(0.5f);
   CHECK_THAT(rtm::vector_get_x(fixture.GetPosition(bullet)), WithinAbs(5.0f, 0.2f));
   CHECK_THAT(rtm::vector_get_y(fixture.physics.GetAngularVelocity(bullet)), WithinAbs(2.0f, 0.1f));

   SECTION("A velocity for an entity that gets no body is forgotten") {
      const pk::Entity marker = fixture.scene.CreateEntity("Marker");
      // Away from the bullet and anything else, so nothing it touches moves it.
      fixture.scene.Get<pk::Transform>(marker).Translation = rtm::vector_set(-50.0f, 50.0f, 0.0f);
      fixture.physics.SetLinearVelocity(marker, rtm::vector_set(10.0f, 0.0f, 0.0f));
      fixture.Simulate(1.0f / 60.0f);
      // Given a box later, it starts at rest.
      fixture.scene.Add<pk::Collider>(marker, pk::Collider{.HalfExtents = rtm::vector_set(0.1f)});
      fixture.scene.Add<pk::RigidBody>(marker, pk::RigidBody{.GravityScale = 0.0f});
      fixture.Simulate(0.1f);
      CHECK(rtm::vector_get_x(fixture.physics.GetLinearVelocity(marker)) == 0.0f);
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


TEST_CASE("Gameplay can read a body's kind and mass, and turn it", "[physics]") {
   PhysicsFixture fixture;
   const pk::Entity floor = fixture.AddGround();
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 5.0f, 0.0f));
   const pk::Entity nothing = fixture.scene.CreateEntity();
   CHECK_FALSE(fixture.physics.GetBodyType(box).has_value());

   fixture.physics.Update(fixture.scene, 1.0f / 60.0f);
   CHECK(fixture.physics.GetBodyType(box) == pk::BodyType::Dynamic);
   CHECK(fixture.physics.GetBodyType(floor) == pk::BodyType::Static);
   CHECK_FALSE(fixture.physics.GetBodyType(nothing).has_value());
   // A 1 m box of water.
   CHECK_THAT(fixture.physics.GetMass(box), WithinAbs(1000.0f, 0.1f));
   CHECK(fixture.physics.GetMass(floor) == 0.0f);

   fixture.physics.SetAngularVelocity(box, rtm::vector_set(0.0f, 2.0f, 0.0f));
   CHECK_THAT(rtm::vector_get_y(fixture.physics.GetAngularVelocity(box)), WithinAbs(2.0f, 1e-4f));
   fixture.physics.SetAngularVelocity(floor, rtm::vector_set(0.0f, 2.0f, 0.0f));
   CHECK(rtm::vector_get_y(fixture.physics.GetAngularVelocity(floor)) == 0.0f);

   // An angular impulse changes the spin at once, by impulse over the moment of inertia about the
   // axis (m (a^2 + b^2) / 12 for a box: 1000 * 2 / 12 for a 1 m cube).
   fixture.physics.SetAngularVelocity(box, rtm::vector_zero());
   fixture.physics.ApplyAngularImpulse(box, rtm::vector_set(0.0f, 1000.0f * 2.0f / 12.0f, 0.0f));
   CHECK_THAT(rtm::vector_get_y(fixture.physics.GetAngularVelocity(box)), WithinAbs(1.0f, 1e-3f));

   // An impulse off the centre of mass sets the box turning as well as moving.
   fixture.physics.SetAngularVelocity(box, rtm::vector_zero());
   fixture.physics.ApplyImpulse(box, rtm::vector_set(0.0f, 0.0f, -100.0f), rtm::vector_set(0.5f, 5.0f, 0.0f));
   CHECK_THAT(rtm::vector_get_z(fixture.physics.GetLinearVelocity(box)), WithinAbs(-0.1f, 1e-4f));
   CHECK(std::abs(rtm::vector_get_y(fixture.physics.GetAngularVelocity(box))) > 0.1f);
}


TEST_CASE("A force acts at every step of the next Update, and is then forgotten", "[physics]") {
   PhysicsFixture fixture;
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 5.0f, 0.0f));
   fixture.scene.Get<pk::RigidBody>(box).GravityScale = 0.0f;
   constexpr float step = pk::PhysicsWorld::FixedDeltaTime;
   fixture.physics.Update(fixture.scene, step);
   const float mass = fixture.physics.GetMass(box);

   SECTION("Several steps in one Update") {
      // 1 m/s^2 over a frame of three steps (and half of one, carried over).
      fixture.physics.ApplyForce(box, rtm::vector_set(mass, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, 3.5f * step);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(box)), WithinAbs(3.0f * step, 1e-4f));
   }

   SECTION("Forces add up within a frame") {
      fixture.physics.ApplyForce(box, rtm::vector_set(mass, 0.0f, 0.0f));
      fixture.physics.ApplyForce(box, rtm::vector_set(mass, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, step);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(box)), WithinAbs(2.0f * step, 1e-4f));
   }

   SECTION("A frame with no step keeps nothing for the next") {
      fixture.physics.ApplyForce(box, rtm::vector_set(mass, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, 0.25f * step);
      fixture.physics.Update(fixture.scene, step);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(box)), WithinAbs(0.0f, 1e-6f));
   }

   SECTION("Once applied, a force is forgotten") {
      fixture.physics.ApplyForce(box, rtm::vector_set(mass, 0.0f, 0.0f));
      fixture.physics.Update(fixture.scene, step);
      fixture.physics.Update(fixture.scene, step);
      CHECK_THAT(rtm::vector_get_x(fixture.physics.GetLinearVelocity(box)), WithinAbs(step, 1e-4f));
   }

   SECTION("A force away from the centre of mass turns the body, as a torque does") {
      fixture.physics.ApplyForce(box, rtm::vector_set(0.0f, 0.0f, -mass), rtm::vector_set(0.5f, 5.0f, 0.0f));
      fixture.physics.Update(fixture.scene, step);
      const float turnFromForce = rtm::vector_get_y(fixture.physics.GetAngularVelocity(box));
      CHECK(std::abs(turnFromForce) > 0.0f);

      // The same turn from the torque (point - centre) x force = (0.5, 0, 0) x (0, 0, -m).
      fixture.physics.SetAngularVelocity(box, rtm::vector_zero());
      fixture.physics.ApplyTorque(box, rtm::vector_set(0.0f, 0.5f * mass, 0.0f));
      fixture.physics.Update(fixture.scene, step);
      CHECK_THAT(rtm::vector_get_y(fixture.physics.GetAngularVelocity(box)), WithinAbs(turnFromForce, 1e-3f));
   }
}
