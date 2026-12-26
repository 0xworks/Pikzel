#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/AI/Sight.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include "Gameplay/GameplayTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <numbers>
#include <utility>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;
constexpr float Pi = std::numbers::pi_v<float>;


// A flat ground, and a watcher 1.5 m above it, at the origin, looking along -Z.
struct SightFixture : GameplayFixture {
   pk::Scene& scene = world.GetScene();
   pk::Entity watcher;

   SightFixture() {
      pk::AddAiSystems(world);
      AddBox("Ground", rtm::vector_set(0.0f, -0.5f, 0.0f), rtm::vector_set(50.0f, 0.5f, 50.0f));
      watcher = scene.CreateEntity("Watcher");
      scene.Get<pk::Transform>(watcher).Translation = rtm::vector_set(0.0f, 1.5f, 0.0f);
      scene.Add<pk::Sight>(watcher);
   }

   pk::Entity AddBox(const char* name, const rtm::vector4f position, const rtm::vector4f halfExtents, const uint32_t layer = pk::CollisionLayer::Static) {
      const pk::Entity entity = scene.CreateEntity(name);
      scene.Get<pk::Transform>(entity).Translation = position;
      scene.Add<pk::Collider>(entity, pk::Collider{.HalfExtents = halfExtents, .Layer = layer});
      return entity;
   }

   // A character standing on the ground, which the watcher looks for. The points looked for are
   // 0.6, 1.05 and 1.5 m up.
   pk::Entity AddTarget(const float x, const float z) {
      const pk::Entity entity = AddCharacter("Target", x, z);
      Watch(entity);
      return entity;
   }

   pk::Entity AddCharacter(const char* name, const float x, const float z) {
      const pk::Entity entity = scene.CreateEntity(name);
      scene.Get<pk::Transform>(entity).Translation = rtm::vector_set(x, 0.0f, z);
      scene.Add<pk::CharacterController>(entity, pk::CharacterController{.Radius = 0.3f, .Height = 1.8f, .StepHeight = 0.3f});
      return entity;
   }

   void Watch(const pk::Entity target) {
      GetSight().Target = scene.Get<const pk::Id>(target);
   }

   pk::Sight& GetSight() {
      return scene.Get<pk::Sight>(watcher);
   }

   void Run(const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, FrameTime);
      }
   }
};

}


TEST_CASE("Sight sees a target in the open", "[ai][sight]") {
   SightFixture fixture;
   fixture.AddTarget(0.0f, -10.0f);
   CHECK(fixture.GetSight().TimeSinceSeen < 0.0f);

   fixture.Run(5);
   const pk::Sight& sight = fixture.GetSight();
   CHECK(sight.IsTargetVisible);
   CHECK(sight.VisibleShare == 1.0f);
   CHECK(sight.TimeSinceSeen == 0.0f);
   CHECK_THAT(rtm::vector_get_z(sight.LastSeenPosition), WithinAbs(-10.0f, 0.01f));
   CHECK_THAT(rtm::vector_length3(sight.LastSeenVelocity), WithinAbs(0.0f, 0.05f));
}


TEST_CASE("Sight without a target sees nothing", "[ai][sight]") {
   SightFixture fixture;
   fixture.Run(5);
   CHECK_FALSE(fixture.GetSight().IsTargetVisible);
   CHECK(fixture.GetSight().VisibleShare == 0.0f);
   CHECK(fixture.GetSight().TimeSinceSeen < 0.0f);
}


TEST_CASE("Sight reaches as far as its range", "[ai][sight]") {
   SightFixture fixture;
   fixture.AddTarget(0.0f, -10.0f);

   fixture.GetSight().Range = 9.5f;
   fixture.Run(5);
   CHECK_FALSE(fixture.GetSight().IsTargetVisible);

   fixture.GetSight().Range = 10.5f;
   fixture.Run(1);
   CHECK(fixture.GetSight().IsTargetVisible);
}


TEST_CASE("Sight sees only within its cone", "[ai][sight]") {
   SightFixture fixture;
   // 45 degrees to the right.
   fixture.AddTarget(7.0f, -7.0f);

   fixture.GetSight().ConeAngle = 80.0f * Pi / 180.0f;
   fixture.Run(5);
   CHECK_FALSE(fixture.GetSight().IsTargetVisible);

   fixture.GetSight().ConeAngle = 100.0f * Pi / 180.0f;
   fixture.Run(1);
   CHECK(fixture.GetSight().IsTargetVisible);

   // The cone turns with the entity: facing the other way, the target is behind it.
   fixture.scene.Get<pk::Transform>(fixture.watcher).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), Pi);
   fixture.Run(1);
   CHECK_FALSE(fixture.GetSight().IsTargetVisible);
}


TEST_CASE("Sight with a full turn sees directly behind", "[ai][sight]") {
   SightFixture fixture;
   fixture.AddTarget(0.0f, 10.0f);
   fixture.GetSight().ConeAngle = 2.0f * Pi;
   fixture.Run(5);
   CHECK(fixture.GetSight().VisibleShare == 1.0f);
}


TEST_CASE("A wall hides the target, from the first frame", "[ai][sight]") {
   SightFixture fixture;
   fixture.AddTarget(0.0f, -10.0f);
   fixture.AddBox("Wall", rtm::vector_set(0.0f, 2.0f, -5.0f), rtm::vector_set(3.0f, 2.0f, 0.1f));

   // On the first frame, the wall has no body yet to stop a ray.
   for (int frame = 0; frame < 5; ++frame) {
      fixture.Run(1);
      CHECK_FALSE(fixture.GetSight().IsTargetVisible);
      CHECK(fixture.GetSight().TimeSinceSeen < 0.0f);
   }

   const pk::SightLines lines = pk::LookForTarget(fixture.scene, fixture.world.GetPhysics(), fixture.watcher, fixture.GetSight());
   REQUIRE(lines.count == 3);
   for (const pk::SightLine& line : lines.Get()) {
      CHECK(line.result == pk::SightResult::Blocked);
      CHECK_THAT(rtm::vector_get_z(line.to), WithinAbs(-4.9f, 0.01f));
   }
}


