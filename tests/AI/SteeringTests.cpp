#include "Pikzel/AI/AiSystems.h"
#include "Pikzel/AI/Steering.h"
#include "Pikzel/AI/SteeringAgent.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/Scene.h"

#include "Gameplay/GameplayTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float FrameTime = 1.0f / 60.0f;


// An agent at the origin, with nothing round it.
struct SteeringFixture : GameplayFixture {
   pk::Scene& scene = world.GetScene();
   pk::Entity agent;

   SteeringFixture() {
      pk::AddAiSystems(world);
      agent = scene.CreateEntity("Agent");
      scene.Add<pk::SteeringAgent>(agent);
      // The first frame only builds the physics world.
      Run(1);
   }

   // Added walls have no bodies until physics next runs.
   void AddWall(const rtm::vector4f position, const rtm::vector4f halfExtents, const uint32_t layer = pk::CollisionLayer::Static) {
      const pk::Entity entity = scene.CreateEntity("Wall");
      scene.Get<pk::Transform>(entity).Translation = position;
      scene.Add<pk::Collider>(entity, pk::Collider{.HalfExtents = halfExtents, .Layer = layer});
      Run(1);
   }

   pk::SteeringAgent& GetAgent() {
      return scene.Get<pk::SteeringAgent>(agent);
   }

   rtm::vector4f GetPosition() {
      return scene.ComputeWorldTransform(agent).Translation;
   }

   void SteerTo(const rtm::vector4f goal, const rtm::vector4f velocity = rtm::vector_zero()) {
      GetAgent().HasGoal = true;
      GetAgent().Goal = goal;
      GetAgent().GoalVelocity = velocity;
   }

   float GetDistanceToGoal() {
      return rtm::vector_distance3(GetPosition(), GetAgent().Goal);
   }

   void Run(const int frameCount, const float frameTime = FrameTime) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, frameTime);
      }
   }
};

}


TEST_CASE("Ways round start with the smallest turn, upwards", "[ai][steering]") {
   const rtm::vector4f direction = GENERATE(rtm::vector_set(0.0f, 0.0f, -1.0f), rtm::vector_set(0.6f, 0.0f, 0.8f), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.0f, -1.0f, 0.0f));
   const auto ways = pk::ComputeAvoidDirections(direction);

   for (size_t i = 0; i < ways.size(); ++i) {
      const float turn = static_cast<float>(1 + i / 8) * std::numbers::pi_v<float> / 6.0f;
      CHECK_THAT(rtm::vector_length3(ways[i]), WithinAbs(1.0f, 1e-4f));
      CHECK_THAT(rtm::vector_dot3(ways[i], direction), WithinAbs(std::cos(turn), 1e-4f));
      CHECK(rtm::vector_get_y(ways[i]) <= rtm::vector_get_y(ways[i / 8 * 8]) + 1e-4f);
   }
}


TEST_CASE("Sliding along a surface loses only the way into it", "[ai][steering]") {
   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);
   CHECK(rtm::vector_all_near_equal3(pk::SlideAlong(rtm::vector_set(2.0f, -3.0f, 1.0f), up), rtm::vector_set(2.0f, 0.0f, 1.0f), 1e-5f));
   CHECK(rtm::vector_all_near_equal3(pk::SlideAlong(rtm::vector_set(2.0f, 3.0f, 1.0f), up), rtm::vector_set(2.0f, 3.0f, 1.0f), 1e-5f));
}


TEST_CASE("An agent without a goal stays where it is", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.Run(30);
   CHECK(rtm::vector_length3(fixture.GetPosition()) == 0.0f);

   // Moving, it brakes: 10 m/s is lost in half a second at 20 m/s^2.
   fixture.GetAgent().Velocity = rtm::vector_set(10.0f, 0.0f, 0.0f);
   fixture.Run(35);
   CHECK(rtm::vector_length3(fixture.GetAgent().Velocity) == 0.0f);
   CHECK_THAT(rtm::vector_get_x(fixture.GetPosition()), WithinAbs(2.5f, 0.01f));
}


