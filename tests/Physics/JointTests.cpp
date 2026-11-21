#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/PhysicsEvents.h"
#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Scene/ComponentRegistry.h"
#include "Pikzel/Scene/Components/Identity.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/SceneComponents.h"
#include "Pikzel/Scene/SceneSerializer.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <numbers>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;
constexpr float Pi = std::numbers::pi_v<float>;
constexpr float Degree = Pi / 180.0f;


pk::Entity AddDynamicBox(PhysicsFixture& fixture, const rtm::vector4f position, const rtm::vector4f halfExtents) {
   const pk::Entity entity = fixture.AddBox(position, halfExtents);
   fixture.scene.Add<pk::RigidBody>(entity);
   return entity;
}


pk::Id GetId(const PhysicsFixture& fixture, const pk::Entity entity) {
   return fixture.scene.Get<pk::Id>(entity);
}


float Distance(const rtm::vector4f a, const rtm::vector4f b) {
   return rtm::vector_length3(rtm::vector_sub(a, b));
}


// A bar 1 m long along X, at a height of 5 m, hinged to the world at its left end about Z. Gravity
// swings its right end down, turning it clockwise about Z: a negative angle.
pk::Entity AddHingedBar(PhysicsFixture& fixture) {
   const pk::Entity bar = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.5f, 0.05f, 0.05f));
   fixture.scene.Add<pk::HingeJoint>(bar, pk::HingeJoint{.Anchor = rtm::vector_set(-0.5f, 0.0f, 0.0f), .Axis = rtm::vector_set(0.0f, 0.0f, 1.0f)});
   return bar;
}


// Where the bar's left end, its pivot, is in the world.
rtm::vector4f GetBarPivot(const PhysicsFixture& fixture, const pk::Entity bar) {
   const pk::Transform& transform = fixture.scene.Get<pk::Transform>(bar);
   return rtm::vector_add(transform.Translation, rtm::quat_mul_vector3(rtm::vector_set(-0.5f, 0.0f, 0.0f), transform.Rotation));
}

}


TEST_CASE("A hinge to the world holds its pivot and swings freely without limits", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity bar = AddHingedBar(fixture);

   fixture.Simulate(1.5f);

   REQUIRE(fixture.physics.HasJoint(bar, pk::JointType::Hinge));
   CHECK(Distance(GetBarPivot(fixture, bar), rtm::vector_set(-0.5f, 5.0f, 0.0f)) < 0.02f);
   // It has swung well past a limit of 30 degrees, on its way down.
   float lowest = 0.0f;
   for (int i = 0; i < 60; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      lowest = std::min(lowest, fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle);
   }
   CHECK(lowest < -60.0f * Degree);
}


TEST_CASE("A hinge's limits stop it turning past them", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity bar = AddHingedBar(fixture);
   pk::HingeJoint& hinge = fixture.scene.Get<pk::HingeJoint>(bar);
   hinge.IsLimitEnabled = true;
   hinge.LowerAngle = -30.0f * Degree;
   hinge.UpperAngle = 30.0f * Degree;

   float lowest = 0.0f;
   for (int i = 0; i < 180; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      lowest = std::min(lowest, fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle);
   }

   CHECK(lowest > -32.0f * Degree);
   // It rests against the lower limit, with its pivot where it was.
   CHECK_THAT(fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle, WithinAbs(-30.0f * Degree, 2.0f * Degree));
   CHECK(Distance(GetBarPivot(fixture, bar), rtm::vector_set(-0.5f, 5.0f, 0.0f)) < 0.02f);
}


