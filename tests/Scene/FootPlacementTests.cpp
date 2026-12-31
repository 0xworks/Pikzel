#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/FootPlacement.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/FootPlacementSystem.h"
#include "Pikzel/Scene/IKJointLimits.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/World.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <array>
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
   return pk::Skeleton({"Root", "Hips", "LeftUpLeg", "LeftLeg", "LeftFoot", "LeftToe", "RightUpLeg", "RightLeg", "RightFoot", "RightToe", "Head"}, {pk::NoParent, 0, 1, 2, 3, 4, 1, 6, 7, 8, 1}, {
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


// A biped's FootPlacement for MakeLegs's skeleton: two legs sharing the pelvis.
pk::FootPlacement
MakeBiped() {
   return {.Legs = {{.Foot = "LeftFoot", .Root = "Hips"}, {.Foot = "RightFoot", .Root = "Hips"}}};
}


// A world with a character standing in its rest pose at its origin, with FootPlacement, on ground
// that each test builds.
struct FootFixture {
   explicit FootFixture(pk::Skeleton skeleton = MakeLegs()) {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Legs", .skeleton = std::move(skeleton)});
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

   // A box collider centred on centre, unturned, for ceilings.
   void AddBox(const rtm::vector4f centre, const rtm::vector4f halfExtents) {
      const pk::Entity box = scene.CreateEntity("Box");
      scene.Get<pk::Transform>(box).Translation = centre;
      scene.Add<pk::Collider>(box, pk::Collider{.HalfExtents = halfExtents});
   }

   void Start(const pk::FootPlacement& placement = MakeBiped(), const rtm::quatf rotation = rtm::quat_identity()) {
      character = scene.CreateEntity("Character");
      scene.Get<pk::Transform>(character).Rotation = rotation;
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

   // Gives the asset another skeleton, as reimporting its model does.
   void Reimport(pk::Skeleton skeleton) {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Legs", .skeleton = std::move(skeleton)});
      world.InvalidateAssets(std::array{s_SkeletonId});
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
   CHECK(placement.Legs[0].IsGrounded);
   CHECK(placement.Legs[1].IsGrounded);
   CHECK(placement.GroundedLegCount == 2);
   CHECK_THAT(placement.BodyOffset, WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(placement.BodyPitch, WithinAbs(0.0f, 1e-6f));
   CHECK_THAT(placement.BodyRoll, WithinAbs(0.0f, 1e-6f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-4f));
   const std::vector<pk::FootPlacementRay> rays = fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character);
   REQUIRE(rays.size() == 2);
   REQUIRE(rays[0].hit.has_value());
   CHECK_THAT(rtm::vector_get_y(*rays[0].hit), WithinAbs(0.0f, 1e-3f));
}


TEST_CASE("Gameplay plants a foot exactly where it says, the body lowering for one that is low", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start();
   // Up and ahead, as on a step that is not there: the target is exact, not lifted by the ground
   // under it, and the body, with the target above the animated foot, stays.
   const rtm::vector4f target = rtm::vector_set(0.1f, s_AnkleHeight + 0.15f, 0.25f);
   const rtm::quatf rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.3f);
   pk::FootPlacementLeg& leg = fixture.GetPlacement().Legs[0];
   leg.TargetPosition = target;
   leg.TargetRotation = rotation;
   leg.TargetWeight = 1.0f;
   fixture.Run(90);
   CHECK(rtm::vector_all_near_equal3(fixture.GetPose()[s_LeftFoot].translation, target, 1e-3f));
   CHECK(std::abs(static_cast<float>(rtm::quat_dot(fixture.GetPose()[s_LeftFoot].rotation, rotation))) > 0.99999f);
   CHECK_THAT(fixture.GetPlacement().BodyOffset, WithinAbs(0.0f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   fixture.CheckLegLengths();

   // Half the weight is half way between the animated foot and the target.
   fixture.GetPlacement().Legs[0].TargetWeight = 0.5f;
   fixture.Run(90);
   CHECK_THAT(rtm::vector_get_z(fixture.GetPose()[s_LeftFoot].translation), WithinAbs(0.125f, 2e-3f));

   // Below the animated foot, the body comes down by as much, so that the leg can reach, and the
   // other knee bends to keep its foot on the ground.
   fixture.GetPlacement().Legs[0].TargetPosition = rtm::vector_set(0.1f, s_AnkleHeight - 0.1f, 0.0f);
   fixture.GetPlacement().Legs[0].TargetWeight = 1.0f;
   fixture.Run(90);
   CHECK_THAT(fixture.GetPlacement().BodyOffset, WithinAbs(-0.1f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.85f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   fixture.CheckLegLengths();

   // At no weight the foot is the animation's again.
   fixture.GetPlacement().Legs[0].TargetWeight = 0.0f;
   fixture.Run(90);
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK_THAT(rtm::vector_get_z(fixture.GetPose()[s_LeftFoot].translation), WithinAbs(0.0f, 2e-3f));
}


TEST_CASE("Toes over the edge of a step are turned up onto it, about the heel, with a toe ray", "[scene][footplacement]") {
   // The left ankle is at z = 0 and its toe at z = 0.12: a step 0.1 high starting at z = 0.06
   // has the heel's ground on the floor and the toes' on the step.
   const bool hasToe = GENERATE(false, true);
   CAPTURE(hasToe);
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.1f, 0.1f, 0.56f), rtm::vector_set(0.05f, 0.05f, 0.5f));
   pk::FootPlacement placement = MakeBiped();
   if (hasToe) {
      placement.Legs[0].Toe = "LeftToe";
   }
   fixture.Start(placement);
   fixture.Run(90);
   const pk::FootPlacement& placed = fixture.GetPlacement();
   CHECK_THAT(placed.Legs[0].Offset, WithinAbs(0.0f, 1e-3f));
   CHECK(placed.Legs[0].IsToeGrounded == hasToe);
   if (!hasToe) {
      // One ray, under the ankle: the toes stay on the floor, inside the step.
      CHECK_THAT(fixture.GetHeight(s_LeftToe), WithinAbs(0.0f, 2e-3f));
      return;
   }
   CHECK_THAT(placed.Legs[0].ToeOffset, WithinAbs(0.1f, 1e-3f));
   // Turning the toe up by 0.1 over 0.12 would take 56°, more than MaxFootAngle (0.6 rad), so the
   // foot turns that far about its heel and the rest is a lift: the toe ends on the step.
   CHECK_THAT(fixture.GetHeight(s_LeftToe), WithinAbs(0.1f, 2e-3f));
   const rtm::vector4f toeFromAnkle = rtm::vector_sub(fixture.GetPose()[s_LeftToe].translation, fixture.GetPose()[s_LeftFoot].translation);
   CHECK(rtm::vector_get_y(toeFromAnkle) > 0.0f);
   const float lift = 0.1f - (0.12f * std::sin(0.6f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight * std::cos(0.6f) + lift, 3e-3f));
   // The right foot, with no toe ray, and nothing under its toes, is as it was.
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).size() == 3);
   fixture.CheckLegLengths();
}


TEST_CASE("A foot on a step is raised onto it, its knee bending, while the pelvis stays", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   // A step 0.2 high under the left foot (+X) only.
   fixture.AddGround(rtm::vector_set(0.55f, 0.2f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   fixture.Start();
   fixture.Run(90);
   CHECK_THAT(fixture.GetPlacement().Legs[0].Offset, WithinAbs(0.2f, 1e-3f));
   CHECK_THAT(fixture.GetPlacement().Legs[1].Offset, WithinAbs(0.0f, 1e-3f));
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
   CHECK_THAT(fixture.GetPlacement().BodyOffset, WithinAbs(-0.15f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.8f, 1e-3f));
   // Everything hanging from the pelvis moved with it.
   CHECK_THAT(fixture.GetHeight(s_Head), WithinAbs(1.4f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight - 0.15f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight - 0.15f, 2e-3f));
   fixture.CheckLegLengths();

   SECTION("No further than its maximum drop") {
      fixture.GetPlacement().MaxBodyDrop = 0.05f;
      fixture.Run(120);
      CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.9f, 1e-3f));
   }

   SECTION("Found as far as the ray depth below the character's feet, not below the ankle") {
      // The ankles are 0.06 above the feet, so a ray reaching 0.2 below the ankles would stop
      // short of the ground 0.15 below the feet, and the pelvis would go back up.
      fixture.GetPlacement().RayDepth = 0.2f;
      fixture.Run(120);
      CHECK(fixture.GetPlacement().Legs[0].IsGrounded);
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


TEST_CASE("Gameplay lowers the body with the feet held where they were, even at no weight", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start();
   fixture.GetPlacement().BodyLowering = 0.2f;
   fixture.Run(30);
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.75f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   // The knees bent forwards, the way they were bent.
   CHECK(rtm::vector_get_z(fixture.GetPose()[s_LeftLeg].translation) > 0.05f);
   fixture.CheckLegLengths();

   fixture.GetPlacement().Weight = 0.0f;
   fixture.Run(1);
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.75f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 2e-3f));
}


TEST_CASE("A foot that a lean puts in the ground is lifted to its height at rest", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   // 0.1 higher under the left foot alone.
   fixture.AddGround(rtm::vector_set(0.55f, 0.1f, 0.0f), rtm::vector_set(0.5f, 0.05f, 1.0f));
   // The skeleton is on a child of the character, as a model's is, which gameplay leans forwards
   // about the feet: the toes, in front of the ankles, go down into the ground.
   constexpr float lean = 0.3f;
   fixture.character = fixture.scene.CreateEntity("Character");
   const pk::Entity model = fixture.scene.CreateEntity("Model", fixture.character);
   fixture.scene.Get<pk::Transform>(model).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), lean);
   fixture.scene.Add<pk::Animator>(fixture.character);
   fixture.scene.Add<pk::SkeletonPose>(model, pk::SkeletonPose{.Skeleton = s_SkeletonId});
   pk::FootPlacement biped = MakeBiped();
   biped.Legs[0].Toe = "LeftToe";
   biped.Legs[1].Toe = "RightToe";
   fixture.scene.Add<pk::FootPlacement>(fixture.character, biped);
   fixture.world.SetScene(std::move(fixture.scene));
   const auto getWorld = [&](const uint16_t joint) -> rtm::vector4f {
      const pk::Scene& scene = fixture.world.GetScene();
      const pk::Transform transform = scene.ComputeWorldTransform(model);
      return rtm::vector_add(rtm::quat_mul_vector3(scene.Get<const pk::SkeletonPose>(model).ModelPose[joint].translation, transform.Rotation), transform.Translation);
   };
   const auto getWorldHeight = [&](const uint16_t joint) -> float {
      return rtm::vector_get_y(getWorld(joint));
   };
   fixture.Run(90);

   // The toes are at the character's feet at rest. The foot is lifted, not turned, so the ankle is
   // as far above the toe as the lean has it.
   constexpr uint16_t rightToe = 9;
   const float ankleAboveToe = (0.06f * std::cos(lean)) + (0.12f * std::sin(lean));
   CHECK_THAT(getWorldHeight(rightToe), WithinAbs(0.0f, 2e-3f));
   CHECK_THAT(getWorldHeight(s_RightFoot), WithinAbs(ankleAboveToe, 2e-3f));
   CHECK_THAT(getWorldHeight(s_LeftToe), WithinAbs(0.1f, 2e-3f));
   CHECK_THAT(getWorldHeight(s_LeftFoot), WithinAbs(0.1f + ankleAboveToe, 2e-3f));

   // A target from gameplay is exact.
   const rtm::vector4f target = rtm::vector_set(-0.1f, 0.12f, 0.1f);
   pk::FootPlacementLeg& leg = fixture.world.GetScene().Get<pk::FootPlacement>(fixture.character).Legs[1];
   leg.TargetPosition = target;
   leg.TargetWeight = 1.0f;
   fixture.Run(1);
   CHECK(rtm::vector_all_near_equal3(getWorld(s_RightFoot), target, 2e-3f));
   leg.TargetWeight = 0.0f;

   // Lifted clear of the ground by the animation, the foot is where the animation has it
   // (once the body has settled back from reaching for the target).
   fixture.world.GetScene().Get<pk::Transform>(model).Translation = rtm::vector_set(0.0f, 0.2f, 0.0f);
   fixture.Run(90);
   CHECK_THAT(getWorldHeight(s_RightFoot), WithinAbs(0.2f + (0.06f * std::cos(lean)), 2e-3f));
}


TEST_CASE("Feet stay placed while a ragdoll has only the upper body, and are left to physics when it has a leg", "[scene][footplacement][ragdoll]") {
   constexpr pk::AssetId ragdollId{.High = 11, .Low = 2};
   constexpr pk::AssetId upperBodyId{.High = 11, .Low = 3};
   constexpr pk::AssetId leftLegId{.High = 11, .Low = 4};
   FootFixture fixture;
   // Bodies for the hips, the head and the legs, a sphere each: only which bones are simulated
   // matters here.
   const auto makeBone = [](const std::string& joint, const std::string& parent) {
      return pk::RagdollBone{.joint = joint, .parent = parent, .shape = {.type = pk::RagdollShapeType::Sphere, .radius = 0.08f}, .constraint = {.type = pk::RagdollJointType::Ball, .axis = {0.0f, 1.0f, 0.0f}, .coneAngle = 1.0f, .lowerTwistAngle = -0.5f, .upperTwistAngle = 0.5f}};
   };
   pk::RagdollDefinition definition;
   definition.bones = {makeBone("Hips", ""), makeBone("Head", "Hips"), makeBone("LeftUpLeg", "Hips"), makeBone("LeftLeg", "LeftUpLeg"), makeBone("RightUpLeg", "Hips"), makeBone("RightLeg", "RightUpLeg")};
   fixture.assets.Add(ragdollId, pk::RagdollAsset{.name = "Legs Ragdoll", .skeleton = s_SkeletonId, .ragdoll = definition});
   fixture.assets.Add(upperBodyId, pk::BoneMaskAsset{.name = "Upper Body", .skeleton = s_SkeletonId, .mask = {.weights = {{"Head", 1.0f}}}});
   fixture.assets.Add(leftLegId, pk::BoneMaskAsset{.name = "Left Leg", .skeleton = s_SkeletonId, .mask = {.weights = {{"LeftUpLeg", 1.0f}}}});

   // The left foot on a step, the right one planted ahead by gameplay, and the body lowered.
   constexpr float stepHeight = 0.12f;
   constexpr float lowering = 0.1f;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.25f, stepHeight, 0.0f), rtm::vector_set(0.2f, 0.06f, 0.5f));
   fixture.Start();
   fixture.GetPlacement().BodyLowering = lowering;
   const rtm::vector4f target = rtm::vector_set(-0.1f, s_AnkleHeight, 0.2f);
   pk::FootPlacementLeg& rightLeg = fixture.GetPlacement().Legs[1];
   rightLeg.TargetPosition = target;
   rightLeg.TargetWeight = 1.0f;
   pk::Scene& scene = fixture.world.GetScene();
   scene.Add<pk::Ragdoll>(fixture.character, pk::Ragdoll{.Asset = ragdollId, .BlendOutTime = 0.5f});
   fixture.Run(60);

   const auto checkPlaced = [&] {
      CHECK(fixture.GetPlacement().GroundedLegCount == 2);
      CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight + stepHeight, 1e-3f));
      CHECK_THAT(rtm::vector_distance3(fixture.GetPose()[s_RightFoot].translation, target), WithinAbs(0.0f, 1e-3f));
      CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f - lowering, 1e-3f));
      fixture.CheckLegLengths();
   };
   checkPlaced();

   // Reeling, and as the reel blends back to the animation.
   scene.Get<pk::Ragdoll>(fixture.character).PoweredMask = upperBodyId;
   scene.Get<pk::Ragdoll>(fixture.character).Mode = pk::RagdollMode::Powered;
   fixture.Run(30);
   REQUIRE(scene.Get<pk::Ragdoll>(fixture.character).Weight == 1.0f);
   checkPlaced();
   scene.Get<pk::Ragdoll>(fixture.character).Mode = pk::RagdollMode::Animated;
   fixture.Run(2);
   REQUIRE(scene.Get<pk::Ragdoll>(fixture.character).Weight > 0.0f);
   checkPlaced();

   // With a leg simulated, placement gives way.
   fixture.Run(30);
   scene.Get<pk::Ragdoll>(fixture.character).PoweredMask = leftLegId;
   scene.Get<pk::Ragdoll>(fixture.character).Mode = pk::RagdollMode::Powered;
   fixture.Run(30);
   REQUIRE(scene.Get<pk::Ragdoll>(fixture.character).Weight == 1.0f);
   CHECK(fixture.GetPlacement().GroundedLegCount == 0);
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-3f));

   // So it does for a limp one, and comes back only as that blends out.
   scene.Get<pk::Ragdoll>(fixture.character).Mode = pk::RagdollMode::Falling;
   fixture.Run(30);
   CHECK(fixture.GetPlacement().GroundedLegCount == 0);
}


