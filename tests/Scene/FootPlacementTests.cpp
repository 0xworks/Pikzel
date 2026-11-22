#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/IKJointLimits.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/World.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <cstdint>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

// The FootPlacement component and the FootPlacementSystem (see Scene/FootPlacementSystem.h), run
// through World, as a game runs them; and IK joint limits made from a ragdoll's.

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

const pk::AssetId s_SkeletonId{.High = 11, .Low = 1};

// Joint indices of MakeLegs's skeleton.
constexpr uint16_t s_Hips = 1;
constexpr uint16_t s_LeftUpLeg = 2;
constexpr uint16_t s_LeftLeg = 3;
constexpr uint16_t s_LeftFoot = 4;
constexpr uint16_t s_LeftToe = 5;
constexpr uint16_t s_RightFoot = 8;
constexpr uint16_t s_Head = 10;

// Where the ankles are at rest, above the character's feet.
constexpr float s_AnkleHeight = 0.06f;


rtm::vqvf
Offset(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


// Hips 0.95 above the feet, and two legs with their knees a little forward, so that they bend
// forwards, ankles 0.06 above the feet and toes in front of them. A head above the hips, which
// moves with the pelvis.
pk::Skeleton
MakeLegs() {
   return pk::Skeleton({"Root", "Hips", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToe", "RightUpLeg", "RightLeg", "RightFoot", "RightToe", "Head"}, {pk::NoParent, 0, 1, 2, 3, 4, 1, 6, 7, 8, 1},
                       {
                          Offset(0.0f, 0.0f, 0.0f),
                          Offset(0.0f, 0.95f, 0.0f),
                          Offset(0.1f, -0.05f, 0.0f),
                          Offset(0.0f, -0.42f, 0.03f),
                          Offset(0.0f, -0.42f, -0.03f),
                          Offset(0.0f, -0.06f, 0.12f),
                          Offset(-0.1f, -0.05f, 0.0f),
                          Offset(0.0f, -0.42f, 0.03f),
                          Offset(0.0f, -0.42f, -0.03f),
                          Offset(0.0f, -0.06f, 0.12f),
                          Offset(0.0f, 0.6f, 0.0f),
                       });
}


// A world with a character standing in its rest pose at its origin, with FootPlacement, on ground
// that each test builds.
struct FootFixture {
   FootFixture() {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Legs", .skeleton = MakeLegs()});
   }

   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{}, backgroundJobs};
   pk::JobPool jobs{{.threadCount = 2}};
   pk::World world{assets, jobs, {}};
   pk::Scene scene{uint64_t{1}};
   pk::Entity character;

   // A box collider whose top face is centred on top, turned about X by tilt.
   void AddGround(const rtm::vector4f top, const rtm::vector4f halfExtents, const float tilt = 0.0f) {
      const pk::Entity ground = scene.CreateEntity("Ground");
      const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), tilt);
      pk::Transform& transform = scene.Get<pk::Transform>(ground);
      transform.Rotation = rotation;
      transform.Translation = rtm::vector_sub(top, rtm::quat_mul_vector3(rtm::vector_set(0.0f, rtm::vector_get_y(halfExtents), 0.0f), rotation));
      scene.Add<pk::Collider>(ground, pk::Collider{.HalfExtents = halfExtents});
   }

   void Start(const pk::FootPlacement& placement = {.LeftFoot = "LeftFoot", .RightFoot = "RightFoot", .Pelvis = "Hips"}) {
      character = scene.CreateEntity("Character");
      scene.Add<pk::Animator>(character);
      scene.Add<pk::SkeletonPose>(character, pk::SkeletonPose{.Skeleton = s_SkeletonId});
      scene.Add<pk::FootPlacement>(character, placement);
      world.SetScene(std::move(scene));
   }

   void Run(const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, FrameTime);
      }
   }

   pk::FootPlacement& GetPlacement() {
      return world.GetScene().Get<pk::FootPlacement>(character);
   }

   const std::vector<rtm::vqvf>& GetPose() {
      return world.GetScene().Get<pk::SkeletonPose>(character).ModelPose;
   }

   float GetHeight(const uint16_t joint) {
      return rtm::vector_get_y(GetPose()[joint].translation);
   }

   void CheckLegLengths() {
      const pk::Skeleton skeleton = MakeLegs();
      for (const uint16_t joint : {s_LeftLeg, s_LeftFoot, s_LeftToe, uint16_t{7}, s_RightFoot, uint16_t{9}}) {
         const uint16_t parent = skeleton.GetParents()[joint];
         CAPTURE(joint);
         CHECK_THAT(rtm::vector_distance3(GetPose()[joint].translation, GetPose()[parent].translation), WithinAbs(rtm::vector_length3(skeleton.GetRestPose()[joint].translation), 1e-4f));
      }
   }
};

}


