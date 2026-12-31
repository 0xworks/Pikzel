#include "Pikzel/Physics/PhysicsWorld.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Transform.h"

#include "PhysicsTestUtils.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

// The ragdoll API of PhysicsWorld (see "Ragdolls" in PhysicsWorld.h): bodies built from a
// definition placed in the world, kinematic and dynamic, joints, springs and queries.

namespace {

constexpr float FrameTime = 1.0f / 60.0f;
constexpr float Pi = std::numbers::pi_v<float>;


pk::RagdollBone
MakeBone(std::string joint, std::string parent, const pk::RagdollShape& shape) {
   return pk::RagdollBone{.joint = std::move(joint), .parent = std::move(parent), .shape = shape};
}


pk::RagdollShape
MakeCapsule(const std::array<float, 3> center, const std::array<float, 3> axis, const float radius, const float halfLength) {
   return pk::RagdollShape{.type = pk::RagdollShapeType::Capsule, .center = center, .axis = axis, .radius = radius, .halfLength = halfLength};
}


pk::RagdollJoint
MakeBall(const std::array<float, 3> axis, const float coneAngle, const float twist) {
   return pk::RagdollJoint{.type = pk::RagdollJointType::Ball, .axis = axis, .coneAngle = coneAngle, .lowerTwistAngle = -twist, .upperTwistAngle = twist};
}


pk::RagdollJoint
MakeHinge(const std::array<float, 3> axis, const float lower, const float upper) {
   return pk::RagdollJoint{.type = pk::RagdollJointType::Hinge, .axis = axis, .lowerAngle = lower, .upperAngle = upper};
}


// A small humanoid, standing in a T pose facing +Z, with its joints' frames unturned (every joint's
// rotation is the identity in the bind pose, so each bone's bind rotation relative to its parent
// is the identity too). Joint positions, relative to the hips, are in Humanoid::offsets.
struct Humanoid {
   pk::RagdollDefinition definition;
   std::vector<rtm::vector4f> offsets;
};


Humanoid
MakeHumanoid() {
   Humanoid humanoid;
   auto& bones = humanoid.definition.bones;
   const auto add = [&](pk::RagdollBone bone, const rtm::vector4f offset) {
      bones.push_back(std::move(bone));
      humanoid.offsets.push_back(offset);
   };
   // Torso capsules lie across the body, as fitting makes them.
   add(MakeBone("Hips", "", MakeCapsule({0.0f, 0.05f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.12f, 0.08f)), rtm::vector_set(0.0f, 0.0f, 0.0f));
   pk::RagdollBone spine = MakeBone("Spine", "Hips", MakeCapsule({0.0f, 0.15f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.12f, 0.1f));
   spine.constraint = MakeBall({0.0f, 1.0f, 0.0f}, 0.6f, 0.3f);
   add(spine, rtm::vector_set(0.0f, 0.2f, 0.0f));
   pk::RagdollBone neck = MakeBone("Neck", "Spine", {.type = pk::RagdollShapeType::Sphere, .center = {0.0f, 0.12f, 0.0f}, .radius = 0.1f});
   neck.constraint = MakeBall({0.0f, 1.0f, 0.0f}, 0.5f, 0.3f);
   add(neck, rtm::vector_set(0.0f, 0.5f, 0.0f));
   for (const float side : {1.0f, -1.0f}) {
      const std::string name = side > 0.0f ? "Left" : "Right";
      // The hip's cone is aimed down and forwards, off the leg's bind direction (coneAxis).
      pk::RagdollBone upLeg = MakeBone(name + "UpLeg", "Hips", MakeCapsule({0.0f, -0.2f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.07f, 0.15f));
      upLeg.constraint = MakeBall({0.0f, -1.0f, 0.0f}, 1.0f, 0.2f);
      upLeg.constraint.coneAxis = std::array{0.0f, -std::sqrt(0.5f), std::sqrt(0.5f)};
      add(upLeg, rtm::vector_set(0.1f * side, -0.05f, 0.0f));
      // A positive angle about +X turns the shin backwards, as a knee bends.
      pk::RagdollBone leg = MakeBone(name + "Leg", name + "UpLeg", MakeCapsule({0.0f, -0.22f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.06f, 0.16f));
      leg.constraint = MakeHinge({1.0f, 0.0f, 0.0f}, 0.0f, 2.4f);
      add(leg, rtm::vector_set(0.1f * side, -0.5f, 0.0f));
      pk::RagdollBone arm = MakeBone(name + "Arm", "Spine", MakeCapsule({0.14f * side, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.05f, 0.1f));
      arm.constraint = MakeBall({side, 0.0f, 0.0f}, 1.2f, 0.3f);
      add(arm, rtm::vector_set(0.2f * side, 0.45f, 0.0f));
      pk::RagdollBone foreArm = MakeBone(name + "ForeArm", name + "Arm", MakeCapsule({0.13f * side, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.045f, 0.1f));
      foreArm.constraint = MakeHinge({0.0f, -side, 0.0f}, 0.0f, 2.5f);
      add(foreArm, rtm::vector_set(0.48f * side, 0.45f, 0.0f));
   }
   humanoid.definition.jointFriction = 2.0f;
   return humanoid;
}


// The humanoid's bones placed with its hips at position, and its whole body turned by rotation.
std::vector<pk::RagdollBonePlacement>
PlaceHumanoid(const Humanoid& humanoid, const rtm::vector4f position, const rtm::quatf rotation = rtm::quat_identity()) {
   std::vector<pk::RagdollBonePlacement> placements;
   for (const rtm::vector4f offset : humanoid.offsets) {
      placements.push_back({.pose = {.position = rtm::vector_add(position, rtm::quat_mul_vector3(offset, rotation)), .rotation = rotation}});
   }
   return placements;
}


std::vector<pk::RagdollBonePose>
GetPoses(const std::vector<pk::RagdollBonePlacement>& placements) {
   std::vector<pk::RagdollBonePose> poses;
   for (const pk::RagdollBonePlacement& placement : placements) {
      poses.push_back(placement.pose);
   }
   return poses;
}


float
GetDistance(const rtm::vector4f a, const rtm::vector4f b) {
   return rtm::vector_length3(rtm::vector_sub(a, b));
}

}


TEST_CASE("A ragdoll is built with a body per bone, and is destroyed and cleared", "[physics][ragdoll]") {
   PhysicsFixture fixture;
   const Humanoid humanoid = MakeHumanoid();
   const pk::Entity entity = fixture.scene.CreateEntity();
   const std::vector<pk::RagdollBonePlacement> placements = PlaceHumanoid(humanoid, rtm::vector_set(0.0f, 2.0f, 0.0f));

   fixture.physics.CreateRagdoll(entity, humanoid.definition, placements);
   CHECK(fixture.physics.HasRagdoll(entity));
   CHECK(fixture.physics.IsRagdollKinematic(entity));
   for (uint32_t i = 0; i < placements.size(); ++i) {
      const std::optional<pk::RagdollBonePose> pose = fixture.physics.GetRagdollBonePose(entity, i);
      REQUIRE(pose);
      CHECK(GetDistance(pose->position, placements[i].pose.position) < 1e-5f);
   }
   CHECK_FALSE(fixture.physics.GetRagdollBonePose(entity, static_cast<uint32_t>(placements.size())));
   CHECK_FALSE(fixture.physics.GetRagdollJointAngles(entity, 0));
   // In its bind pose, every joint is at zero, but for the hips' swing from their cone's center.
   const std::optional<pk::RagdollJointAngles> spine = fixture.physics.GetRagdollJointAngles(entity, 1);
   REQUIRE(spine);
   CHECK_THAT(spine->coneAngle, WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(spine->twistAngle, WithinAbs(0.0f, 1e-4f));
   const std::optional<pk::RagdollJointAngles> hip = fixture.physics.GetRagdollJointAngles(entity, 3);
   REQUIRE(hip);
   CHECK_THAT(hip->coneAngle, WithinAbs(Pi / 4.0f, 1e-4f));
   CHECK_THAT(hip->twistAngle, WithinAbs(0.0f, 1e-4f));

   SECTION("Destroying it removes it") {
      fixture.physics.DestroyRagdoll(entity);
      CHECK_FALSE(fixture.physics.HasRagdoll(entity));
      CHECK_FALSE(fixture.physics.GetRagdollBonePose(entity, 0));
   }
   SECTION("Destroying its entity removes it at the next Update") {
      fixture.scene.DestroyEntity(entity);
      fixture.physics.Update(fixture.scene, FrameTime);
      CHECK_FALSE(fixture.physics.HasRagdoll(entity));
   }
   SECTION("Clearing the world removes it") {
      fixture.physics.Clear();
      CHECK_FALSE(fixture.physics.HasRagdoll(entity));
   }
   SECTION("Creating it again replaces it") {
      fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, rtm::vector_set(5.0f, 2.0f, 0.0f)));
      CHECK(GetDistance(fixture.physics.GetRagdollBonePose(entity, 0)->position, rtm::vector_set(5.0f, 2.0f, 0.0f)) < 1e-5f);
   }
   SECTION("A placement for each bone is required") {
      std::vector<pk::RagdollBonePlacement> tooFew = placements;
      tooFew.pop_back();
      CHECK_THROWS_AS(fixture.physics.CreateRagdoll(entity, humanoid.definition, tooFew), std::invalid_argument);
   }
}


TEST_CASE("A ragdoll dropped on the ground comes to rest within its joint limits", "[physics][ragdoll]") {
   PhysicsFixture fixture;
   fixture.AddGround();
   const Humanoid humanoid = MakeHumanoid();
   const pk::Entity entity = fixture.scene.CreateEntity();
   // Tipped forwards and turned, so that it lands on its front and its limbs fold.
   const rtm::quatf rotation = rtm::quat_mul(rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), 1.2f), rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.7f));
   fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, rtm::vector_set(0.0f, 1.5f, 0.0f), rotation), {.isKinematic = false});
   // A spin to the arms and legs, so they hit the ground at odd angles.
   fixture.physics.ApplyRagdollAngularImpulse(entity, 7, rtm::vector_set(0.0f, 0.0f, 0.3f));
   fixture.physics.ApplyRagdollAngularImpulse(entity, 3, rtm::vector_set(1.0f, 0.0f, 0.0f));

