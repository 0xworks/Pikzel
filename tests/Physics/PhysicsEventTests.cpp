#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;


pk::Entity AddSensor(PhysicsFixture& fixture, const rtm::vector4f position, const rtm::vector4f halfExtents) {
   const pk::Entity entity = fixture.AddBox(position, halfExtents);
   pk::Collider& collider = fixture.scene.Get<pk::Collider>(entity);
   collider.IsSensor = true;
   collider.Layer = pk::CollisionLayer::Trigger;
   return entity;
}


// The physics world, with every event of every Update kept.
struct EventLog {
   std::vector<pk::SensorEvent> sensors;
   std::vector<pk::ContactEvent> contacts;
   std::vector<pk::HitEvent> hits;

   void Update(PhysicsFixture& fixture, const float deltaTime = FrameTime) {
      fixture.physics.Update(fixture.scene, deltaTime);
      const pk::PhysicsEvents& events = fixture.physics.GetEvents();
      sensors.insert(sensors.end(), events.sensors.begin(), events.sensors.end());
      contacts.insert(contacts.end(), events.contacts.begin(), events.contacts.end());
      hits.insert(hits.end(), events.hits.begin(), events.hits.end());
   }

   void Simulate(PhysicsFixture& fixture, const float seconds) {
      for (float time = 0.0f; time < seconds; time += FrameTime) {
         Update(fixture);
      }
   }

   size_t CountSensor(const pk::Entity sensor, const pk::Entity visitor, const pk::TouchPhase phase) const {
      return std::ranges::count_if(sensors, [&](const pk::SensorEvent& event) {
         return event.sensor == sensor && event.visitor == visitor && event.phase == phase;
      });
   }

   size_t CountContact(const pk::Entity a, const pk::Entity b, const pk::TouchPhase phase) const {
      return std::ranges::count_if(contacts, [&](const pk::ContactEvent& event) {
         const bool isPair = (event.entityA == a && event.entityB == b) || (event.entityA == b && event.entityB == a);
         return isPair && event.phase == phase;
      });
   }
};


pk::Entity AddCharacter(PhysicsFixture& fixture, const rtm::vector4f position) {
   const pk::Entity entity = fixture.scene.CreateEntity("Character");
   fixture.scene.Get<pk::Transform>(entity).Translation = position;
   fixture.scene.Add<pk::CharacterController>(entity);
   return entity;
}


void Walk(PhysicsFixture& fixture, EventLog& log, const pk::Entity character, const rtm::vector4f velocity, const float seconds) {
   for (float time = 0.0f; time < seconds; time += FrameTime) {
      pk::Transform& transform = fixture.scene.Get<pk::Transform>(character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_mul(velocity, FrameTime));
      log.Update(fixture);
   }
}

}


TEST_CASE("A body falling through a sensor begins and ends overlapping it", "[physics][events]") {
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(0.0f, 3.0f, 0.0f), rtm::vector_set(1.0f, 0.5f, 1.0f));
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 5.0f, 0.0f), 0.25f);
   EventLog log;
   log.Simulate(fixture, 3.0f);

   CHECK(log.CountSensor(sensor, box, pk::TouchPhase::Begin) == 1);
   CHECK(log.CountSensor(sensor, box, pk::TouchPhase::End) == 1);
   const auto begin = std::ranges::find_if(log.sensors, [](const pk::SensorEvent& event) {
      return event.phase == pk::TouchPhase::Begin;
   });
   const auto end = std::ranges::find_if(log.sensors, [](const pk::SensorEvent& event) {
      return event.phase == pk::TouchPhase::End;
   });
   CHECK(begin < end);
   // The static ground is not a visitor, and the box passes through the sensor without a contact.
   CHECK(log.CountSensor(sensor, ground, pk::TouchPhase::Begin) == 0);
   CHECK(log.CountContact(sensor, box, pk::TouchPhase::Begin) == 0);
   // It landed on the ground instead, hard enough for a hit.
   CHECK(log.CountContact(box, ground, pk::TouchPhase::Begin) == 1);
   REQUIRE_FALSE(log.hits.empty());
   CHECK(log.hits.front().approachSpeed > pk::PhysicsWorld::HitSpeedThreshold);
   CHECK(((log.hits.front().entityA == box && log.hits.front().entityB == ground) || (log.hits.front().entityA == ground && log.hits.front().entityB == box)));
}