TEST_CASE("Foot placement eases towards the ground rather than snapping", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.55f, 0.2f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   pk::FootPlacement placement = MakeBiped();
   placement.FootSpeed = 10.0f;
   fixture.Start(placement);
   fixture.Run(1);
   // One frame at 10 per second moves 1 − e^(−1/6) of the way.
   CHECK_THAT(fixture.GetPlacement().Legs[0].Offset, WithinAbs(0.2f * (1.0f - std::exp(-10.0f * FrameTime)), 1e-4f));
}


TEST_CASE("Foot placement with joints the skeleton does not have places nothing", "[scene][footplacement]") {
   FootFixture fixture;
   fixture.AddGround(rtm::vector_set(0.0f, -0.15f, 0.0f), rtm::vector_set(10.0f, 0.5f, 10.0f));
   pk::FootPlacement placement = MakeBiped();
   placement.Legs[0].Foot = "LeftAnkle";
   fixture.Start(placement);
   fixture.Run(10);
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-5f));
   CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).empty());
}


TEST_CASE("A body plane fitted to one girdle is level at its offset", "[scene][footplacement]") {
   const std::vector<pk::GirdleSample> girdles = {{.x = 0.3f, .z = -0.2f, .offset = -0.15f}};
   const pk::BodyPlane plane = pk::FitBodyPlane(girdles);
   CHECK_THAT(plane.offset, WithinAbs(-0.15f, 1e-6f));
   CHECK_THAT(plane.slopeX, WithinAbs(0.0f, 1e-6f));
   CHECK_THAT(plane.slopeZ, WithinAbs(0.0f, 1e-6f));
   CHECK(pk::FitBodyPlane({}).offset == 0.0f);
}