TEST_CASE("Feet on flat ground at the character's feet stay where the animation put them", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start();
   fixture.Run(30);
   const pk::FootPlacement& placement = fixture.GetPlacement();
   CHECK(placement.IsLeftGrounded);
   CHECK(placement.IsRightGrounded);
   CHECK_THAT(placement.PelvisOffset, WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-4f));
   const std::vector<pk::FootPlacementRay> rays = fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character);
   REQUIRE(rays.size() == 2);
   REQUIRE(rays[0].hit.has_value());
   CHECK_THAT(rtm::vector_get_y(*rays[0].hit), WithinAbs(0.0f, 1e-3f));
}


TEST_CASE("A foot on a step is raised onto it, its knee bending, while the pelvis stays", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   // A step 0.2 high under the left foot (+X) only.
   fixture.AddGround(rtm::vector_set(0.55f, 0.2f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   fixture.Start();
   fixture.Run(90);
   CHECK_THAT(fixture.GetPlacement().LeftOffset, WithinAbs(0.2f, 1e-3f));
   CHECK_THAT(fixture.GetPlacement().RightOffset, WithinAbs(0.0f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight + 0.2f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-3f));
   // The knee bent forwards, the way it was bent, and the toes came with the ankle.
   CHECK(rtm::vector_get_z(fixture.GetPose()[s_LeftLeg].translation) > 0.03f);
   CHECK_THAT(fixture.GetHeight(s_LeftToe), WithinAbs(0.2f, 2e-3f));
   fixture.CheckLegLengths();
}


TEST_CASE("Over lower ground the pelvis drops so that the feet reach it", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_set(0.0f, -0.15f, 0.0f), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start();
   fixture.Run(120);
   CHECK_THAT(fixture.GetPlacement().PelvisOffset, WithinAbs(-0.15f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.8f, 1e-3f));
   // Everything hanging from the pelvis moved with it.
   CHECK_THAT(fixture.GetHeight(s_Head), WithinAbs(1.4f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight - 0.15f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight - 0.15f, 2e-3f));
   fixture.CheckLegLengths();

   SECTION("No further than its maximum drop") {
      fixture.GetPlacement().MaxPelvisDrop = 0.05f;
      fixture.Run(120);
      CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.9f, 1e-3f));
   }

   SECTION("Found as far as the ray depth below the character's feet, not below the ankle") {
      // The ankles are 0.06 above the feet, so a ray reaching 0.2 below the ankles would stop
      // short of the ground 0.15 below the feet, and the pelvis would go back up.
      fixture.GetPlacement().RayDepth = 0.2f;
      fixture.Run(120);
      CHECK(fixture.GetPlacement().IsLeftGrounded);
      CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.8f, 1e-3f));
   }
}


TEST_CASE("Feet on a slope tilt with it, ankles raised to keep the soles on it", "[scene][footplacement]") {
   const float slope = 0.35f;
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f), slope);
   fixture.Start();
   fixture.Run(90);
   for (const uint16_t foot : {s_LeftFoot, s_RightFoot}) {
      CAPTURE(foot);
      // Turned by the slope from the rest pose's rotation (the identity), about X.
      const rtm::quatf rotation = fixture.GetPose()[foot].rotation;
      CHECK_THAT(rtm::quat_get_angle(rotation), WithinAbs(slope, 2e-3f));
      CHECK_THAT(std::abs(rtm::vector_get_x(rtm::quat_get_axis(rotation))), WithinAbs(1.0f, 1e-3f));
      // h / cos(slope) above the ground straight below.
      CHECK_THAT(fixture.GetHeight(foot), WithinAbs(s_AnkleHeight / std::cos(slope), 2e-3f));
   }

   SECTION("No further than the maximum foot angle") {
      fixture.GetPlacement().MaxFootAngle = 0.1f;
      fixture.Run(90);
      CHECK_THAT(rtm::quat_get_angle(fixture.GetPose()[s_LeftFoot].rotation), WithinAbs(0.1f, 2e-3f));
   }
}