TEST_CASE("A hinge's motor turns it, and changing its speed wakes it", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity bar = AddHingedBar(fixture);
   fixture.scene.Get<pk::RigidBody>(bar).GravityScale = 0.0f;
   pk::HingeJoint& hinge = fixture.scene.Get<pk::HingeJoint>(bar);
   hinge.IsMotorEnabled = true;
   hinge.MotorSpeed = 0.0f;
   hinge.MaxMotorTorque = 1000.0f;

   // Long enough for the bar, held still by its motor, to fall asleep.
   fixture.Simulate(2.0f);
   CHECK_THAT(fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle, WithinAbs(0.0f, 0.01f));

   // Gameplay drives the joint through its component.
   fixture.scene.Get<pk::HingeJoint>(bar).MotorSpeed = 1.0f;
   fixture.Simulate(0.5f);

   CHECK_THAT(fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle, WithinAbs(0.5f, 0.05f));
}


TEST_CASE("A slider moves along its axis only, within its limits", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.25f));
   // A vertical slider: gravity pulls the box down it, until the lower limit stops it 1 m down.
   fixture.scene.Add<pk::SliderJoint>(box, pk::SliderJoint{.Axis = rtm::vector_set(0.0f, 1.0f, 0.0f), .IsLimitEnabled = true, .LowerTranslation = -1.0f, .UpperTranslation = 0.0f});
   // A sideways push, which the slider does not let move it sideways.
   fixture.physics.Update(fixture.scene, FrameTime);
   fixture.physics.ApplyImpulse(box, rtm::vector_set(50.0f, 0.0f, 0.0f));

   fixture.Simulate(2.0f);

   const rtm::vector4f position = fixture.GetPosition(box);
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(4.0f, 0.02f));
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(0.0f, 0.02f));
   CHECK_THAT(fixture.scene.Get<pk::SliderJoint>(box).CurrentTranslation, WithinAbs(-1.0f, 0.02f));
}


TEST_CASE("A ball joint keeps its pivot, and its cone limit holds", "[physics][joints]") {
   PhysicsFixture fixture;
   // A box balanced on a pivot below it, given a push: it topples, until its cone stops it.
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.5f, 0.0f), rtm::vector_set(0.1f, 0.5f, 0.1f));
   fixture.scene.Add<pk::BallJoint>(box, pk::BallJoint{.Anchor = rtm::vector_set(0.0f, -0.5f, 0.0f), .IsConeLimitEnabled = true, .ConeAngle = 30.0f * Degree});
   fixture.physics.Update(fixture.scene, FrameTime);
   fixture.physics.ApplyImpulse(box, rtm::vector_set(5.0f, 0.0f, 2.0f));

   float widest = 0.0f;
   for (int i = 0; i < 120; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      widest = std::max(widest, fixture.scene.Get<pk::BallJoint>(box).CurrentConeAngle);
      const pk::Transform& transform = fixture.scene.Get<pk::Transform>(box);
      const rtm::vector4f pivot = rtm::vector_add(transform.Translation, rtm::quat_mul_vector3(rtm::vector_set(0.0f, -0.5f, 0.0f), transform.Rotation));
      REQUIRE(Distance(pivot, rtm::vector_set(0.0f, 5.0f, 0.0f)) < 0.03f);
   }

   CHECK(widest > 20.0f * Degree);
   CHECK(widest < 33.0f * Degree);
}


TEST_CASE("A ball joint's cone wider than Box3D supports is narrowed to a quarter turn", "[physics][joints]") {
   PhysicsFixture fixture;
   // Box3D asserts on a cone wider than pi / 2, so the joint is built with pi / 2: the box topples
   // onto its side, and no further.
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.5f, 0.0f), rtm::vector_set(0.1f, 0.5f, 0.1f));
   fixture.scene.Add<pk::BallJoint>(box, pk::BallJoint{.Anchor = rtm::vector_set(0.0f, -0.5f, 0.0f), .IsConeLimitEnabled = true, .ConeAngle = 170.0f * Degree});
   fixture.physics.Update(fixture.scene, FrameTime);
   fixture.physics.ApplyImpulse(box, rtm::vector_set(5.0f, 0.0f, 2.0f));

   float widest = 0.0f;
   for (int i = 0; i < 120; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      widest = std::max(widest, fixture.scene.Get<pk::BallJoint>(box).CurrentConeAngle);
   }

   CHECK(widest > 60.0f * Degree);
   CHECK(widest < 95.0f * Degree);
}