TEST_CASE("A body plane fitted to two girdles slopes along the line between them, and is level across it", "[scene][footplacement]") {
   SECTION("Front and back") {
      const std::vector<pk::GirdleSample> girdles = {{.z = -0.5f, .offset = 0.0f}, {.z = 0.5f, .offset = 0.2f}};
      const pk::BodyPlane plane = pk::FitBodyPlane(girdles);
      CHECK_THAT(plane.offset, WithinAbs(0.1f, 1e-6f));
      CHECK_THAT(plane.slopeZ, WithinAbs(0.2f, 1e-4f));
      CHECK_THAT(plane.slopeX, WithinAbs(0.0f, 1e-6f));
   }

   SECTION("On a diagonal") {
      // Along (1, 1)/√2 the offset rises 0.2 over a distance of √2: a slope of 0.2/√2 that way,
      // which is 0.1 along each of X and Z, and nothing across.
      const std::vector<pk::GirdleSample> girdles = {{.x = -0.5f, .z = -0.5f, .offset = -0.1f}, {.x = 0.5f, .z = 0.5f, .offset = 0.1f}};
      const pk::BodyPlane plane = pk::FitBodyPlane(girdles);
      CHECK_THAT(plane.offset, WithinAbs(0.0f, 1e-6f));
      CHECK_THAT(plane.slopeX, WithinAbs(0.1f, 1e-4f));
      CHECK_THAT(plane.slopeZ, WithinAbs(0.1f, 1e-4f));
   }
}