   fixture.Simulate(6.0f);

   constexpr float Tolerance = 0.05f;
   const auto& bones = humanoid.definition.bones;
   for (uint32_t i = 0; i < bones.size(); ++i) {
      CAPTURE(bones[i].joint);
      CHECK(rtm::vector_length3(fixture.physics.GetRagdollLinearVelocity(entity, i)) < 0.05f);
      // Resting on the ground, not through it.
      CHECK(rtm::vector_get_y(fixture.physics.GetRagdollBonePose(entity, i)->position) > -0.02f);
      if (i == 0) {
         continue;
      }
      const std::optional<pk::RagdollJointAngles> angles = fixture.physics.GetRagdollJointAngles(entity, i);
      REQUIRE(angles);
      const pk::RagdollJoint& joint = bones[i].constraint;
      if (joint.type == pk::RagdollJointType::Ball) {
         CHECK(angles->coneAngle <= joint.coneAngle + Tolerance);
         CHECK(angles->twistAngle >= joint.lowerTwistAngle - Tolerance);
         CHECK(angles->twistAngle <= joint.upperTwistAngle + Tolerance);
      } else {
         CHECK(angles->hingeAngle >= joint.lowerAngle - Tolerance);
         CHECK(angles->hingeAngle <= joint.upperAngle + Tolerance);
      }
   }
}