TEST_CASE("Each Update reports only its own events", "[physics][events]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.6f, 0.0f));
   EventLog log;
   log.Simulate(fixture, 1.0f);
   REQUIRE_FALSE(log.contacts.empty());
   fixture.physics.Update(fixture.scene, FrameTime);
   CHECK(fixture.physics.GetEvents().contacts.empty());

   fixture.physics.Clear();
   CHECK(fixture.physics.GetEvents().contacts.empty());
}


TEST_CASE("Sensors notice only layers their layer collides with", "[physics][events][layers]") {
   PhysicsFixture fixture;
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(0.0f, 0.0f, 0.0f), rtm::vector_set(2.0f));
   const pk::Entity crate = fixture.AddDynamicBox(rtm::vector_set(-1.0f, 0.0f, 0.0f), 0.25f);
   const pk::Entity debris = fixture.AddDynamicBox(rtm::vector_set(1.0f, 0.0f, 0.0f), 0.25f);
   fixture.scene.Get<pk::Collider>(debris).Layer = pk::CollisionLayer::Debris;
   EventLog log;
   log.Update(fixture);
   log.Update(fixture);
   CHECK(log.CountSensor(sensor, crate, pk::TouchPhase::Begin) == 1);
   CHECK(log.CountSensor(sensor, debris, pk::TouchPhase::Begin) == 0);
}


TEST_CASE("Events from every step of a frame are reported, in order", "[physics][events]") {
   PhysicsFixture fixture;
   // A thin sensor, and a box that crosses it in a few steps, all within one long frame.
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::vector_set(0.5f, 2.0f, 2.0f));
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.0f, 0.0f), 0.2f);
   fixture.scene.Get<pk::RigidBody>(box).GravityScale = 0.0f;
   fixture.physics.Update(fixture.scene, 0.0f);
   fixture.physics.SetLinearVelocity(box, rtm::vector_set(30.0f, 0.0f, 0.0f));

   // Six steps: the box enters in the first and leaves a few steps later.
   fixture.physics.Update(fixture.scene, 6.0f * pk::PhysicsWorld::FixedDeltaTime + 0.001f);
   const std::vector<pk::SensorEvent>& events = fixture.physics.GetEvents().sensors;
   REQUIRE(events.size() == 2);
   CHECK(events[0].sensor == sensor);
   CHECK(events[0].visitor == box);
   CHECK(events[0].phase == pk::TouchPhase::Begin);
   CHECK(events[1].phase == pk::TouchPhase::End);
}


TEST_CASE("Destroying an entity ends its contacts and overlaps, naming the destroyed entity", "[physics][events]") {
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(0.0f, 0.5f, 0.0f), rtm::vector_set(2.0f, 1.0f, 2.0f));
   const pk::Entity box = fixture.AddDynamicBox(rtm::vector_set(0.0f, 0.5f, 0.0f));
   EventLog log;
   log.Simulate(fixture, 1.0f);
   REQUIRE(log.CountSensor(sensor, box, pk::TouchPhase::Begin) == 1);
   REQUIRE(log.CountContact(box, ground, pk::TouchPhase::Begin) == 1);

   SECTION("The visitor") {
      fixture.scene.DestroyEntity(box);
      log.Simulate(fixture, 0.1f);
      CHECK(log.CountSensor(sensor, box, pk::TouchPhase::End) == 1);
      CHECK(log.CountContact(box, ground, pk::TouchPhase::End) == 1);
      CHECK_FALSE(fixture.scene.IsValid(box));
   }

   SECTION("The sensor") {
      fixture.scene.DestroyEntity(sensor);
      log.Simulate(fixture, 0.1f);
      CHECK(log.CountSensor(sensor, box, pk::TouchPhase::End) == 1);
      CHECK_FALSE(fixture.scene.IsValid(sensor));
   }

   SECTION("A collider removed from a living entity") {
      fixture.scene.Remove<pk::Collider>(box);
      log.Simulate(fixture, 0.1f);
      CHECK(log.CountSensor(sensor, box, pk::TouchPhase::End) == 1);
      CHECK(fixture.scene.IsValid(box));
   }
}