TEST_CASE("A body plane fitted to three or more girdles is the plane nearest them", "[scene][footplacement]") {
   SECTION("Through three exactly") {
      // offset = 0.05 + 0.1·x − 0.2·z.
      const std::vector<pk::GirdleSample> girdles = {{.x = 0.0f, .z = 0.0f, .offset = 0.05f}, {.x = 1.0f, .z = 0.0f, .offset = 0.15f}, {.x = 0.0f, .z = 1.0f, .offset = -0.15f}};
      const pk::BodyPlane plane = pk::FitBodyPlane(girdles);
      CHECK_THAT(plane.slopeX, WithinAbs(0.1f, 1e-4f));
      CHECK_THAT(plane.slopeZ, WithinAbs(-0.2f, 1e-4f));
      // At the girdles' mean position, (1/3, 1/3).
      CHECK_THAT(plane.offset, WithinAbs(0.05f + 0.1f / 3.0f - 0.2f / 3.0f, 1e-5f));
   }

   SECTION("Through the middle of four that no plane passes through") {
      // A square whose opposite corners disagree: the best plane is level, at their mean.
      const std::vector<pk::GirdleSample> girdles = {{.x = -1.0f, .z = -1.0f, .offset = 0.1f}, {.x = 1.0f, .z = 1.0f, .offset = 0.1f}, {.x = -1.0f, .z = 1.0f, .offset = -0.1f}, {.x = 1.0f, .z = -1.0f, .offset = -0.1f}};
      const pk::BodyPlane plane = pk::FitBodyPlane(girdles);
      CHECK_THAT(plane.offset, WithinAbs(0.0f, 1e-6f));
      CHECK_THAT(plane.slopeX, WithinAbs(0.0f, 1e-5f));
      CHECK_THAT(plane.slopeZ, WithinAbs(0.0f, 1e-5f));
   }
}