TEST_CASE("A ragdoll's relaxed spring brings a bent joint back to its relaxed rotation", "[physics][ragdoll]") {
   // Gravity cannot be turned off, but a ragdoll in free fall, with nothing to land on, is as if
   // there were none: every body falls together, and only the joints turn them relative to each
   // other.
   PhysicsFixture fixture;
   pk::RagdollDefinition definition;
   definition.bones.push_back(MakeBone("Root", "", MakeCapsule({0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.1f, 0.2f)));
   pk::RagdollBone hinged = MakeBone("Hinged", "Root", MakeCapsule({0.0f, -0.2f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.05f, 0.15f));
   hinged.constraint = MakeHinge({1.0f, 0.0f, 0.0f}, -2.0f, 2.5f);
   hinged.relaxedRotation = {std::sin(0.5f), 0.0f, 0.0f, std::cos(0.5f)};
   definition.bones.push_back(hinged);
   pk::RagdollBone balled = MakeBone("Balled", "Root", MakeCapsule({0.0f, 0.2f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.05f, 0.15f));
   balled.constraint = MakeBall({0.0f, 1.0f, 0.0f}, 1.0f, 0.5f);
   // A swing of 0.4 rad about the bone's Z axis, across its own axis.
   balled.relaxedRotation = {0.0f, 0.0f, std::sin(0.2f), std::cos(0.2f)};
   definition.bones.push_back(balled);
   definition.jointFriction = 0.0f;
   definition.relaxedHertz = 2.0f;
   definition.relaxedDampingRatio = 1.0f;

   // The hinge starts bent -1.5 rad, the other way from its relaxed 1 rad; the ball at its bind
   // pose.
   const rtm::vector4f origin = rtm::vector_set(0.0f, 100.0f, 0.0f);
   const rtm::quatf bent = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -1.5f);
   const std::vector<pk::RagdollBonePlacement> placements = {
      {.pose = {.position = origin}},
      {.pose = {.position = rtm::vector_add(origin, rtm::vector_set(0.0f, -0.05f, 0.0f)), .rotation = bent}},
      {.pose = {.position = rtm::vector_add(origin, rtm::vector_set(0.0f, 0.05f, 0.0f))}},
   };
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.physics.CreateRagdoll(entity, definition, placements, {.isKinematic = false});
   CHECK_THAT(fixture.physics.GetRagdollJointAngles(entity, 1)->hingeAngle, WithinAbs(-1.5f, 1e-4f));

   fixture.Simulate(4.0f);

   CHECK_THAT(fixture.physics.GetRagdollJointAngles(entity, 1)->hingeAngle, WithinAbs(1.0f, 0.03f));
   const std::optional<pk::RagdollJointAngles> ball = fixture.physics.GetRagdollJointAngles(entity, 2);
   CHECK_THAT(ball->coneAngle, WithinAbs(0.4f, 0.03f));
   CHECK_THAT(ball->twistAngle, WithinAbs(0.0f, 0.03f));

   SECTION("A new target moves it there") {
      fixture.physics.SetRagdollJointTarget(entity, 1, rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.5f));
      fixture.Simulate(4.0f);
      CHECK_THAT(fixture.physics.GetRagdollJointAngles(entity, 1)->hingeAngle, WithinAbs(-0.5f, 0.03f));
   }
   SECTION("With the spring off and friction on, it stays where it is") {
      fixture.physics.SetRagdollJointSpring(entity, 1, 0.0f, 1.0f);
      fixture.physics.SetRagdollJointFriction(entity, 1, 10.0f);
      fixture.physics.SetRagdollJointTarget(entity, 1, rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.5f));
      fixture.Simulate(2.0f);
      CHECK_THAT(fixture.physics.GetRagdollJointAngles(entity, 1)->hingeAngle, WithinAbs(1.0f, 0.05f));
   }
}


