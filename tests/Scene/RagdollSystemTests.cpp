#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetManager.h"
#include "Pikzel/Core/JobPool.h"
#include "Pikzel/Core/Log.h"
#include "Pikzel/Physics/PhysicsComponents.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "Pikzel/Scene/Components/Animator.h"
#include "Pikzel/Scene/Components/Ragdoll.h"
#include "Pikzel/Scene/Components/SkeletonPose.h"
#include "Pikzel/Scene/Components/Transform.h"
#include "Pikzel/Scene/RagdollSystem.h"
#include "Pikzel/Scene/Scene.h"
#include "Pikzel/Scene/World.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <spdlog/sinks/ringbuffer_sink.h>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

// The Ragdoll component and the RagdollSystem (see Scene/RagdollSystem.h), run through World, as
// a game runs them.

namespace {

constexpr float FrameTime = 1.0f / 60.0f;

const pk::AssetId s_SkeletonId{.High = 9, .Low = 1};
const pk::AssetId s_RagdollId{.High = 9, .Low = 2};


// A small character's skeleton, in a T pose facing +Z with every joint unturned, its feet at its
// origin. Chest and LeftHand have no bodies: Chest sits between two bones (Spine and the Head and
// arm hanging from it), and LeftHand hangs from the forearm.
pk::Skeleton
MakeSkeleton() {
   std::vector<std::string> names = {"Root", "Hips", "Spine", "Chest", "Head", "LeftArm", "LeftForeArm", "LeftHand", "LeftUpLeg", "LeftLeg", "RightUpLeg", "RightLeg"};
   std::vector<uint16_t> parents = {pk::NoParent, 0, 1, 2, 3, 3, 5, 6, 1, 8, 1, 10};
   const std::vector<rtm::vector4f> offsets = {
      rtm::vector_zero(),
      rtm::vector_set(0.0f, 1.0f, 0.0f),
      rtm::vector_set(0.0f, 0.2f, 0.0f),
      rtm::vector_set(0.0f, 0.2f, 0.0f),
      rtm::vector_set(0.0f, 0.15f, 0.0f),
      rtm::vector_set(0.2f, 0.1f, 0.0f),
      rtm::vector_set(0.28f, 0.0f, 0.0f),
      rtm::vector_set(0.25f, 0.0f, 0.0f),
      rtm::vector_set(0.1f, -0.05f, 0.0f),
      rtm::vector_set(0.0f, -0.45f, 0.0f),
      rtm::vector_set(-0.1f, -0.05f, 0.0f),
      rtm::vector_set(0.0f, -0.45f, 0.0f),
   };
   std::vector<rtm::vqvf> restPose;
   for (const rtm::vector4f offset : offsets) {
      restPose.push_back(rtm::vqv_set(rtm::quat_identity(), offset, rtm::vector_set(1.0f)));
   }
   return pk::Skeleton(std::move(names), std::move(parents), std::move(restPose));
}


pk::RagdollBone
MakeBone(std::string joint, std::string parent, const pk::RagdollShape& shape, const pk::RagdollJoint& constraint = {}) {
   return pk::RagdollBone{.joint = std::move(joint), .parent = std::move(parent), .shape = shape, .constraint = constraint};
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


// Bone indices of MakeDefinition's ragdoll.
constexpr uint32_t s_HipsBone = 0;
constexpr uint32_t s_ForeArmBone = 4;


// The skeleton's ragdoll: seven bones, the head and arm hanging from Spine past Chest.
pk::RagdollDefinition
MakeDefinition() {
   pk::RagdollDefinition definition;
   definition.bones = {
      MakeBone("Hips", "", MakeCapsule({0.0f, 0.05f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.12f, 0.08f)),
      MakeBone("Spine", "Hips", MakeCapsule({0.0f, 0.2f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.12f, 0.1f), MakeBall({0.0f, 1.0f, 0.0f}, 0.6f, 0.3f)),
      MakeBone("Head", "Spine", {.type = pk::RagdollShapeType::Sphere, .center = {0.0f, 0.1f, 0.0f}, .radius = 0.1f}, MakeBall({0.0f, 1.0f, 0.0f}, 0.5f, 0.3f)),
      MakeBone("LeftArm", "Spine", MakeCapsule({0.14f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.05f, 0.09f), MakeBall({1.0f, 0.0f, 0.0f}, 1.2f, 0.3f)),
      MakeBone("LeftForeArm", "LeftArm", MakeCapsule({0.13f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.045f, 0.09f), MakeHinge({0.0f, -1.0f, 0.0f}, 0.0f, 2.5f)),
      MakeBone("LeftUpLeg", "Hips", MakeCapsule({0.0f, -0.22f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.07f, 0.14f), MakeBall({0.0f, -1.0f, 0.0f}, 1.0f, 0.2f)),
      MakeBone("LeftLeg", "LeftUpLeg", MakeCapsule({0.0f, -0.22f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.06f, 0.15f), MakeHinge({1.0f, 0.0f, 0.0f}, 0.0f, 2.4f)),
      MakeBone("RightUpLeg", "Hips", MakeCapsule({0.0f, -0.22f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.07f, 0.14f), MakeBall({0.0f, -1.0f, 0.0f}, 1.0f, 0.2f)),
      MakeBone("RightLeg", "RightUpLeg", MakeCapsule({0.0f, -0.22f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.06f, 0.15f), MakeHinge({1.0f, 0.0f, 0.0f}, 0.0f, 2.4f)),
   };
   definition.jointFriction = 1.0f;
   return definition;
}


// Collects the core logger's messages while it exists.
class CoreLogCapture {
public:
   CoreLogCapture()
   : m_Sink(std::make_shared<spdlog::sinks::ringbuffer_sink_mt>(256)) {
      pk::Log::GetCoreLogger().sinks().push_back(m_Sink);
   }

   ~CoreLogCapture() {
      std::erase(pk::Log::GetCoreLogger().sinks(), m_Sink);
   }

   CoreLogCapture(const CoreLogCapture&) = delete;
   CoreLogCapture& operator=(const CoreLogCapture&) = delete;

   size_t Count(const std::string& text) const {
      return static_cast<size_t>(std::ranges::count_if(m_Sink->last_formatted(), [&](const std::string& message) {
         return message.find(text) != std::string::npos;
      }));
   }

private:
   std::shared_ptr<spdlog::sinks::ringbuffer_sink_mt> m_Sink;
};


// A world with the skeleton and a ragdoll in its asset manager, and a scene of one character with
// a Ragdoll, standing at its origin, on a floor whose top is at y = 0 if hasGround.
struct RagdollFixture {
   explicit RagdollFixture(const pk::RagdollDefinition& definition = MakeDefinition(), const uint32_t threadCount = 0, const bool hasGround = true, const rtm::vector4f position = rtm::vector_zero())
   : jobs({.threadCount = threadCount}) {
      assets.Add(s_SkeletonId, pk::SkeletonAsset{.name = "Character", .skeleton = MakeSkeleton()});
      assets.Add(s_RagdollId, pk::RagdollAsset{.name = "Character Ragdoll", .skeleton = s_SkeletonId, .ragdoll = definition});

      pk::Scene scene{uint64_t{1}};
      if (hasGround) {
         const pk::Entity ground = scene.CreateEntity("Ground");
         scene.Get<pk::Transform>(ground).Translation = rtm::vector_set(0.0f, -0.5f, 0.0f);
         scene.Add<pk::Collider>(ground, pk::Collider{.HalfExtents = rtm::vector_set(20.0f, 0.5f, 20.0f)});
      }
      character = scene.CreateEntity("Character");
      scene.Get<pk::Transform>(character).Translation = position;
      scene.Add<pk::Animator>(character);
      scene.Add<pk::SkeletonPose>(character, pk::SkeletonPose{.Skeleton = s_SkeletonId});
      scene.Add<pk::Ragdoll>(character, pk::Ragdoll{.Asset = s_RagdollId});
      world.SetScene(std::move(scene));
   }

   pk::JobPool backgroundJobs{{.name = "Background worker", .threadCount = 1}};
   pk::AssetManager assets{{}, backgroundJobs};
   pk::JobPool jobs;
   pk::World world{assets, jobs, {}};
   pk::Entity character;

   pk::Scene& GetScene() {
      return world.GetScene();
   }

   pk::Ragdoll& GetRagdoll() {
      return GetScene().Get<pk::Ragdoll>(character);
   }

   const std::vector<rtm::vqvf>& GetPose() {
      return GetScene().Get<pk::SkeletonPose>(character).ModelPose;
   }

   void Run(const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, FrameTime);
      }
   }
};


void
CheckSamePose(const std::span<const rtm::vqvf> a, const std::span<const rtm::vqvf> b, const float tolerance) {
   REQUIRE(a.size() == b.size());
   for (size_t joint = 0; joint < a.size(); ++joint) {
      CAPTURE(joint);
      CHECK(rtm::vector_length3(rtm::vector_sub(a[joint].translation, b[joint].translation)) < tolerance);
      // The angle between the rotations, from their dot product.
      const float dot = std::abs(rtm::vector_dot(rtm::quat_to_vector(a[joint].rotation), rtm::quat_to_vector(b[joint].rotation)));
      CHECK(dot > 1.0f - tolerance);
   }
}


bool
AreIdentical(const std::span<const rtm::vqvf> a, const std::span<const rtm::vqvf> b) {
   const auto bits = [](const rtm::vqvf& joint) {
      std::array<float, 12> floats{};
      rtm::vector_store(joint.translation, floats.data());
      rtm::quat_store(joint.rotation, floats.data() + 4);
      rtm::vector_store(joint.scale, floats.data() + 8);
      return std::bit_cast<std::array<uint32_t, 12>>(floats);
   };
   return std::ranges::equal(a, b, {}, bits, bits);
}

}


TEST_CASE("A ragdoll's bones are bound to the skeleton's joints, with their rest rotations relative to their parents", "[scene][ragdoll]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   pk::RagdollDefinition definition = MakeDefinition();
   SECTION("Joints are found by name, past joints without bodies") {
      const pk::RagdollBinding binding = pk::BindRagdoll(definition, skeleton);
      REQUIRE(binding.joints.size() == definition.bones.size());
      CHECK(binding.joints[2] == *skeleton.FindJoint("Head"));
      CHECK(binding.jointBones[*skeleton.FindJoint("Chest")] == pk::RagdollBinding::NoBone);
      CHECK(binding.jointBones[*skeleton.FindJoint("LeftForeArm")] == s_ForeArmBone);
   }
   SECTION("Bind rotations are each bone's rotation relative to its parent bone") {
      // A skeleton whose spine is turned a quarter turn about Y relative to the hips: the bone's
      // bind rotation is that turn, though the Chest between turns nothing.
      std::vector<rtm::vqvf> restPose(skeleton.GetRestPose().begin(), skeleton.GetRestPose().end());
      const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 1.5707964f);
      restPose[2].rotation = turn;
      const pk::Skeleton turned(std::vector<std::string>(skeleton.GetJointNames().begin(), skeleton.GetJointNames().end()), std::vector<uint16_t>(skeleton.GetParents().begin(), skeleton.GetParents().end()), restPose);
      const pk::RagdollBinding binding = pk::BindRagdoll(definition, turned);
      CHECK(std::abs(rtm::vector_dot(rtm::quat_to_vector(binding.bindRotations[1]), rtm::quat_to_vector(turn))) > 0.9999f);
      // The head hangs from Spine, and turns with it, so is unturned relative to it.
      CHECK(std::abs(rtm::quat_get_w(binding.bindRotations[2])) > 0.9999f);
   }
   SECTION("A bone naming a joint the skeleton does not have is rejected") {
      definition.bones[3].joint = "LeftShoulder";
      definition.bones[4].parent = "LeftShoulder";
      CHECK_THROWS_WITH(pk::BindRagdoll(definition, skeleton), ContainsSubstring("'LeftShoulder'"));
   }
   SECTION("A bone whose parent's joint is not one of its joint's ancestors is rejected") {
      definition.bones[6].parent = "LeftArm";
      CHECK_THROWS_WITH(pk::BindRagdoll(definition, skeleton), ContainsSubstring("'LeftLeg'") && ContainsSubstring("ancestors"));
   }
}


TEST_CASE("A ragdoll that cannot be bound to its skeleton is reported once, and not built", "[scene][ragdoll]") {
   pk::RagdollDefinition definition = MakeDefinition();
   const bool isMissingJoint = GENERATE(true, false);
   if (isMissingJoint) {
      definition.bones[2].joint = "Skull";
   } else {
      definition.bones[6].parent = "LeftArm";
   }
   CoreLogCapture log;
   RagdollFixture fixture(definition);
   fixture.Run(5);
   CHECK_FALSE(fixture.world.GetPhysics().HasRagdoll(fixture.character));
   CHECK(log.Count("cannot be used on skeleton") == 1);

   // Switched on, it still has none, and the pose stays animation's.
   fixture.GetRagdoll().IsSimulated = true;
   fixture.Run(5);
   CHECK_FALSE(fixture.world.GetPhysics().HasRagdoll(fixture.character));
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   CHECK(log.Count("cannot be used on skeleton") == 1);
}


TEST_CASE("A kinematic ragdoll follows the animated pose, and writes back the pose it was given", "[scene][ragdoll]") {
   RagdollFixture fixture;
   fixture.Run(10);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   REQUIRE(physics.HasRagdoll(fixture.character));
   CHECK(physics.IsRagdollKinematic(fixture.character));
   // Animated, the pose is animation's alone: the rest pose, as nothing plays.
   const pk::Skeleton skeleton = MakeSkeleton();
   const std::vector<rtm::vqvf> restPose(skeleton.GetModelRestPose().begin(), skeleton.GetModelRestPose().end());
   CHECK(AreIdentical(fixture.GetPose(), restPose));
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   // The forearm's body is at its joint, 0.68 m out along the arm and 1.5 m up.
   const std::optional<pk::RagdollBonePose> foreArm = physics.GetRagdollBonePose(fixture.character, s_ForeArmBone);
   REQUIRE(foreArm);
   CHECK_THAT(rtm::vector_get_x(foreArm->position), WithinAbs(0.48f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(foreArm->position), WithinAbs(1.5f, 1e-4f));

   // Switched on while paused, with no blend, the bodies have not moved, so the pose written from
   // them is the pose they were following: joints with bodies from the bodies, the others (Root,
   // Chest, LeftHand) from where they were relative to their parents.
   fixture.world.SetPaused(true);
   fixture.GetRagdoll().IsSimulated = true;
   fixture.GetRagdoll().BlendInTime = 0.0f;
   fixture.Run(1);
   CHECK_FALSE(physics.IsRagdollKinematic(fixture.character));
   CHECK(fixture.GetRagdoll().Weight == 1.0f);
   CheckSamePose(fixture.GetPose(), restPose, 1e-5f);
}


TEST_CASE("Switching a ragdoll on mid-run keeps the momentum the limbs had", "[scene][ragdoll]") {
   const bool isKinematicWhenAnimated = GENERATE(true, false);
   CAPTURE(isKinematicWhenAnimated);
   // High in the air, so that nothing but the switch changes how it moves, running along +X at
   // 3 m/s.
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   fixture.GetRagdoll().IsKinematicWhenAnimated = isKinematicWhenAnimated;
   constexpr float speed = 3.0f;
   const auto run = [&](const int frameCount) {
      for (int frame = 0; frame < frameCount; ++frame) {
         pk::Transform& transform = fixture.GetScene().Get<pk::Transform>(fixture.character);
         transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(speed * FrameTime, 0.0f, 0.0f));
         fixture.Run(1);
      }
   };
   run(20);
   CHECK(fixture.world.GetPhysics().HasRagdoll(fixture.character) == isKinematicWhenAnimated);

   // Switched on in a frame in which it is still running.
   fixture.GetRagdoll().IsSimulated = true;
   run(1);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   REQUIRE(physics.HasRagdoll(fixture.character));
   CHECK_FALSE(physics.IsRagdollKinematic(fixture.character));
   for (uint32_t bone = 0; bone < MakeDefinition().bones.size(); ++bone) {
      CAPTURE(bone);
      const rtm::vector4f velocity = physics.GetRagdollLinearVelocity(fixture.character, bone);
      CHECK_THAT(rtm::vector_get_x(velocity), WithinAbs(speed, 0.05f));
      CHECK_THAT(rtm::vector_get_z(velocity), WithinAbs(0.0f, 0.05f));
   }
   // And it keeps going: the character follows the pelvis, a metre on in a third of a second.
   const float startX = rtm::vector_get_x(fixture.GetScene().Get<pk::Transform>(fixture.character).Translation);
   fixture.Run(20);
   CHECK_THAT(rtm::vector_get_x(fixture.GetScene().Get<pk::Transform>(fixture.character).Translation) - startX, WithinAbs(speed * 20.0f * FrameTime, 0.05f));
}


TEST_CASE("A simulated ragdoll suspends the character's controller, and blending out ends exactly on the animated pose", "[scene][ragdoll]") {
   RagdollFixture fixture;
   fixture.GetScene().Add<pk::CharacterController>(fixture.character);
   fixture.Run(5);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   CHECK_FALSE(physics.IsCharacterSuspended(fixture.character));

   // It falls in a heap: the character follows the pelvis, on the ground.
   fixture.GetRagdoll().IsSimulated = true;
   fixture.Run(1);
   CHECK(physics.IsCharacterSuspended(fixture.character));
   CHECK(fixture.GetRagdoll().Weight > 0.0f);
   CHECK(fixture.GetRagdoll().Weight < 1.0f);
   fixture.Run(120);
   CHECK(fixture.GetRagdoll().Weight == 1.0f);
   const rtm::vector4f pelvis = physics.GetRagdollBonePose(fixture.character, s_HipsBone)->position;
   const rtm::vector4f position = fixture.GetScene().Get<pk::Transform>(fixture.character).Translation;
   CHECK_THAT(rtm::vector_get_x(position), WithinAbs(rtm::vector_get_x(pelvis), 1e-4f));
   CHECK_THAT(rtm::vector_get_z(position), WithinAbs(rtm::vector_get_z(pelvis), 1e-4f));
   CHECK_THAT(rtm::vector_get_y(position), WithinAbs(0.0f, 0.01f));
   CHECK(fixture.world.GetRagdolls().GetFacing(physics, fixture.character).has_value());
   const pk::Skeleton skeleton = MakeSkeleton();
   const std::vector<rtm::vqvf> restPose(skeleton.GetModelRestPose().begin(), skeleton.GetModelRestPose().end());
   CHECK_FALSE(AreIdentical(fixture.GetPose(), restPose));

   // Switched off, animation blends back over a quarter of a second, and ends on its own pose,
   // to the bit; the bodies follow it again, and the controller is back.
   fixture.GetRagdoll().IsSimulated = false;
   fixture.GetRagdoll().BlendOutTime = 0.25f;
   fixture.Run(1);
   CHECK_FALSE(physics.IsCharacterSuspended(fixture.character));
   CHECK(physics.IsRagdollKinematic(fixture.character));
   CHECK(fixture.GetRagdoll().Weight > 0.0f);
   CHECK_FALSE(AreIdentical(fixture.GetPose(), restPose));
   fixture.Run(15);
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   CHECK(AreIdentical(fixture.GetPose(), restPose));
}


TEST_CASE("Soft limits slow a joint as it nears its limit", "[scene][ragdoll]") {
   // The forearm is flung about its elbow, in the air, where nothing else moves it relative to the
   // arm. With soft limits its friction rises over the last half radian before a limit; without,
   // it has its plain friction all the way to the hard limit.
   const auto measure = [](const bool hasSoftLimits) {
      pk::RagdollDefinition definition = MakeDefinition();
      definition.bones[s_ForeArmBone].constraint = MakeHinge({0.0f, -1.0f, 0.0f}, -1.2f, 1.2f);
      definition.jointFriction = 0.05f;
      definition.limitFriction = 5.0f;
      definition.softLimitAngle = hasSoftLimits ? 0.5f : 0.0f;
      RagdollFixture fixture(definition, 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
      pk::Ragdoll& ragdoll = fixture.GetRagdoll();
      ragdoll.IsKinematicWhenAnimated = false;
      ragdoll.IsSimulated = true;
      fixture.Run(1);
      pk::PhysicsWorld& physics = fixture.world.GetPhysics();
      physics.ApplyRagdollAngularImpulse(fixture.character, s_ForeArmBone, rtm::vector_set(0.0f, -0.06f, 0.0f));
      // The fastest the elbow turns within a tenth of a radian of a limit.
      float lastAngle = physics.GetRagdollJointAngles(fixture.character, s_ForeArmBone)->hingeAngle;
      float fastestNearLimit = 0.0f;
      float closest = 10.0f;
      for (int frame = 0; frame < 60; ++frame) {
         fixture.Run(1);
         const float angle = physics.GetRagdollJointAngles(fixture.character, s_ForeArmBone)->hingeAngle;
         const float margin = std::min(1.2f - angle, angle + 1.2f);
         closest = std::min(closest, margin);
         if (margin < 0.1f) {
            fastestNearLimit = std::max(fastestNearLimit, std::abs(angle - lastAngle) / FrameTime);
         }
         lastAngle = angle;
      }
      return std::pair(fastestNearLimit, closest);
   };
   const auto [hard, hardClosest] = measure(false);
   const auto [soft, softClosest] = measure(true);
   CAPTURE(hard, soft, hardClosest, softClosest);
   // Without soft limits it reaches the limit going fast.
   CHECK(hardClosest < 0.05f);
   CHECK(hard > 1.0f);
   // With them, it slows in the band before the limit, and arrives far slower, or stops short.
   CHECK(soft < 0.5f * hard);
   CHECK(softClosest > hardClosest);
}


TEST_CASE("Ragdolls give exactly the same results on any number of threads", "[scene][ragdoll][jobs]") {
   const auto play = [](const uint32_t threadCount) {
      RagdollFixture fixture(MakeDefinition(), threadCount);
      fixture.Run(10);
      fixture.GetRagdoll().IsSimulated = true;
      fixture.Run(60);
      fixture.GetRagdoll().IsSimulated = false;
      fixture.Run(10);
      return fixture.GetPose();
   };
   const std::vector<rtm::vqvf> reference = play(0);
   for (const uint32_t threadCount : {1u, 3u, 8u}) {
      CAPTURE(threadCount);
      CHECK(AreIdentical(play(threadCount), reference));
   }
}


TEST_CASE("A ragdoll's bones are found by their joints' names, from its asset", "[scene][ragdoll]") {
   RagdollFixture fixture;
   pk::RagdollSystem& ragdolls = fixture.world.GetRagdolls();
   const pk::Scene& scene = fixture.GetScene();
   CHECK(ragdolls.GetBoneCount(scene, fixture.character) == MakeDefinition().bones.size());
   CHECK(ragdolls.FindBone(scene, fixture.character, "LeftForeArm") == s_ForeArmBone);
   // A joint without a body is not a bone.
   CHECK_FALSE(ragdolls.FindBone(scene, fixture.character, "Chest").has_value());
   const std::string* name = ragdolls.GetBoneName(scene, fixture.character, s_ForeArmBone);
   REQUIRE(name != nullptr);
   CHECK(*name == "LeftForeArm");
   CHECK(ragdolls.GetBoneName(scene, fixture.character, 99) == nullptr);

   // An entity without a Ragdoll has no bones.
   const pk::Entity other = fixture.GetScene().CreateEntity("Other");
   CHECK(ragdolls.GetBoneCount(scene, other) == 0);
   CHECK_FALSE(ragdolls.FindBone(scene, other, "Hips").has_value());
}


TEST_CASE("Impulses reach a ragdoll switched on in the same frame, and are dropped if it is not simulating", "[scene][ragdoll]") {
   const bool isKinematicWhenAnimated = GENERATE(true, false);
   CAPTURE(isKinematicWhenAnimated);
   // High in the air, so that only the impulse moves it sideways. Without kinematic bodies while
   // animated, its bodies are not even built when it is pushed.
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   fixture.GetRagdoll().IsKinematicWhenAnimated = isKinematicWhenAnimated;
   fixture.Run(5);
   pk::RagdollSystem& ragdolls = fixture.world.GetRagdolls();
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   const rtm::vector4f push = rtm::vector_set(0.0f, 0.0f, 20.0f);

   SECTION("Switched on and pushed in the same frame") {
      fixture.GetRagdoll().IsSimulated = true;
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      // A bone it does not have is passed over.
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, 99, push);
      fixture.Run(1);
      CHECK(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HipsBone)) > 0.2f);
   }
   SECTION("Pushed while animated, then switched on") {
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      ragdolls.ApplyAngularImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      fixture.Run(1);
      fixture.GetRagdoll().IsSimulated = true;
      fixture.Run(1);
      CHECK_THAT(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HipsBone)), WithinAbs(0.0f, 0.01f));
      CHECK(rtm::vector_length3(physics.GetRagdollAngularVelocity(fixture.character, s_HipsBone)) < 0.01f);
   }
}


TEST_CASE("A blast throws bodies at once, and switches on and throws the ragdolls it reaches", "[scene][ragdoll]") {
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   // A box beside the character, and one out of reach, both held in the air.
   const auto makeBox = [&](const rtm::vector4f position) {
      const pk::Entity box = fixture.GetScene().CreateEntity("Box");
      fixture.GetScene().Get<pk::Transform>(box).Translation = position;
      fixture.GetScene().Add<pk::RigidBody>(box, pk::RigidBody{.GravityScale = 0.0f});
      fixture.GetScene().Add<pk::Collider>(box, pk::Collider{.HalfExtents = rtm::vector_set(0.2f)});
      return box;
   };
   const pk::Entity nearBox = makeBox(rtm::vector_set(2.0f, 20.5f, -2.0f));
   const pk::Entity farBox = makeBox(rtm::vector_set(20.0f, 20.5f, -2.0f));
   fixture.Run(5);
   pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   const pk::RagdollBlast blast{.center = rtm::vector_set(0.0f, 20.5f, -2.0f), .radius = 5.0f, .speed = 10.0f};

   SECTION("Bodies and ragdolls in reach are thrown outwards") {
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, blast);
      // The box moves at once, outwards (+X) and up, by its distance: 10 m/s times 1 - 2/5.
      const rtm::vector4f boxVelocity = physics.GetLinearVelocity(nearBox);
      CHECK(rtm::vector_get_x(boxVelocity) > 2.0f);
      CHECK(rtm::vector_get_y(boxVelocity) > 0.5f);
      CHECK(rtm::vector_length3(physics.GetLinearVelocity(farBox)) < 1e-4f);
      CHECK(fixture.GetRagdoll().IsSimulated);

      fixture.Run(1);
      // The ragdoll is thrown away from the centre (+Z), and its limbs tumble.
      CHECK(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HipsBone)) > 1.0f);
      CHECK(rtm::vector_length3(physics.GetRagdollAngularVelocity(fixture.character, s_HipsBone)) > 0.5f);
   }
   SECTION("A blast that does not switch ragdolls on leaves animated ones be") {
      pk::RagdollBlast gentle = blast;
      gentle.isSwitchingOn = false;
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, gentle);
      fixture.Run(1);
      CHECK_FALSE(fixture.GetRagdoll().IsSimulated);
   }
   SECTION("A blast out of reach, or on other layers, does nothing to the ragdoll") {
      pk::RagdollBlast far = blast;
      far.center = rtm::vector_set(0.0f, 0.0f, -2.0f);
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, far);
      pk::RagdollBlast otherLayers = blast;
      otherLayers.layerMask = ~(1u << fixture.GetRagdoll().Layer);
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, otherLayers);
      CHECK_FALSE(fixture.GetRagdoll().IsSimulated);
   }
}