TEST_CASE("A character upside down on a ceiling plants its feet on it, as an upright one does on the floor", "[scene][footplacement]") {
   FootFixture fixture;
   // The ceiling's underside at y = 0, and a lower part, 0.2 below it, over the left foot, which
   // is at world x = −0.1 with the character turned half round about Z.
   fixture.AddBox(rtm::vector_set(0.0f, 0.5f, 0.0f), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddBox(rtm::vector_set(-0.55f, -0.1f, 0.0f), rtm::vector_set(0.5f, 0.1f, 1.0f));
   fixture.Start(MakeBiped(), rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), std::numbers::pi_v<float>));
   fixture.Run(90);
   // In model space, the skeleton's own, it is the upright step test's pose.
   CHECK(fixture.GetPlacement().Legs[0].IsGrounded);
   CHECK_THAT(fixture.GetPlacement().Legs[0].Offset, WithinAbs(0.2f, 1e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight + 0.2f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_Hips), WithinAbs(0.95f, 1e-3f));
   fixture.CheckLegLengths();
   const std::vector<pk::FootPlacementRay> rays = fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character);
   REQUIRE(rays.size() == 2);
   REQUIRE(rays[0].hit.has_value());
   CHECK_THAT(rtm::vector_get_y(*rays[0].hit), WithinAbs(-0.2f, 1e-3f));
}


