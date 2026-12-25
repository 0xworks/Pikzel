#include "Pikzel/Scene/Scene.h"
#include "PikzelEd/GroupTransform.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_QuarterTurn = 1.57079633f;


void
CheckVector(const rtm::vector4f& actual, const float x, const float y, const float z) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(x, 1e-4));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(y, 1e-4));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(z, 1e-4));
}


// Not overloads, since RTM's vectors and quaternions are the same type on some platforms.
bool
AreVectorsSame(const rtm::vector4f& a, const rtm::vector4f& b) {
   return rtm::vector_all_equal3(a, b);
}


bool
AreRotationsSame(const rtm::quatf& a, const rtm::quatf& b) {
   return rtm::vector_all_equal(rtm::quat_to_vector(a), rtm::quat_to_vector(b));
}


// A pivot at (1, 0, 0), and an entity 2 along X from it, under a parent that is moved, turned and
// stretched, so that nothing about its own Transform is round.
struct Group {
   pk::Scene scene{1};
   pk::Entity pivot = scene.CreateEntity("Pivot");
   pk::Entity parent = scene.CreateEntity("Parent");
   pk::Entity other = scene.CreateEntity("Other", parent);
   pk::GroupTransform group;
   pk::Transform pivotWorld;
   pk::Transform otherStart;

   Group() {
      scene.Get<pk::Transform>(pivot).Translation = rtm::vector_set(1.0f, 0.0f, 0.0f);
      scene.Get<pk::Transform>(parent) = {.Translation = rtm::vector_set(0.3f, -2.0f, 5.0f), .Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.7f), .Scale = rtm::vector_set(3.0f)};
      const pk::Transform world = {.Translation = rtm::vector_set(3.0f, 0.0f, 0.0f), .Scale = rtm::vector_set(1.0f, 2.0f, 1.0f)};
      scene.Get<pk::Transform>(other) = pk::RelativeTransform(world, scene.ComputeWorldTransform(parent), world);
      otherStart = scene.Get<pk::Transform>(other);
      group.Begin(scene, std::array{pivot, other}, pivot);
      pivotWorld = group.GetPivotStart();
   }
};

}


TEST_CASE("Moving a group moves every entity alike, changing nothing else", "[Editor][GroupTransform]") {
   Group test;
   test.pivotWorld.Translation = rtm::vector_set(1.0f, 4.0f, -2.0f);
   test.group.Apply(test.scene, test.pivotWorld);
   CheckVector(test.scene.ComputeWorldTransform(test.pivot).Translation, 1.0f, 4.0f, -2.0f);
   CheckVector(test.scene.ComputeWorldTransform(test.other).Translation, 3.0f, 4.0f, -2.0f);
   // Exactly, not just nearly.
   CHECK(AreRotationsSame(test.scene.Get<pk::Transform>(test.other).Rotation, test.otherStart.Rotation));
   CHECK(AreVectorsSame(test.scene.Get<pk::Transform>(test.other).Scale, test.otherStart.Scale));
}


TEST_CASE("Turning a group swings the others around the pivot", "[Editor][GroupTransform]") {
   Group test;
   const pk::Transform pivotStart = test.scene.Get<pk::Transform>(test.pivot);
   test.pivotWorld.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), s_QuarterTurn);
   test.group.Apply(test.scene, test.pivotWorld);
   const pk::Transform world = test.scene.ComputeWorldTransform(test.other);
   CheckVector(world.Translation, 1.0f, 2.0f, 0.0f);
   CHECK_THAT(std::abs(rtm::quat_dot(world.Rotation, test.pivotWorld.Rotation)), WithinAbs(1.0, 1e-4));
   CHECK(AreVectorsSame(test.scene.Get<pk::Transform>(test.other).Scale, test.otherStart.Scale));
   CHECK(AreVectorsSame(test.scene.Get<pk::Transform>(test.pivot).Translation, pivotStart.Translation));
}


TEST_CASE("Scaling a group spreads the others out from the pivot", "[Editor][GroupTransform]") {
   Group test;
   test.pivotWorld.Scale = rtm::vector_set(2.0f, 3.0f, 1.0f);
   test.group.Apply(test.scene, test.pivotWorld);
   pk::Transform world = test.scene.ComputeWorldTransform(test.other);
   CheckVector(world.Translation, 5.0f, 0.0f, 0.0f);
   CheckVector(world.Scale, 2.0f, 6.0f, 1.0f);
   CHECK(AreRotationsSame(test.scene.Get<pk::Transform>(test.other).Rotation, test.otherStart.Rotation));

   // Down to nothing, and back within the same drag.
   test.pivotWorld.Scale = rtm::vector_zero();
   test.group.Apply(test.scene, test.pivotWorld);
   CheckVector(test.scene.ComputeWorldTransform(test.other).Translation, 1.0f, 0.0f, 0.0f);
   test.pivotWorld.Scale = rtm::vector_set(1.0f);
   test.pivotWorld.Translation = rtm::vector_set(1.0f, 1.0f, 0.0f);
   test.group.Apply(test.scene, test.pivotWorld);
   world = test.scene.ComputeWorldTransform(test.other);
   CheckVector(world.Translation, 3.0f, 1.0f, 0.0f);
}


TEST_CASE("A pivot that is a descendant of a moved entity is carried along", "[Editor][GroupTransform]") {
   pk::Scene scene(1);
   const pk::Entity parent = scene.CreateEntity("Parent");
   const pk::Entity child = scene.CreateEntity("Child", parent);
   scene.Get<pk::Transform>(child).Translation = rtm::vector_set(2.0f, 0.0f, 0.0f);
   pk::GroupTransform group;
   group.Begin(scene, std::array{parent}, child);
   pk::Transform pivot = group.GetPivotStart();
   pivot.Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 2.0f * s_QuarterTurn);
   group.Apply(scene, pivot);
   CheckVector(scene.ComputeWorldTransform(child).Translation, 2.0f, 0.0f, 0.0f);
   CheckVector(scene.ComputeWorldTransform(parent).Translation, 4.0f, 0.0f, 0.0f);
}


TEST_CASE("A pivot with no size on an axis can still be scaled on the others", "[Editor][GroupTransform]") {
   pk::Scene scene(1);
   const pk::Entity flat = scene.CreateEntity("Flat");
   scene.Get<pk::Transform>(flat).Scale = rtm::vector_set(1.0f, 0.0f, 1.0f);
   const pk::Entity other = scene.CreateEntity("Other");
   scene.Get<pk::Transform>(other).Translation = rtm::vector_set(1.0f, 1.0f, 0.0f);
   pk::GroupTransform group;
   group.Begin(scene, std::array{flat, other}, flat);
   pk::Transform pivot = group.GetPivotStart();
   pivot.Scale = rtm::vector_set(2.0f, 0.0f, 1.0f);
   group.Apply(scene, pivot);
   CheckVector(scene.ComputeWorldTransform(other).Translation, 2.0f, 1.0f, 0.0f);
   CheckVector(scene.ComputeWorldTransform(other).Scale, 2.0f, 1.0f, 1.0f);
   CheckVector(scene.ComputeWorldTransform(flat).Scale, 2.0f, 0.0f, 1.0f);
}