TEST_CASE("A low wall hides part of a standing target, and all of a crouched one", "[ai][sight]") {
   SightFixture fixture;
   const pk::Entity target = fixture.AddTarget(0.0f, -10.0f);
   fixture.AddBox("Low Wall", rtm::vector_set(0.0f, 0.5f, -9.0f), rtm::vector_set(3.0f, 0.5f, 0.1f));

   fixture.Run(5);
   CHECK(fixture.GetSight().IsTargetVisible);
   CHECK_THAT(fixture.GetSight().VisibleShare, WithinAbs(2.0f / 3.0f, 0.001f));

   fixture.scene.Get<pk::CharacterController>(target).Height = 0.8f;
   fixture.Run(1);
   CHECK_FALSE(fixture.GetSight().IsTargetVisible);
   CHECK(fixture.GetSight().VisibleShare == 0.0f);
}


TEST_CASE("Characters and debris do not block sight", "[ai][sight]") {
   SightFixture fixture;
   fixture.AddTarget(0.0f, -10.0f);
   fixture.AddCharacter("Bystander", 0.0f, -5.0f);
   fixture.AddBox("Rubble", rtm::vector_set(0.0f, 1.0f, -7.0f), rtm::vector_set(1.0f), pk::CollisionLayer::Debris);
   fixture.Run(5);
   CHECK(fixture.GetSight().VisibleShare == 1.0f);
}


TEST_CASE("Colliders of the watcher and the target do not block sight", "[ai][sight]") {
   SightFixture fixture;
   fixture.scene.Add<pk::Collider>(fixture.watcher, pk::Collider{.HalfExtents = rtm::vector_set(0.5f)});
   const pk::Entity crate = fixture.AddBox("Crate", rtm::vector_set(0.0f, 0.5f, -10.0f), rtm::vector_set(0.5f), pk::CollisionLayer::Default);
   fixture.Watch(crate);
   fixture.Run(5);
   CHECK(fixture.GetSight().VisibleShare == 1.0f);
}


TEST_CASE("Sight reports how the target was moving", "[ai][sight]") {
   SightFixture fixture;

   SECTION("A character") {
      const pk::Entity target = fixture.AddTarget(0.0f, -10.0f);
      fixture.Run(5);
      for (int frame = 0; frame < 30; ++frame) {
         pk::Transform& transform = fixture.scene.Get<pk::Transform>(target);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(3.0f * FrameTime, 0.0f, 0.0f));
         fixture.Run(1);
      }
   }
   SECTION("A rigid body") {
      const pk::Entity ball = fixture.AddBox("Ball", rtm::vector_set(0.0f, 3.0f, -10.0f), rtm::vector_set(0.2f), pk::CollisionLayer::Default);
      fixture.scene.Add<pk::RigidBody>(ball);
      fixture.Watch(ball);
      fixture.Run(1);
      fixture.world.GetPhysics().SetLinearVelocity(ball, rtm::vector_set(3.0f, 0.0f, 0.0f));
      fixture.Run(5);
   }

   SECTION("A character walking on a moving platform") {
      const pk::Entity target = fixture.AddTarget(0.0f, -10.0f);
      const pk::Entity platform = fixture.AddBox("Platform", rtm::vector_set(0.0f, -0.05f, -10.0f), rtm::vector_set(3.0f, 0.1f, 3.0f));
      fixture.scene.Add<pk::RigidBody>(platform, pk::RigidBody{.Type = pk::BodyType::Kinematic});
      // Its velocity in the world counts, not the 2 m/s it walks forwards over the platform.
      fixture.Run(30);
      for (int frame = 0; frame < 30; ++frame) {
         for (const auto& [entity, speed] : {std::pair{target, 3.0f}, std::pair{platform, 1.0f}}) {
            pk::Transform& transform = fixture.scene.Get<pk::Transform>(entity);
            transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(speed * FrameTime, 0.0f, 0.0f));
         }
         fixture.Run(1);
      }
      CHECK_THAT(fixture.scene.Get<pk::CharacterController>(target).GroundVelocity.x, WithinAbs(2.0f, 0.1f));
   }

   REQUIRE(fixture.GetSight().IsTargetVisible);
   CHECK_THAT(rtm::vector_get_x(fixture.GetSight().LastSeenVelocity), WithinAbs(3.0f, 0.1f));
}


TEST_CASE("Sight remembers where it last saw a target it has lost", "[ai][sight]") {
   SightFixture fixture;
   const pk::Entity target = fixture.AddTarget(2.0f, -10.0f);
   fixture.Run(5);
   REQUIRE(fixture.GetSight().IsTargetVisible);

   SECTION("Out of sight") {
      fixture.GetSight().Range = 1.0f;
   }
   SECTION("Destroyed") {
      fixture.scene.DestroyEntity(target);
   }

   fixture.Run(30);
   const pk::Sight& sight = fixture.GetSight();
   CHECK_FALSE(sight.IsTargetVisible);
   CHECK(sight.VisibleShare == 0.0f);
   CHECK_THAT(sight.TimeSinceSeen, WithinAbs(0.5f, 0.01f));
   CHECK_THAT(rtm::vector_get_x(sight.LastSeenPosition), WithinAbs(2.0f, 0.01f));
   CHECK_THAT(rtm::vector_get_z(sight.LastSeenPosition), WithinAbs(-10.0f, 0.01f));
}