namespace {

// Joint indices of MakeQuadruped's skeleton.
constexpr uint16_t s_QuadrupedHips = 1;
constexpr uint16_t s_QuadrupedChest = 3;
constexpr uint16_t s_LeftHindFoot = 6;
constexpr uint16_t s_RightHindFoot = 9;
constexpr uint16_t s_LeftFrontFoot = 13;
constexpr uint16_t s_RightFrontFoot = 17;


// A four-legged animal facing +Z: hips 0.7 up and 0.5 behind the origin, a spine to a chest 0.5
// in front of it, hind legs of two bones from the hips and front legs of three from the chest
// (upper arm, forearm and a long foot bone), every ankle 0.06 above the feet, knees a little
// bent. A head on the chest.
pk::Skeleton
MakeQuadruped() {
   return pk::Skeleton({"Root", "Hips", "Spine", "Chest", "LeftThigh", "LeftShin", "LeftHindFoot", "RightThigh", "RightShin", "RightHindFoot", "LeftUpperArm", "LeftForearm", "LeftCannon", "LeftFrontFoot", "RightUpperArm", "RightForearm", "RightCannon", "RightFrontFoot", "Head"}, {pk::NoParent, 0, 1, 2, 1, 4, 5, 1, 7, 8, 3, 10, 11, 12, 3, 14, 15, 16, 3}, {
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, 0.0f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, 0.7f, -0.5f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, 0.0f, 0.5f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, 0.0f, 0.5f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.15f, -0.05f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.3f, 0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.29f, -0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(-0.15f, -0.05f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.3f, 0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.29f, -0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.15f, -0.05f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.25f, -0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.2f, 0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.14f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(-0.15f, -0.05f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.25f, -0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.2f, 0.06f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, -0.14f, 0.0f),
                                                                                                                                                                                                                                                                                                                                                                       Offset(0.0f, 0.2f, 0.3f),
                                                                                                                                                                                                                                                                                                                                                                    });
}


// Two girdles: the hind legs from the hips, two-bone; the front legs from the chest, FABRIK.
pk::FootPlacement
MakeQuadrupedPlacement() {
   return {.Legs = {
              {.Foot = "LeftHindFoot", .Root = "Hips"},
              {.Foot = "RightHindFoot", .Root = "Hips"},
              {.Foot = "LeftFrontFoot", .Root = "Chest", .BoneCount = 3},
              {.Foot = "RightFrontFoot", .Root = "Chest", .BoneCount = 3},
           }};
}


void
CheckQuadrupedLegLengths(const std::vector<rtm::vqvf>& pose) {
   const pk::Skeleton skeleton = MakeQuadruped();
   for (uint16_t joint = 4; joint < 18; ++joint) {
      const uint16_t parent = skeleton.GetParents()[joint];
      CAPTURE(joint);
      CHECK_THAT(rtm::vector_distance3(pose[joint].translation, pose[parent].translation), WithinAbs(rtm::vector_length3(skeleton.GetRestPose()[joint].translation), 1e-4f));
   }
}

}


TEST_CASE("A quadruped on flat ground stays as animated", "[scene][footplacement]") {
   FootFixture fixture(MakeQuadruped());
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.Start(MakeQuadrupedPlacement());
   fixture.Run(30);
   const pk::FootPlacement& placement = fixture.GetPlacement();
   CHECK(placement.GroundedLegCount == 4);
   CHECK_THAT(placement.BodyOffset, WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(placement.BodyPitch, WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(placement.BodyRoll, WithinAbs(0.0f, 1e-4f));
   for (const uint16_t foot : {s_LeftHindFoot, s_RightHindFoot, s_LeftFrontFoot, s_RightFrontFoot}) {
      CAPTURE(foot);
      CHECK_THAT(fixture.GetHeight(foot), WithinAbs(s_AnkleHeight, 2e-3f));
   }
   CHECK_THAT(fixture.GetHeight(s_QuadrupedHips), WithinAbs(0.7f, 1e-4f));
   CHECK_THAT(fixture.GetHeight(s_QuadrupedChest), WithinAbs(0.7f, 1e-4f));
   CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).size() == 4);
}


TEST_CASE("A quadruped with its front feet on a step pitches its body up at the front", "[scene][footplacement]") {
   FootFixture fixture(MakeQuadruped());
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   // A step 0.08 high from z = 0.1 forwards: under the front feet (z ≈ 0.5), not the hind ones.
   fixture.AddGround(rtm::vector_set(0.0f, 0.08f, 0.6f), rtm::vector_set(1.0f, 0.04f, 0.5f));
   fixture.Start(MakeQuadrupedPlacement());
   fixture.Run(120);
   const pk::FootPlacement& placement = fixture.GetPlacement();
   // The girdles want 0 at the back and 0.08 at the front, a metre apart: the plane through them
   // rises 0.04 at the middle and 0.08 per metre.
   CHECK_THAT(placement.BodyOffset, WithinAbs(0.04f, 1e-3f));
   CHECK_THAT(placement.BodyPitch, WithinAbs(std::atan(0.08f), 1e-3f));
   CHECK_THAT(placement.BodyRoll, WithinAbs(0.0f, 1e-4f));
   // Turned about the girdles' middle, 0.5 from each: the chest rises by about the slope's
   // share, the hips hardly move.
   const float tilt = 0.5f * std::sin(std::atan(0.08f));
   CHECK_THAT(fixture.GetHeight(s_QuadrupedChest), WithinAbs(0.7f + 0.04f + tilt, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_QuadrupedHips), WithinAbs(0.7f + 0.04f - tilt, 2e-3f));
   // The front feet, solved by FABRIK, are on the step; the hind feet, by two-bone IK, on the
   // floor. The bones keep their lengths.
   CHECK_THAT(fixture.GetHeight(s_LeftFrontFoot), WithinAbs(s_AnkleHeight + 0.08f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightFrontFoot), WithinAbs(s_AnkleHeight + 0.08f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftHindFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_RightHindFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   CheckQuadrupedLegLengths(fixture.GetPose());

   SECTION("No further than its maximum tilt") {
      fixture.GetPlacement().MaxBodyTilt = 0.02f;
      fixture.Run(120);
      CHECK_THAT(fixture.GetPlacement().BodyPitch, WithinAbs(0.02f, 1e-3f));
      CHECK_THAT(fixture.GetHeight(s_LeftFrontFoot), WithinAbs(s_AnkleHeight + 0.08f, 2e-3f));
   }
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


TEST_CASE("Legs are resolved again when their skeleton is reimported", "[scene][footplacement]") {
   // A step 0.1 high under the left foot.
   FootFixture fixture;
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
   fixture.AddGround(rtm::vector_set(0.1f, 0.1f, 0.0f), rtm::vector_set(0.05f, 0.05f, 0.5f));
   fixture.Start();
   fixture.Run(90);
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight + 0.1f, 2e-3f));

   const rtm::vqvf hips = Offset(0.0f, 0.95f, 0.0f);
   const rtm::vqvf leftUpLeg = Offset(0.1f, -0.05f, 0.0f);
   const rtm::vqvf rightUpLeg = Offset(-0.1f, -0.05f, 0.0f);
   const rtm::vqvf leg = Offset(0.0f, -0.42f, 0.03f);
   const rtm::vqvf foot = Offset(0.0f, -0.42f, -0.03f);

   SECTION("With its joints in another order") {
      // The right leg first, and the head before both.
      fixture.Reimport(pk::Skeleton({"Root", "Hips", "Head", "RightUpLeg", "RightLeg", "RightFoot", "LeftUpLeg", "LeftLeg", "LeftFoot"}, {pk::NoParent, 0, 1, 1, 3, 4, 1, 6, 7}, {Offset(0.0f, 0.0f, 0.0f), hips, Offset(0.0f, 0.6f, 0.0f), rightUpLeg, leg, foot, leftUpLeg, leg, foot}));
      fixture.Run(90);
      CHECK_THAT(fixture.GetHeight(2), WithinAbs(1.55f, 2e-3f));
      CHECK_THAT(fixture.GetHeight(5), WithinAbs(s_AnkleHeight, 2e-3f));
      CHECK_THAT(fixture.GetHeight(8), WithinAbs(s_AnkleHeight + 0.1f, 2e-3f));
   }

   SECTION("With fewer joints, the legs' among them") {
      // Seven joints, so that the right foot was past the end of the new pose.
      fixture.Reimport(pk::Skeleton({"Hips", "LeftUpLeg", "LeftLeg", "LeftFoot", "RightUpLeg", "RightLeg", "RightFoot"}, {pk::NoParent, 0, 1, 2, 0, 4, 5}, {hips, leftUpLeg, leg, foot, rightUpLeg, leg, foot}));
      fixture.Run(90);
      REQUIRE(fixture.GetPose().size() == 7);
      CHECK_THAT(fixture.GetHeight(3), WithinAbs(s_AnkleHeight + 0.1f, 2e-3f));
      CHECK_THAT(fixture.GetHeight(6), WithinAbs(s_AnkleHeight, 2e-3f));
   }

   SECTION("Without its feet") {
      fixture.Reimport(pk::Skeleton({"Root", "Hips"}, {pk::NoParent, 0}, {Offset(0.0f, 0.0f, 0.0f), hips}));
      fixture.Run(10);
      REQUIRE(fixture.GetPose().size() == 2);
      CHECK_THAT(fixture.GetHeight(1), WithinAbs(0.95f, 1e-4f));
      CHECK(fixture.world.GetFootPlacement().Inspect(fixture.world.GetScene(), fixture.character).empty());
   }
}


namespace {

const pk::AssetId s_StandId{.High = 12, .Low = 1};
const pk::AssetId s_LiftId{.High = 12, .Low = 2};


// A clip that holds the rest pose with the left foot's plant curve at a value.
pk::ClipAsset
MakePlantClip(const float planted) {
   return {.name = "Hold", .skeleton = s_SkeletonId, .clip = pk::Clip(1.0f, 2, std::vector<pk::ClipJoint>(MakeLegs().GetJointCount()), {}, {}, {}, {}, {}, false, {}, {{.name = "LeftFootPlant", .values = {planted}}})};
}


// Flat ground, and a character whose left foot has a plant curve and whose right has none, standing
// with its foot planted.
struct PlantFixture : FootFixture {
   PlantFixture() {
      assets.Add(s_StandId, MakePlantClip(1.0f));
      assets.Add(s_LiftId, MakePlantClip(0.0f));
      AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f));
      pk::FootPlacement placement = MakeBiped();
      placement.Legs[0].PlantCurve = "LeftFootPlant";
      // At rest the legs are all but straight, and could not reach a foot left behind.
      placement.BodyLowering = 0.05f;
      Start(placement);
      world.GetScene().Get<pk::Animator>(character).Clip = s_StandId;
      Run(5);
   }

   // Moves the character forwards by distance over a number of frames, its clip standing still.
   void Slide(const float distance, const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         pk::Transform& transform = world.GetScene().Get<pk::Transform>(character);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(0.0f, 0.0f, distance / static_cast<float>(frameCount)));
         Run(1);
      }
   }

   void Play(const pk::AssetId clip) {
      world.GetScene().Get<pk::Animator>(character).Clip = clip;
   }

   // A joint's place along world z, the way it slides.
   float GetWorldZ(const uint16_t joint) {
      return rtm::vector_get_z(GetPose()[joint].translation) + rtm::vector_get_z(world.GetScene().Get<pk::Transform>(character).Translation);
   }
};

}