TEST_CASE("A chain of ball joints hangs together", "[physics][joints]") {
   PhysicsFixture fixture;
   // Five links, each 0.4 m long, hanging sideways from a point in the world, each joined at its
   // left end to the right end of the one before.
   constexpr int linkCount = 5;
   constexpr float halfLength = 0.2f;
   pk::Entity previous;
   std::vector<pk::Entity> links;
   for (int i = 0; i < linkCount; ++i) {
      const float x = (2.0f * static_cast<float>(i) + 1.0f) * halfLength;
      const pk::Entity link = AddDynamicBox(fixture, rtm::vector_set(x, 5.0f, 0.0f), rtm::vector_set(halfLength, 0.05f, 0.05f));
      pk::BallJoint joint{.Anchor = rtm::vector_set(-halfLength, 0.0f, 0.0f), .Axis = rtm::vector_set(1.0f, 0.0f, 0.0f)};
      if (!previous.IsNull()) {
         joint.ConnectedBody = GetId(fixture, previous);
      }
      fixture.scene.Add<pk::BallJoint>(link, joint);
      links.push_back(link);
      previous = link;
   }

   const auto end = [&](const pk::Entity link, const float side) {
      const pk::Transform& transform = fixture.scene.Get<pk::Transform>(link);
      return rtm::vector_add(transform.Translation, rtm::quat_mul_vector3(rtm::vector_set(side * halfLength, 0.0f, 0.0f), transform.Rotation));
   };
   // It swings down and back up again, with nothing to slow it, held together as it goes.
   float lowest = 5.0f;
   for (int i = 0; i < 180; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      REQUIRE(Distance(end(links.front(), -1.0f), rtm::vector_set(0.0f, 5.0f, 0.0f)) < 0.03f);
      for (int j = 1; j < linkCount; ++j) {
         REQUIRE(Distance(end(links[j], -1.0f), end(links[j - 1], 1.0f)) < 0.03f);
      }
      lowest = std::min(lowest, static_cast<float>(rtm::vector_get_y(end(links.back(), 1.0f))));
   }
   CHECK(lowest < 3.3f);
}


TEST_CASE("A fixed joint holds two bodies as they were placed", "[physics][joints]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const pk::Entity a = AddDynamicBox(fixture, rtm::vector_set(0.0f, 2.0f, 0.0f), rtm::vector_set(0.25f));
   const pk::Entity b = AddDynamicBox(fixture, rtm::vector_set(0.6f, 2.5f, 0.0f), rtm::vector_set(0.25f));
   fixture.scene.Add<pk::FixedJoint>(b, pk::FixedJoint{.ConnectedBody = GetId(fixture, a)});

   fixture.Simulate(3.0f);

   // The two fell and tipped over together, b's offset from a turned with a.
   const pk::Transform& transformA = fixture.scene.Get<pk::Transform>(a);
   const rtm::vector4f expected = rtm::vector_add(transformA.Translation, rtm::quat_mul_vector3(rtm::vector_set(0.6f, 0.5f, 0.0f), transformA.Rotation));
   CHECK(Distance(fixture.GetPosition(b), expected) < 0.02f);
   CHECK(rtm::vector_get_y(transformA.Translation) < 1.0f);
}


TEST_CASE("A distance joint keeps its length", "[physics][joints]") {
   PhysicsFixture fixture;
   // A ball on a 1 m rod from a point in the world, starting level with it, so that it swings.
   const pk::Entity ball = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(ball).Translation = rtm::vector_set(1.0f, 6.0f, 0.0f);
   fixture.scene.Add<pk::Collider>(ball, pk::Collider{.Shape = pk::ColliderShape::Sphere, .Radius = 0.1f});
   fixture.scene.Add<pk::RigidBody>(ball);
   fixture.scene.Add<pk::DistanceJoint>(ball, pk::DistanceJoint{.ConnectedAnchor = rtm::vector_set(0.0f, 6.0f, 0.0f), .Length = 1.0f});

   for (int i = 0; i < 120; ++i) {
      fixture.physics.Update(fixture.scene, FrameTime);
      REQUIRE_THAT(Distance(fixture.GetPosition(ball), rtm::vector_set(0.0f, 6.0f, 0.0f)), WithinAbs(1.0f, 0.02f));
   }
   CHECK_THAT(fixture.scene.Get<pk::DistanceJoint>(ball).CurrentLength, WithinAbs(1.0f, 0.02f));
}