TEST_CASE("A self-colliding bone stays out of the ragdoll's other bones", "[physics][ragdoll]") {
   // A trunk with an arm at its side, whose elbow's spring folds the forearm into it. In free fall,
   // as above.
   const bool isSelfColliding = GENERATE(false, true);
   CAPTURE(isSelfColliding);
   PhysicsFixture fixture;
   pk::RagdollDefinition definition;
   definition.bones.push_back(MakeBone("Trunk", "", MakeCapsule({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.2f, 0.3f)));
   pk::RagdollBone arm = MakeBone("Arm", "Trunk", MakeCapsule({0.0f, -0.15f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.05f, 0.05f));
   arm.constraint = MakeBall({0.0f, 1.0f, 0.0f}, 0.05f, 0.05f);
   definition.bones.push_back(arm);
   pk::RagdollBone foreArm = MakeBone("ForeArm", "Arm", MakeCapsule({0.0f, -0.15f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.05f, 0.1f));
   foreArm.constraint = MakeHinge({0.0f, 0.0f, 1.0f}, -2.5f, 0.1f);
   // Turned -1.5 rad about Z, the forearm points at the trunk's middle.
   foreArm.relaxedRotation = {0.0f, 0.0f, -std::sin(0.75f), std::cos(0.75f)};
   foreArm.isSelfColliding = isSelfColliding;
   definition.bones.push_back(foreArm);
   definition.jointFriction = 0.0f;
   definition.relaxedHertz = 2.0f;

   const rtm::vector4f origin = rtm::vector_set(0.0f, 100.0f, 0.0f);
   const std::vector<pk::RagdollBonePlacement> placements = {
      {.pose = {.position = origin}},
      {.pose = {.position = rtm::vector_add(origin, rtm::vector_set(0.3f, 0.2f, 0.0f))}},
      {.pose = {.position = rtm::vector_add(origin, rtm::vector_set(0.3f, -0.1f, 0.0f))}},
   };
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.physics.CreateRagdoll(entity, definition, placements, {.isKinematic = false});

   bool hasContactEvent = false;
   for (int frame = 0; frame < 120; ++frame) {
      fixture.physics.Update(fixture.scene, FrameTime);
      hasContactEvent |= !fixture.physics.GetEvents().contacts.empty() || !fixture.physics.GetEvents().hits.empty();
   }

   // How far the forearm's end is from the trunk's axis.
   const pk::RagdollBonePose trunk = *fixture.physics.GetRagdollBonePose(entity, 0);
   const pk::RagdollBonePose hand = *fixture.physics.GetRagdollBonePose(entity, 2);
   const rtm::vector4f end = rtm::vector_add(hand.position, rtm::quat_mul_vector3(rtm::vector_set(0.0f, -0.25f, 0.0f), hand.rotation));
   const rtm::vector4f inTrunk = rtm::quat_mul_vector3(rtm::vector_sub(end, trunk.position), rtm::quat_conjugate(trunk.rotation));
   const float distance = std::hypot(rtm::vector_get_x(inTrunk), rtm::vector_get_z(inTrunk));
   if (isSelfColliding) {
      // The trunk's radius and the forearm's, with a little give.
      CHECK(distance > 0.24f);
   } else {
      CHECK(distance < 0.15f);
   }
   CHECK_FALSE(hasContactEvent);
}


TEST_CASE("A kinematic ragdoll follows its targets, and teleports to them while paused", "[physics][ragdoll]") {
   PhysicsFixture fixture;
   const Humanoid humanoid = MakeHumanoid();
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, rtm::vector_set(0.0f, 2.0f, 0.0f)));

   const rtm::quatf turned = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f);
   const std::vector<pk::RagdollBonePose> targets = GetPoses(PlaceHumanoid(humanoid, rtm::vector_set(1.0f, 2.5f, 0.0f), turned));
   fixture.physics.SetRagdollTargets(entity, targets);

   const auto checkAtTargets = [&] {
      for (uint32_t i = 0; i < targets.size(); ++i) {
         CAPTURE(i);
         const pk::RagdollBonePose pose = *fixture.physics.GetRagdollBonePose(entity, i);
         CHECK(GetDistance(pose.position, targets[i].position) < 1e-4f);
         CHECK(std::abs(rtm::quat_dot(pose.rotation, targets[i].rotation)) > 1.0f - 1e-5f);
      }
   };

   SECTION("Running, it gets there over the frame's steps, unmoved by gravity") {
      // Bodies are read back between their last two steps, so a step behind the simulation.
      fixture.Simulate(3.0f * FrameTime);
      checkAtTargets();
      fixture.Simulate(1.0f);
      checkAtTargets();
   }
   SECTION("Paused, it is put there at once") {
      fixture.physics.Update(fixture.scene, 0.0f);
      checkAtTargets();
   }
}