TEST_CASE("A planted foot stays where it is while the character moves over it, and eases back once lifted", "[scene][footplacement][curves]") {
   PlantFixture fixture;
   REQUIRE(fixture.GetPlacement().Legs[0].IsPlanted);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.0f, 1e-3f));

   fixture.Slide(0.15f, 10);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.0f, 2e-3f));
   CHECK_THAT(fixture.GetHeight(s_LeftFoot), WithinAbs(s_AnkleHeight, 2e-3f));
   // The right foot, with no curve, slides with the character.
   CHECK_THAT(fixture.GetWorldZ(s_RightFoot), WithinAbs(0.15f, 2e-3f));
   CHECK_FALSE(fixture.GetPlacement().Legs[1].IsPlanted);
   fixture.CheckLegLengths();

   // Let go, it moves a little at first, and ends where the animation has it.
   fixture.Play(s_LiftId);
   fixture.Run(1);
   CHECK_FALSE(fixture.GetPlacement().Legs[0].IsPlanted);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.15f * (1.0f - std::exp(-15.0f * FrameTime)), 2e-3f));
   fixture.Run(60);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.15f, 2e-3f));

   // Planted again, it is held from where it is now.
   fixture.Play(s_StandId);
   fixture.Run(1);
   CHECK(fixture.GetPlacement().Legs[0].IsPlanted);
   fixture.Slide(0.1f, 5);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.15f, 2e-3f));
}