TEST_CASE("Foot placement blends by its weight, and does nothing at none", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.55f, 0.2f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   fixture.Start();
   fixture.GetPlacement().Weight = 0.5f;
   fixture.Run(90);
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight + 0.1f, 2e-3f));
   fixture.GetPlacement().Weight = 0.0f;
   fixture.Run(1);
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 1e-5f));
   CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).empty());
}


TEST_CASE("Foot placement eases towards the ground rather than snapping", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.55f, 0.2f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   fixture.Start({.LeftFoot = "LeftFoot", .RightFoot = "RightFoot", .Pelvis = "Hips", .FootSpeed = 10.0f});
   fixture.Run(1);
   // One frame at 10 per second moves 1 − e^(−1/6) of the way.
   CHECK_THAT(fixture.GetPlacement().LeftOffset, WithinAbs(0.2f * (1.0f - std::exp(-10.0f * FrameTime)), 1e-4f));
}


TEST_CASE("Foot placement with joints the skeleton does not have places nothing", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_set(0.0f, -0.15f, 0.0f), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start({.LeftFoot = "LeftAnkle", .RightFoot = "RightFoot", .Pelvis = "Hips"});
   fixture.Run(10);
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-5f));
   CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).empty());
}


TEST_CASE("IK joint limits are made from a ragdoll's, for the joints it has bones for", "[scene][ik]") {
   const pk::Skeleton skeleton = MakeLegs();
   pk::RagdollDefinition ragdoll;
   const rtm::vector4f down = rtm::vector_set(0.0f, -1.0f, 0.0f);
   ragdoll.bones = {
      {.joint = "Hips"},
      {.joint = "LeftUpLeg", .parent = "Hips", .constraint = {.type = pk::RagdollJointType::Ball, .axis = {0.0f, -1.0f, 0.0f}, .coneAngle = 1.0f, .coneAxis = std::array<float, 3>{0.0f, -0.8f, 0.6f}, .lowerTwistAngle = -0.2f, .upperTwistAngle = 0.3f}},
      {.joint = "LeftLeg", .parent = "LeftUpLeg", .constraint = {.type = pk::RagdollJointType::Hinge, .axis = {1.0f, 0.0f, 0.0f}, .lowerAngle = 0.0f, .upperAngle = 2.4f}},
      {.joint = "Tail", .parent = "Hips"},
   };
   std::vector<std::string> missing;
   const std::vector<pk::IKJointLimit> limits = pk::MakeIKJointLimits(ragdoll, skeleton, &missing);
   REQUIRE(limits.size() == skeleton.GetJointCount());
   CHECK(missing == std::vector<std::string>{"Tail"});
   // The root bone has no joint to limit, nor do joints without bones.
   CHECK(limits[s_Hips].type == pk::IKJointLimitType::None);
   CHECK(limits[s_LeftFoot].type == pk::IKJointLimitType::None);

   const pk::IKJointLimit& hip = limits[s_LeftUpLeg];
   CHECK(hip.type == pk::IKJointLimitType::Ball);
   CHECK(rtm::vector_distance3(hip.axis, down) < 1e-6f);
   CHECK(rtm::vector_distance3(hip.coneAxis, rtm::vector_set(0.0f, -0.8f, 0.6f)) < 1e-6f);
   CHECK(hip.coneAngle == 1.0f);
   CHECK(hip.lowerAngle == -0.2f);
   CHECK(hip.upperAngle == 0.3f);

   const pk::IKJointLimit& knee = limits[s_LeftLeg];
   CHECK(knee.type == pk::IKJointLimitType::Hinge);
   CHECK(knee.lowerAngle == 0.0f);
   CHECK(knee.upperAngle == 2.4f);
   // A knee bent backwards is held straight; forwards, within range, is left as it is.
   const rtm::quatf backwards = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), -0.5f);
   CHECK(std::abs(rtm::quat_get_w(pk::ApplyJointLimit(knee, backwards))) > 0.9999f);
   const rtm::quatf forwards = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), 1.0f);
   CHECK(std::abs(rtm::quat_dot(pk::ApplyJointLimit(knee, forwards), forwards)) > 0.9999f);
}