TEST_CASE("A distance joint as a rope is slack up to its maximum length", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity ball = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(ball).Translation = rtm::vector_set(0.0f, 5.5f, 0.0f);
   fixture.scene.Add<pk::Collider>(ball, pk::Collider{.Shape = pk::ColliderShape::Sphere, .Radius = 0.1f});
   fixture.scene.Add<pk::RigidBody>(ball);
   // A spring that does not pull (a frequency of zero), and a limit: a rope 2 m long, tied 0.5 m
   // above the ball.
   fixture.scene.Add<pk::DistanceJoint>(ball, pk::DistanceJoint{.ConnectedAnchor = rtm::vector_set(0.0f, 6.0f, 0.0f), .Length = 0.5f, .IsSpringEnabled = true, .SpringFrequency = 0.0f, .IsLimitEnabled = true, .MinLength = 0.0f, .MaxLength = 2.0f});

   fixture.Simulate(2.0f);

   CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(ball)), WithinAbs(4.0f, 0.03f));
}


TEST_CASE("A wheel joint's suspension and motor work", "[physics][joints]") {
   PhysicsFixture fixture;
   // A wheel on a chassis fixed in the world, its axle along X, with no ground under it, and its
   // suspension spring off: it drops to the bottom of its suspension, and its motor spins it up.
   const pk::Entity chassis = fixture.AddBox(rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   const pk::Entity wheel = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(wheel).Translation = rtm::vector_set(0.7f, 5.0f, 0.5f);
   fixture.scene.Add<pk::Collider>(wheel, pk::Collider{.Shape = pk::ColliderShape::Sphere, .Radius = 0.3f});
   fixture.scene.Add<pk::RigidBody>(wheel);
   fixture.scene.Add<pk::WheelJoint>(wheel, pk::WheelJoint{.ConnectedBody = GetId(fixture, chassis), .IsSuspensionSpringEnabled = false, .IsMotorEnabled = true, .MotorSpeed = 5.0f, .MaxMotorTorque = 100.0f});

   fixture.Simulate(3.0f);

   const rtm::vector4f position = fixture.GetPosition(wheel);
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(4.8f, 0.03f));
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(0.7f, 0.02f));
   CHECK_THAT(fixture.scene.Get<pk::WheelJoint>(wheel).CurrentSpinSpeed, WithinAbs(5.0f, 0.1f));
}


TEST_CASE("A joint waits for both of its bodies", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.25f));
   const pk::Entity anchor = fixture.scene.CreateEntity();
   fixture.scene.Get<pk::Transform>(anchor).Translation = rtm::vector_set(0.0f, 6.0f, 0.0f);
   fixture.scene.Add<pk::DistanceJoint>(box, pk::DistanceJoint{.ConnectedBody = GetId(fixture, anchor), .Length = 1.0f});

   fixture.physics.Update(fixture.scene, FrameTime);
   CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Distance));

   // The anchor gains a body: a static one, which the joint is then built to.
   fixture.scene.Add<pk::Collider>(anchor, pk::Collider{.HalfExtents = rtm::vector_set(0.1f)});
   fixture.physics.Update(fixture.scene, FrameTime);
   CHECK(fixture.physics.HasJoint(box, pk::JointType::Distance));
   fixture.Simulate(1.0f);
   CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(5.0f, 0.02f));
}