TEST_CASE("A planted foot held too far is let go until its next step", "[scene][footplacement][curves]") {
   PlantFixture fixture;
   fixture.Slide(0.4f, 40);
   CHECK_FALSE(fixture.GetPlacement().Legs[0].IsPlanted);
   fixture.Run(60);
   // Still down in the animation, it is not planted again.
   CHECK_FALSE(fixture.GetPlacement().Legs[0].IsPlanted);
   CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.4f, 2e-3f));
   fixture.Play(s_LiftId);
   fixture.Run(1);
   fixture.Play(s_StandId);
   fixture.Run(1);
   CHECK(fixture.GetPlacement().Legs[0].IsPlanted);
}


TEST_CASE("Moving a character far at once, or turning placement off, leaves no foot behind", "[scene][footplacement][curves]") {
   PlantFixture fixture;
   SECTION("Moved") {
      fixture.Slide(5.0f, 1);
      CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(5.0f, 2e-3f));
   }
   SECTION("Turned off") {
      fixture.GetPlacement().Weight = 0.0f;
      fixture.Slide(0.1f, 5);
      fixture.GetPlacement().Weight = 1.0f;
      fixture.Run(1);
      CHECK_THAT(fixture.GetWorldZ(s_LeftFoot), WithinAbs(0.1f, 2e-3f));
   }
}


TEST_CASE("A planted foot stands on the ground where it is held, not where the animation has it", "[scene][footplacement][curves]") {
   PlantFixture fixture;
   // A step that starts 0.05 ahead of the left foot.
   pk::Scene& scene = fixture.world.GetScene();
   const pk::Entity step = scene.CreateEntity("Step");
   scene.Get<pk::Transform>(step).Translation = rtm::vector_set(0.0f, 0.1f, 0.55f);
   scene.Add<pk::Collider>(step, pk::Collider{.HalfExtents = rtm::vector_set(1.0f, 0.1f, 0.5f)});
   fixture.Slide(0.15f, 30);
   CHECK(fixture.GetPlacement().Legs[0].IsPlanted);
   CHECK_THAT(fixture.GetPlacement().Legs[0].Offset, WithinAbs(0.0f, 1e-3f));
   CHECK(fixture.GetPlacement().Legs[1].Offset > 0.15f);
}


TEST_CASE("A swinging foot is not tilted to the slope beneath it", "[scene][footplacement][curves]") {
   const float slope = 0.35f;
   FootFixture fixture;
   fixture.assets.Add(s_LiftId, MakePlantClip(0.0f));
   fixture.AddGround(rtm::vector_zero(), rtm::vector_set(10.0f, 0.5f, 10.0f), slope);
   pk::FootPlacement placement = MakeBiped();
   placement.Legs[0].PlantCurve = "LeftFootPlant";
   fixture.Start(placement);
   // Without the curve, the leg is placed as one that names none.
   fixture.Run(90);
   CHECK_THAT(rtm::quat_get_angle(fixture.GetPose()[s_LeftFoot].rotation), WithinAbs(slope, 2e-3f));
   fixture.world.GetScene().Get<pk::Animator>(fixture.character).Clip = s_LiftId;
   fixture.Run(90);
   CHECK_THAT(rtm::quat_get_angle(fixture.GetPose()[s_LeftFoot].rotation), WithinAbs(0.0f, 2e-3f));
   CHECK_THAT(rtm::quat_get_angle(fixture.GetPose()[s_RightFoot].rotation), WithinAbs(slope, 2e-3f));
}