TEST_CASE("An agent arrives without overshooting or breaking its limits", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.GetAgent().ArriveDistance = GENERATE(0.0f, 0.5f, 3.0f, 10.0f);
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -20.0f));

   float furthest = 0.0f;
   float topSpeed = 0.0f;
   rtm::vector4f previous = rtm::vector_zero();
   for (int frame = 0; frame < 480; ++frame) {
      fixture.Run(1);
      const rtm::vector4f velocity = fixture.GetAgent().Velocity;
      REQUIRE(rtm::vector_length3(velocity) <= 11.001f);
      REQUIRE(rtm::vector_distance3(velocity, previous) <= 20.0f * FrameTime + 0.001f);
      previous = velocity;
      topSpeed = std::max<float>(topSpeed, rtm::vector_length3(velocity));
      furthest = std::max<float>(furthest, -rtm::vector_get_z(fixture.GetPosition()));
   }
   CHECK_THAT(topSpeed, WithinAbs(11.0f, 0.01f));
   CHECK(furthest <= 20.01f);
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
   CHECK_FALSE(fixture.GetAgent().IsBlocked);
}


TEST_CASE("An agent keeps up with a moving goal", "[ai][steering]") {
   SteeringFixture fixture;
   const rtm::vector4f velocity = rtm::vector_set(8.0f, 0.0f, 0.0f);
   rtm::vector4f goal = rtm::vector_set(0.0f, 3.0f, -5.0f);
   for (int frame = 0; frame < 300; ++frame) {
      goal = rtm::vector_add(goal, rtm::vector_mul(velocity, FrameTime));
      fixture.SteerTo(goal, velocity);
      fixture.Run(1);
   }
   // Level with it, but for the frame between the goal being given and acted on.
   CHECK(fixture.GetDistanceToGoal() < 0.2f);
   CHECK(rtm::vector_all_near_equal3(fixture.GetAgent().Velocity, velocity, 0.1f));
}


TEST_CASE("An agent finds its way over a wall", "[ai][steering]") {
   SteeringFixture fixture;
   // 8 m high and too wide to go round.
   fixture.AddWall(rtm::vector_set(0.0f, 0.0f, -10.0f), rtm::vector_set(50.0f, 4.0f, 0.5f));
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -20.0f));

   float highest = 0.0f;
   for (int frame = 0; frame < 480; ++frame) {
      fixture.Run(1);
      highest = std::max<float>(highest, rtm::vector_get_y(fixture.GetPosition()));
      CHECK_FALSE(fixture.GetAgent().IsBlocked);
   }
   CHECK(highest > 4.3f);
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
}


TEST_CASE("A wall beyond the goal is not in the way", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.AddWall(rtm::vector_set(0.0f, 0.0f, -11.0f), rtm::vector_set(50.0f, 50.0f, 0.5f));
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -10.0f));
   for (int frame = 0; frame < 300; ++frame) {
      fixture.Run(1);
      REQUIRE_THAT(rtm::vector_get_y(fixture.GetPosition()), WithinAbs(0.0f, 0.001f));
   }
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
}