TEST_CASE("A joint is removed with its component or either of its entities", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity top = fixture.AddBox(rtm::vector_set(0.0f, 6.0f, 0.0f), rtm::vector_set(0.1f));
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.25f));
   fixture.scene.Add<pk::DistanceJoint>(box, pk::DistanceJoint{.ConnectedBody = GetId(fixture, top), .Length = 1.0f});
   fixture.Simulate(0.5f);
   REQUIRE(fixture.physics.HasJoint(box, pk::JointType::Distance));

   SECTION("Destroying the connected entity lets the body fall") {
      fixture.scene.DestroyEntity(top);
      fixture.Simulate(1.0f);
      CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Distance));
      CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 4.0f);
   }

   SECTION("Removing the component lets the body fall") {
      fixture.scene.Remove<pk::DistanceJoint>(box);
      fixture.Simulate(1.0f);
      CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Distance));
      CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 4.0f);
   }

   SECTION("Destroying the joint's own entity removes it") {
      fixture.scene.DestroyEntity(box);
      fixture.Simulate(0.5f);
      CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Distance));
      // A new entity, which may be given the destroyed one's slot, has no joint.
      const pk::Entity reused = AddDynamicBox(fixture, rtm::vector_set(3.0f, 5.0f, 0.0f), rtm::vector_set(0.25f));
      fixture.Simulate(0.5f);
      CHECK_FALSE(fixture.physics.HasJoint(reused, pk::JointType::Distance));
   }

   SECTION("Removing the connected body's collider removes it") {
      fixture.scene.Remove<pk::Collider>(top);
      fixture.Simulate(1.0f);
      CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Distance));
      CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 4.0f);
   }
}


TEST_CASE("A joint rebuilt with its body keeps its frames", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity bar = AddHingedBar(fixture);
   pk::HingeJoint& hinge = fixture.scene.Get<pk::HingeJoint>(bar);
   hinge.IsLimitEnabled = true;
   hinge.LowerAngle = -30.0f * Degree;
   hinge.UpperAngle = 30.0f * Degree;
   fixture.Simulate(2.0f);
   const float restingAngle = fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle;
   REQUIRE_THAT(restingAngle, WithinAbs(-30.0f * Degree, 2.0f * Degree));

   // Editing the collider rebuilds the body, which Box3D destroys the joint with. The joint is
   // built again in the same place, measuring from the pose it was first built in, so the bar
   // stays against its limit rather than being let down another 30 degrees.
   fixture.scene.Get<pk::Collider>(bar).Friction = 0.3f;
   fixture.Simulate(1.0f);

   REQUIRE(fixture.physics.HasJoint(bar, pk::JointType::Hinge));
   CHECK_THAT(fixture.scene.Get<pk::HingeJoint>(bar).CurrentAngle, WithinAbs(restingAngle, 2.0f * Degree));
}