TEST_CASE("A kinematic ragdoll made dynamic keeps its velocity", "[physics][ragdoll]") {
   PhysicsFixture fixture;
   const Humanoid humanoid = MakeHumanoid();
   const pk::Entity entity = fixture.scene.CreateEntity();
   const rtm::vector4f start = rtm::vector_set(0.0f, 10.0f, 0.0f);
   fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, start));

   // Moving sideways at 2 m/s, as an animation running would carry it.
   const rtm::vector4f velocity = rtm::vector_set(2.0f, 0.0f, 0.0f);
   for (int frame = 1; frame <= 20; ++frame) {
      const rtm::vector4f position = rtm::vector_add(start, rtm::vector_mul(velocity, static_cast<float>(frame) * FrameTime));
      fixture.physics.SetRagdollTargets(entity, GetPoses(PlaceHumanoid(humanoid, position)));
      fixture.physics.Update(fixture.scene, FrameTime);
   }
   for (uint32_t i = 0; i < humanoid.offsets.size(); ++i) {
      CHECK(GetDistance(fixture.physics.GetRagdollLinearVelocity(entity, i), velocity) < 1e-3f);
   }

   fixture.physics.SetRagdollKinematic(entity, false);
   CHECK_FALSE(fixture.physics.IsRagdollKinematic(entity));
   for (uint32_t i = 0; i < humanoid.offsets.size(); ++i) {
      CHECK(GetDistance(fixture.physics.GetRagdollLinearVelocity(entity, i), velocity) < 1e-3f);
   }

   // It carries on sideways as it starts to fall.
   fixture.physics.Update(fixture.scene, FrameTime);
   const rtm::vector4f hips = fixture.physics.GetRagdollLinearVelocity(entity, 0);
   CHECK_THAT(rtm::vector_get_x(hips), WithinAbs(2.0f, 0.01f));
   CHECK(rtm::vector_get_y(hips) < 0.0f);

   SECTION("Impulses push and spin a dynamic bone") {
      const rtm::vector4f before = fixture.physics.GetRagdollLinearVelocity(entity, 2);
      fixture.physics.ApplyRagdollImpulse(entity, 2, rtm::vector_set(0.0f, 0.0f, 5.0f));
      CHECK(rtm::vector_get_z(fixture.physics.GetRagdollLinearVelocity(entity, 2)) > rtm::vector_get_z(before) + 0.1f);
      fixture.physics.ApplyRagdollAngularImpulse(entity, 7, rtm::vector_set(0.0f, 1.0f, 0.0f));
      CHECK(rtm::vector_get_y(fixture.physics.GetRagdollAngularVelocity(entity, 7)) > 0.1f);
   }
   SECTION("Made kinematic again, it holds where it is, and ignores impulses") {
      fixture.physics.SetRagdollKinematic(entity, true);
      fixture.physics.ApplyRagdollImpulse(entity, 0, rtm::vector_set(0.0f, 100.0f, 0.0f));
      fixture.physics.Update(fixture.scene, FrameTime);
      const rtm::vector4f held = fixture.physics.GetRagdollBonePose(entity, 0)->position;
      fixture.Simulate(0.5f);
      CHECK(GetDistance(fixture.physics.GetRagdollBonePose(entity, 0)->position, held) < 1e-4f);
   }
}