TEST_CASE("An agent settles at a goal near or inside something", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.GetAgent().IsAvoiding = GENERATE(true, false);
   // A floor with its top at y = -2. The agent's radius is 0.3 m, so only the highest goals can be
   // reached. It comes from above, and from low down at one side.
   fixture.AddWall(rtm::vector_set(0.0f, -3.0f, 0.0f), rtm::vector_set(50.0f, 1.0f, 50.0f));
   const float height = GENERATE(-0.8f, -0.3f, 0.0f, 0.15f, 0.29f, 0.3f, 0.305f, 0.32f, 0.5f);
   const rtm::vector4f start = GENERATE(rtm::vector_set(0.0f, 3.0f, 0.0f), rtm::vector_set(0.0f, 0.0f, 0.0f), rtm::vector_set(0.0f, -1.6f, 0.0f));
   const rtm::vector4f goal = rtm::vector_set(0.0f, -2.0f + height, GENERATE(0.0f, -6.0f));
   fixture.scene.Get<pk::Transform>(fixture.agent).Translation = start;
   fixture.SteerTo(goal);
   fixture.Run(360);

   // Still, and as near as it fits.
   const rtm::vector4f settled = fixture.GetPosition();
   CAPTURE(height, fixture.GetAgent().IsAvoiding, rtm::vector_get_y(start), rtm::vector_get_z(goal), rtm::vector_get_y(settled), rtm::vector_get_z(settled));
   float furthestMoved = 0.0f;
   for (int frame = 0; frame < 120; ++frame) {
      fixture.Run(1);
      furthestMoved = std::max<float>(furthestMoved, rtm::vector_distance3(fixture.GetPosition(), settled));
   }
   CHECK(furthestMoved < 0.02f);
   CHECK_THAT(rtm::vector_get_z(settled), WithinAbs(rtm::vector_get_z(goal), 0.05f));
   CHECK_THAT(rtm::vector_get_y(settled), WithinAbs(-2.0f + std::max(height, 0.31f), 0.03f));
}


TEST_CASE("An agent that is not avoiding is stopped by a wall", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.GetAgent().IsAvoiding = false;
   // Thinner than the agent moves in a frame.
   fixture.GetAgent().MaxSpeed = 60.0f;
   fixture.GetAgent().MaxAcceleration = 600.0f;
   fixture.AddWall(rtm::vector_set(0.0f, 0.0f, -10.0f), rtm::vector_set(50.0f, 50.0f, 0.05f));

   SECTION("Head on") {
      fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -20.0f));
      fixture.Run(120);
      CHECK(fixture.GetAgent().IsBlocked);
      CHECK_THAT(rtm::vector_get_x(fixture.GetPosition()), WithinAbs(0.0f, 0.01f));
   }
   SECTION("At a slant, it slides along") {
      fixture.SteerTo(rtm::vector_set(20.0f, 0.0f, -20.0f));
      fixture.Run(300);
      CHECK_THAT(rtm::vector_get_x(fixture.GetPosition()), WithinAbs(20.0f, 0.1f));
   }
   // Its radius from the wall's near side.
   CHECK_THAT(rtm::vector_get_z(fixture.GetPosition()), WithinAbs(-9.65f, 0.03f));
}


TEST_CASE("An agent pressed along a floor does not sink into it", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.GetAgent().IsAvoiding = GENERATE(true, false);
   fixture.AddWall(rtm::vector_set(0.0f, -1.5f, 0.0f), rtm::vector_set(50.0f, 1.0f, 50.0f));
   // From a goal that skims the floor to one far below it, always the same way ahead.
   const float depth = GENERATE(0.001f, 0.01f, 0.1f, 0.5f, 2.0f, 10.0f);
   const float speed = GENERATE(0.5f, 4.0f);
   for (int frame = 0; frame < 600; ++frame) {
      const float z = 2.0f + speed * static_cast<float>(frame) * FrameTime;
      fixture.SteerTo(rtm::vector_set(0.0f, -0.2f - depth, z), rtm::vector_set(0.0f, 0.0f, speed));
      fixture.Run(1);
      // Touching the floor, it is at -0.2. Box3D lets things go 5 mm into each other before they
      // count as touching, so a goal that skims the floor may take it that far in, but no further.
      const float height = rtm::vector_get_y(fixture.GetPosition());
      CAPTURE(depth, speed, frame, height);
      REQUIRE(height > -0.205f);
      // Pressed on it harder, it is held clear.
      REQUIRE((height > -0.2f || depth < 0.1f || frame < 300));
   }
   CHECK(rtm::vector_get_z(fixture.GetPosition()) > 1.0f + speed * 9.0f);
}