TEST_CASE("A kinematic character reports the sensors it enters and leaves, and what it touches", "[physics][events][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(0.5f, 1.0f, 2.0f));
   const pk::Entity wall = fixture.AddBox(rtm::vector_set(6.0f, 1.0f, 0.0f), rtm::vector_set(0.1f, 1.0f, 2.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 0.0f, 0.0f));
   EventLog log;
   log.Simulate(fixture, 0.5f);
   CHECK(log.sensors.empty());

   // Into the sensor, out the other side, and up against the wall.
   Walk(fixture, log, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 4.0f);
   CHECK(log.CountSensor(sensor, character, pk::TouchPhase::Begin) == 1);
   CHECK(log.CountSensor(sensor, character, pk::TouchPhase::End) == 1);
   CHECK(log.CountContact(character, wall, pk::TouchPhase::Begin) == 1);
   CHECK(log.CountContact(character, wall, pk::TouchPhase::End) == 0);

   SECTION("Walking away ends the contact") {
      Walk(fixture, log, character, rtm::vector_set(-2.0f, 0.0f, 0.0f), 0.5f);
      CHECK(log.CountContact(character, wall, pk::TouchPhase::End) == 1);
   }

   SECTION("Destroying the character ends it") {
      fixture.scene.DestroyEntity(character);
      log.Update(fixture);
      CHECK(log.CountContact(character, wall, pk::TouchPhase::End) == 1);
   }
}


TEST_CASE("A kinematic character destroyed inside a sensor ends its overlap", "[physics][events][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 0.0f, 0.0f));
   EventLog log;
   log.Simulate(fixture, 0.2f);
   REQUIRE(log.CountSensor(sensor, character, pk::TouchPhase::Begin) == 1);

   fixture.scene.DestroyEntity(character);
   log.Update(fixture);
   CHECK(log.CountSensor(sensor, character, pk::TouchPhase::End) == 1);
}


TEST_CASE("A dynamic character is noticed by sensors", "[physics][events][character]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity sensor = AddSensor(fixture, rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_set(0.0f, 0.0f, 0.0f));
   fixture.scene.Get<pk::CharacterController>(character).Movement = pk::CharacterMovement::Dynamic;
   EventLog log;
   log.Simulate(fixture, 0.2f);
   CHECK(log.CountSensor(sensor, character, pk::TouchPhase::Begin) == 1);
}


TEST_CASE("A thin sensor on the floor notices characters walking over it", "[physics][events][character]") {
   // A character's capsule rides StepHeight above its feet; what sensors see reaches down to them
   // (see "Sensors at floor level" in docs/Physics.md).
   const pk::CharacterMovement movement = GENERATE(pk::CharacterMovement::Kinematic, pk::CharacterMovement::Dynamic);
   const char* kind = movement == pk::CharacterMovement::Kinematic ? "kinematic" : "dynamic";
   CAPTURE(kind);
   PhysicsFixture fixture;
   const pk::Entity ground = fixture.AddGround();
   // 2 cm thick, lying on the floor from x = 1.5 to 2.5.
   const pk::Entity plate = AddSensor(fixture, rtm::vector_set(2.0f, 0.01f, 0.0f), rtm::vector_set(0.5f, 0.01f, 1.0f));
   const pk::Entity character = AddCharacter(fixture, rtm::vector_zero());
   fixture.scene.Get<pk::CharacterController>(character).Movement = movement;
   EventLog log;
   log.Simulate(fixture, 0.5f);
   CHECK(log.sensors.empty());

   // Over the plate and off the other side. Each once: what sensors see is one shape, not the
   // capsule as well.
   Walk(fixture, log, character, rtm::vector_set(2.0f, 0.0f, 0.0f), 2.5f);
   CHECK(log.CountSensor(plate, character, pk::TouchPhase::Begin) == 1);
   CHECK(log.CountSensor(plate, character, pk::TouchPhase::End) == 1);
   CHECK(log.sensors.size() == 2);

   // What sensors see collides with nothing, so the character neither touches the floor nor
   // stands any lower, and queries pass through it: a ray down from between the capsule's bottom
   // and the feet reaches the floor.
   CHECK(log.CountContact(character, ground, pk::TouchPhase::Begin) == 0);
   const rtm::vector4f feet = fixture.GetPosition(character);
   CHECK(std::abs(rtm::vector_get_y(feet)) < 0.01f);
   const std::optional<pk::PhysicsHit> hit = fixture.physics.CastRay(rtm::vector_add(feet, rtm::vector_set(0.0f, 0.2f, 0.0f)), rtm::vector_set(0.0f, -1.0f, 0.0f), 1.0f);
   REQUIRE(hit.has_value());
   CHECK(hit->entity == ground);
   CHECK(std::abs(hit->distance - 0.2f) < 0.01f);
}