TEST_CASE("A query that hits a ragdoll reports its entity and bone", "[physics][ragdoll]") {
   PhysicsFixture fixture;
   const pk::Entity wall = fixture.AddBox(rtm::vector_set(0.0f, 1.0f, -3.0f), rtm::vector_set(5.0f, 5.0f, 0.5f));
   const Humanoid humanoid = MakeHumanoid();
   const pk::Entity entity = fixture.scene.CreateEntity();
   fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, rtm::vector_set(0.0f, 1.0f, 0.0f)));

   const auto castAtLeftThigh = [&] {
      return fixture.physics.CastRay(rtm::vector_set(0.1f, 0.75f, 2.0f), rtm::vector_set(0.0f, 0.0f, -1.0f), 10.0f);
   };
   // Before the first Update: the bodies are in the world as soon as they are built.
   std::optional<pk::PhysicsHit> hit = castAtLeftThigh();
   REQUIRE(hit);
   CHECK(hit->entity == entity);
   CHECK(hit->bone == 3u);
   CHECK_THAT(hit->distance, WithinAbs(2.0f - 0.07f, 1e-3f));

   fixture.physics.Update(fixture.scene, FrameTime);
   hit = castAtLeftThigh();
   REQUIRE(hit);
   CHECK(hit->bone == 3u);

   // The ragdoll's own entity is passed through, as its colliders would be.
   hit = fixture.physics.CastRay(rtm::vector_set(0.1f, 0.75f, 2.0f), rtm::vector_set(0.0f, 0.0f, -1.0f), 10.0f, entity);
   REQUIRE(hit);
   CHECK(hit->entity == wall);
   CHECK_FALSE(hit->bone);

   hit = fixture.physics.CastSphere(rtm::vector_set(0.0f, 1.62f, 2.0f), 0.05f, rtm::vector_set(0.0f, 0.0f, -1.0f), 10.0f);
   REQUIRE(hit);
   CHECK(hit->entity == entity);
   CHECK(hit->bone == 2u);
}