TEST_CASE("An agent shut in a box stays in it", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.GetAgent().IsAvoiding = GENERATE(true, false);
   for (const float side : {-2.0f, 2.0f}) {
      fixture.AddWall(rtm::vector_set(side, 0.0f, 0.0f), rtm::vector_set(0.1f, 2.1f, 2.1f));
      fixture.AddWall(rtm::vector_set(0.0f, side, 0.0f), rtm::vector_set(2.1f, 0.1f, 2.1f));
      fixture.AddWall(rtm::vector_set(0.0f, 0.0f, side), rtm::vector_set(2.1f, 2.1f, 0.1f));
   }
   // Towards each corner in turn, to be stopped by three walls at once.
   for (int corner = 0; corner < 8; ++corner) {
      fixture.SteerTo(rtm::vector_set(corner & 1 ? 30.0f : -30.0f, corner & 2 ? 30.0f : -30.0f, corner & 4 ? 30.0f : -30.0f));
      for (int frame = 0; frame < 60; ++frame) {
         fixture.Run(1);
         const rtm::vector4f position = rtm::vector_abs(fixture.GetPosition());
         REQUIRE(rtm::vector_all_less_equal3(position, rtm::vector_set(1.605f)));
      }
   }
}


TEST_CASE("An agent put inside something can get out", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.AddWall(rtm::vector_zero(), rtm::vector_set(1.0f));
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -5.0f));
   fixture.Run(240);
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
}


TEST_CASE("An agent goes through what is not scenery", "[ai][steering]") {
   SteeringFixture fixture;
   fixture.AddWall(rtm::vector_set(0.0f, 0.0f, -5.0f), rtm::vector_set(1.0f), pk::CollisionLayer::Debris);
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -10.0f));
   for (int frame = 0; frame < 240; ++frame) {
      fixture.Run(1);
      REQUIRE_THAT(rtm::vector_get_y(fixture.GetPosition()), WithinAbs(0.0f, 0.001f));
   }
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
}


TEST_CASE("An agent steers in world space under a parent", "[ai][steering]") {
   SteeringFixture fixture;
   const pk::Entity parent = fixture.scene.CreateEntity("Parent");
   pk::Transform& transform = fixture.scene.Get<pk::Transform>(parent);
   transform.Translation = rtm::vector_set(3.0f, 1.0f, 0.0f);
   transform.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.0f);
   transform.Scale = rtm::vector_set(2.0f);
   fixture.scene.SetParent(fixture.agent, parent);
   fixture.SteerTo(rtm::vector_set(0.0f, 0.0f, -10.0f));
   fixture.Run(240);
   CHECK(fixture.GetDistanceToGoal() < 0.05f);
}


TEST_CASE("An agent takes nearly the same path at any frame rate", "[ai][steering]") {
   // Over a wall, compared every tenth of a second.
   SteeringFixture slow;
   SteeringFixture fast;
   for (SteeringFixture* fixture : {&slow, &fast}) {
      fixture->AddWall(rtm::vector_set(0.0f, 0.0f, -10.0f), rtm::vector_set(50.0f, 4.0f, 0.5f));
      fixture->SteerTo(rtm::vector_set(0.0f, 0.0f, -20.0f));
   }
   float furthestApart = 0.0f;
   for (int step = 0; step < 50; ++step) {
      slow.Run(3, 1.0f / 30.0f);
      fast.Run(12, 1.0f / 120.0f);
      furthestApart = std::max<float>(furthestApart, rtm::vector_distance3(slow.GetPosition(), fast.GetPosition()));
   }
   CHECK(furthestApart < 0.5f);
   CHECK(slow.GetDistanceToGoal() < 0.05f);
   CHECK(fast.GetDistanceToGoal() < 0.05f);
}