TEST_CASE("A joint between two static bodies is not built", "[physics][joints]") {
   PhysicsFixture fixture;
   const pk::Entity a = fixture.AddBox(rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.scene.Add<pk::HingeJoint>(a);
   const pk::Entity b = fixture.AddBox(rtm::vector_set(2.0f, 1.0f, 0.0f), rtm::vector_set(0.5f));
   fixture.scene.Add<pk::FixedJoint>(b, pk::FixedJoint{.ConnectedBody = GetId(fixture, a)});

   fixture.Simulate(0.5f);

   CHECK_FALSE(fixture.physics.HasJoint(a, pk::JointType::Hinge));
   CHECK_FALSE(fixture.physics.HasJoint(b, pk::JointType::Fixed));
}


TEST_CASE("A joint breaks when it takes more than its break force", "[physics][joints]") {
   PhysicsFixture fixture;
   // A 125 kg box (0.5 m of water) hung from the world by a fixed joint: holding it takes about
   // 1200 N.
   const pk::Entity box = AddDynamicBox(fixture, rtm::vector_set(0.0f, 5.0f, 0.0f), rtm::vector_set(0.25f));
   fixture.scene.Add<pk::FixedJoint>(box);
   pk::JointBreakEvent broke;
   int breakCount = 0;
   const auto simulate = [&](const float seconds) {
      for (float time = 0.0f; time < seconds; time += FrameTime) {
         fixture.physics.Update(fixture.scene, FrameTime);
         for (const pk::JointBreakEvent& event : fixture.physics.GetEvents().jointBreaks) {
            broke = event;
            ++breakCount;
         }
      }
   };

   SECTION("An unbreakable joint holds") {
      simulate(1.0f);
      CHECK(breakCount == 0);
      CHECK(fixture.physics.HasJoint(box, pk::JointType::Fixed));
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(5.0f, 0.01f));
   }

   SECTION("A joint strong enough holds") {
      fixture.scene.Get<pk::FixedJoint>(box).BreakForce = 5000.0f;
      simulate(1.0f);
      CHECK(breakCount == 0);
      CHECK_FALSE(fixture.scene.Get<pk::FixedJoint>(box).IsBroken);
   }

   SECTION("A weak joint breaks, once, and the box falls") {
      fixture.scene.Get<pk::FixedJoint>(box).BreakForce = 500.0f;
      simulate(1.0f);
      CHECK(breakCount == 1);
      CHECK(broke.entity == box);
      CHECK(broke.connectedBody.IsNull());
      CHECK(broke.type == pk::JointType::Fixed);
      CHECK(fixture.scene.Get<pk::FixedJoint>(box).IsBroken);
      CHECK_FALSE(fixture.physics.HasJoint(box, pk::JointType::Fixed));
      CHECK(rtm::vector_get_y(fixture.GetPosition(box)) < 4.0f);

      // Clearing IsBroken mends it, where it was first built.
      pk::FixedJoint& joint = fixture.scene.Get<pk::FixedJoint>(box);
      joint.IsBroken = false;
      joint.BreakForce = 0.0f;
      simulate(2.0f);
      CHECK(fixture.physics.HasJoint(box, pk::JointType::Fixed));
      CHECK(breakCount == 1);
      CHECK_THAT(rtm::vector_get_y(fixture.GetPosition(box)), WithinAbs(5.0f, 0.05f));
   }
}


TEST_CASE("Joint components are saved without their runtime state", "[physics][joints]") {
   pk::ComponentRegistry components;
   pk::RegisterSceneComponents(components);
   pk::RegisterPhysicsComponents(components);

   pk::Scene original{uint64_t{1}};
   const pk::Entity door = original.CreateEntity("Door");
   const pk::Entity frame = original.CreateEntity("Frame");
   const pk::Id doorId = std::as_const(original).Get<pk::Id>(door);
   const pk::Id frameId = std::as_const(original).Get<pk::Id>(frame);
   original.Add<pk::HingeJoint>(door, pk::HingeJoint{.Anchor = rtm::vector_set(-0.5f, 0.0f, 0.0f), .ConnectedBody = frameId, .BreakTorque = 200.0f, .IsLimitEnabled = true, .LowerAngle = -1.0f, .UpperAngle = 1.5f, .CurrentAngle = 0.7f, .IsBroken = true});

   const std::filesystem::path directory = std::filesystem::current_path();
   const pk::Scene loaded = pk::DeserializeScene(pk::SerializeScene(original, components, directory), components, directory);

   const pk::Entity loadedDoor = loaded.FindEntity(doorId);
   REQUIRE(loaded.Has<pk::HingeJoint>(loadedDoor));
   const pk::HingeJoint& hinge = loaded.Get<pk::HingeJoint>(loadedDoor);
   CHECK(hinge.ConnectedBody == frameId);
   CHECK(rtm::vector_get_x(hinge.Anchor) == -0.5f);
   CHECK(hinge.BreakTorque == 200.0f);
   CHECK(hinge.IsLimitEnabled);
   CHECK(hinge.LowerAngle == -1.0f);
   CHECK(hinge.UpperAngle == 1.5f);
   // Runtime state starts afresh.
   CHECK(hinge.CurrentAngle == 0.0f);
   CHECK_FALSE(hinge.IsBroken);
}