TEST_CASE("Ragdolls give exactly the same results on any number of threads", "[physics][ragdoll][jobs]") {
   // As for bodies (see PhysicsThreadingTests.cpp): bit for bit, ragdolls created in the same order.
   const Humanoid humanoid = MakeHumanoid();
   const auto run = [&](const uint32_t threadCount) {
      PhysicsFixture fixture(threadCount);
      fixture.AddGround();
      std::vector<pk::Entity> entities;
      for (int i = 0; i < 6; ++i) {
         const pk::Entity entity = fixture.scene.CreateEntity();
         const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(1.0f, 0.3f * static_cast<float>(i), 0.2f)), 0.4f * static_cast<float>(i));
         fixture.physics.CreateRagdoll(entity, humanoid.definition, PlaceHumanoid(humanoid, rtm::vector_set(0.2f * static_cast<float>(i), 1.2f + 0.6f * static_cast<float>(i), 0.1f * static_cast<float>(i)), rotation), {.isKinematic = false});
         fixture.physics.ApplyRagdollImpulse(entity, 1, rtm::vector_set(3.0f, 0.0f, -2.0f), rtm::vector_set(0.0f, 2.0f, 0.0f));
         entities.push_back(entity);
      }
      fixture.Simulate(3.0f);
      std::vector<std::array<float, 7>> placements;
      for (const pk::Entity entity : entities) {
         for (uint32_t bone = 0; bone < humanoid.offsets.size(); ++bone) {
            const pk::RagdollBonePose pose = *fixture.physics.GetRagdollBonePose(entity, bone);
            std::array<float, 7> placement{};
            rtm::vector_store3(pose.position, placement.data());
            rtm::quat_store(pose.rotation, placement.data() + 3);
            placements.push_back(placement);
         }
      }
      return placements;
   };

   const std::vector<std::array<float, 7>> reference = run(0);
   const uint32_t threadCount = GENERATE(1u, 3u, 8u);
   CAPTURE(threadCount);
   CHECK(run(threadCount) == reference);
}
