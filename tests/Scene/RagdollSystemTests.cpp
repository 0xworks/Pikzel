#include "Pikzel/Animation/Clip.h"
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
#include <catch2/generators/catch_generators_range.hpp>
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
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <span>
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
const pk::AssetId s_PoseClipId{.High = 9, .Low = 3};
const pk::AssetId s_UpperBodyMaskId{.High = 9, .Low = 4};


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
constexpr uint32_t s_SpineBone = 1;
constexpr uint32_t s_HeadBone = 2;
constexpr uint32_t s_ArmBone = 3;
constexpr uint32_t s_ForeArmBone = 4;
constexpr uint32_t s_UpLegBone = 5;
constexpr uint32_t s_LegBone = 6;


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


// A heavier upper body, of a grown man's proportions: a waist and a chest, each with a bone of its
// own, holding up the head and arm. Each joint carries several times what its own bone weighs, and
// the waist's the most, so its spring is raised the furthest (see FindMuscleLoadFactors). The one arm
// is as heavy as two.
pk::RagdollDefinition
MakeHeavyDefinition() {
   pk::RagdollDefinition definition;
   definition.bones = {
      MakeBone("Hips", "", MakeCapsule({0.0f, 0.08f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.13f, 0.03f)),
      MakeBone("Spine", "Hips", MakeCapsule({0.0f, 0.12f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.15f, 0.025f), MakeBall({0.0f, 1.0f, 0.0f}, 0.6f, 0.3f)),
      MakeBone("Chest", "Spine", MakeCapsule({0.0f, 0.1f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.16f, 0.075f), MakeBall({0.0f, 1.0f, 0.0f}, 0.6f, 0.3f)),
      MakeBone("Head", "Chest", MakeCapsule({0.0f, 0.17f, 0.0f}, {0.0f, 1.0f, 0.0f}, 0.11f, 0.075f), MakeBall({0.0f, 1.0f, 0.0f}, 0.5f, 0.3f)),
      MakeBone("LeftArm", "Chest", MakeCapsule({0.11f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.075f, 0.115f), MakeBall({1.0f, 0.0f, 0.0f}, 1.5f, 0.35f)),
      MakeBone("LeftForeArm", "LeftArm", MakeCapsule({0.27f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 0.065f, 0.165f), MakeHinge({0.0f, -1.0f, 0.0f}, 0.0f, 2.5f)),
   };
   for (const uint32_t bone : {4u, 5u}) {
      definition.bones[bone].shape.density *= 2.0f;
   }
   return definition;
}


// A clip of one frame holding a pose other than the rest pose: the left arm lowered 0.9 rad from
// the T pose, and its elbow bent 1 rad forwards, within the ragdoll's limits.
pk::ClipAsset
MakePoseClip() {
   const pk::Skeleton skeleton = MakeSkeleton();
   std::vector<pk::ClipJoint> joints(skeleton.GetJointCount());
   std::vector<rtm::quatf> rotations;
   const auto turn = [&](const std::string_view joint, const rtm::vector4f axis, const float angle) {
      joints[*skeleton.FindJoint(joint)].rotation = {.first = static_cast<uint32_t>(rotations.size()), .count = 1};
      rotations.push_back(rtm::quat_from_axis_angle(axis, angle));
   };
   turn("LeftArm", rtm::vector_set(0.0f, 0.0f, 1.0f), -0.9f);
   turn("LeftForeArm", rtm::vector_set(0.0f, -1.0f, 0.0f), 1.0f);
   return pk::ClipAsset{.name = "Pose", .skeleton = s_SkeletonId, .clip = pk::Clip(0.0f, 1, std::move(joints), std::move(rotations), {}, {})};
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
      assets.Add(s_PoseClipId, MakePoseClip());
      // The spine chosen, and so the head and arm hanging from it; the legs not.
      assets.Add(s_UpperBodyMaskId, pk::BoneMaskAsset{.name = "Upper Body", .skeleton = s_SkeletonId, .mask = {.weights = {{"Spine", 1.0f}}}});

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

   // Where a joint of the drawn pose is in the world.
   rtm::vector4f GetJointPosition(const std::string_view joint) {
      const uint16_t index = *MakeSkeleton().FindJoint(joint);
      return rtm::vector_add(GetPose()[index].translation, GetScene().ComputeWorldTransform(character).Translation);
   }

   void Run(const int frameCount, const float frameTime = FrameTime) {
      for (int frame = 0; frame < frameCount; ++frame) {
         world.Update({}, frameTime);
      }
   }
};


// Makes the character fall, with nothing holding its joints.
void
GoLimp(pk::Ragdoll& ragdoll) {
   ragdoll.Strength = 0.0f;
   ragdoll.Mode = pk::RagdollMode::Falling;
}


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


TEST_CASE("A ragdoll's relaxed pose turns each bone from its bind pose by its relaxed rotation", "[scene][ragdoll]") {
   // Rest rotations that differ from joint to joint, including Chest, which has no body and lies
   // between Spine and LeftArm, so that a wrong order of rotations shows.
   const pk::Skeleton unturned = MakeSkeleton();
   std::vector<rtm::vqvf> restPose(unturned.GetRestPose().begin(), unturned.GetRestPose().end());
   for (size_t joint = 0; joint < restPose.size(); ++joint) {
      const rtm::vector4f axis = rtm::vector_normalize3(rtm::vector_set(1.0f, static_cast<float>(joint), 2.0f));
      restPose[joint] = rtm::vqv_set(rtm::quat_from_axis_angle(axis, 0.1f * static_cast<float>(joint + 1)), restPose[joint].translation, restPose[joint].scale);
   }
   const pk::Skeleton skeleton({unturned.GetJointNames().begin(), unturned.GetJointNames().end()}, {unturned.GetParents().begin(), unturned.GetParents().end()}, std::move(restPose));
   const std::span<const rtm::vqvf> rest = skeleton.GetModelRestPose();

   const auto checkSameRotation = [](const rtm::quatf actual, const rtm::quatf expected) {
      CHECK_THAT(std::abs(rtm::quat_dot(actual, expected)), WithinAbs(1.0f, 1e-5f));
   };
   const auto setRelaxed = [](pk::RagdollBone& bone, const rtm::quatf rotation) {
      bone.relaxedRotation = {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
   };

   pk::RagdollDefinition definition = MakeDefinition();
   const pk::RagdollBinding binding = pk::BindRagdoll(definition, skeleton);

   SECTION("With no relaxed rotations, it is the rest pose") {
      const std::vector<rtm::vqvf> pose = pk::MakeRelaxedPose(definition, binding, skeleton);
      REQUIRE(pose.size() == rest.size());
      for (size_t joint = 0; joint < pose.size(); ++joint) {
         checkSameRotation(pose[joint].rotation, rest[joint].rotation);
         CHECK(rtm::vector_all_near_equal3(pose[joint].translation, rest[joint].translation, 1e-5f));
      }
   }

   SECTION("A ball joint takes the whole rotation, relative to its parent bone") {
      const rtm::quatf spine = rtm::quat_from_axis_angle(rtm::vector_set(1.0f, 0.0f, 0.0f), 0.3f);
      const rtm::quatf arm = rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(1.0f, 2.0f, 3.0f)), 0.7f);
      setRelaxed(definition.bones[s_SpineBone], spine);
      setRelaxed(definition.bones[s_ArmBone], arm);
      const std::vector<rtm::vqvf> pose = pk::MakeRelaxedPose(definition, binding, skeleton);

      const uint16_t armJoint = binding.joints[s_ArmBone];
      const uint16_t spineJoint = binding.joints[s_SpineBone];
      const rtm::quatf relative = rtm::quat_mul(pose[armJoint].rotation, rtm::quat_conjugate(pose[spineJoint].rotation));
      checkSameRotation(rtm::quat_mul(relative, rtm::quat_conjugate(binding.bindRotations[s_ArmBone])), arm);
      // The root bone stays, and bones stay joined at their rest lengths.
      checkSameRotation(pose[binding.joints[s_HipsBone]].rotation, rest[binding.joints[s_HipsBone]].rotation);
      const uint16_t foreArmJoint = binding.joints[s_ForeArmBone];
      const float armLength = rtm::vector_distance3(pose[foreArmJoint].translation, pose[armJoint].translation);
      CHECK_THAT(armLength, WithinAbs(0.28f, 1e-5f));
   }

   SECTION("A hinge takes only the turn about its axle") {
      pk::RagdollBone& leg = definition.bones[s_LegBone];
      REQUIRE(leg.constraint.type == pk::RagdollJointType::Hinge);
      const rtm::vector4f axle = rtm::vector_load3(leg.constraint.axis.data());
      const rtm::quatf turn = rtm::quat_from_axis_angle(axle, 0.8f);
      const rtm::vector4f across = rtm::vector_normalize3(rtm::vector_cross3(axle, rtm::vector_set(0.3f, 0.5f, 0.7f)));
      setRelaxed(leg, rtm::quat_mul(turn, rtm::quat_from_axis_angle(across, 0.4f)));
      const std::vector<rtm::vqvf> pose = pk::MakeRelaxedPose(definition, binding, skeleton);

      const rtm::quatf relative = rtm::quat_mul(pose[binding.joints[s_LegBone]].rotation, rtm::quat_conjugate(pose[binding.joints[s_UpLegBone]].rotation));
      checkSameRotation(rtm::quat_mul(relative, rtm::quat_conjugate(binding.bindRotations[s_LegBone])), turn);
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

   // Falling, it still has none, and the pose stays animation's.
   GoLimp(fixture.GetRagdoll());
   fixture.Run(5);
   CHECK_FALSE(fixture.world.GetPhysics().HasRagdoll(fixture.character));
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   CHECK(log.Count("cannot be used on skeleton") == 1);
}


// As a ragdoll file is before any bones are added to it in the editor.
TEST_CASE("A ragdoll with no bones is reported once, and not built", "[scene][ragdoll]") {
   pk::RagdollDefinition definition = MakeDefinition();
   definition.bones.clear();
   CoreLogCapture log;
   RagdollFixture fixture(definition);
   fixture.Run(5);
   CHECK_FALSE(fixture.world.GetPhysics().HasRagdoll(fixture.character));

   // Falling, or powered, it still has none, and the pose stays animation's.
   const bool isPowered = GENERATE(true, false);
   fixture.GetRagdoll().Mode = isPowered ? pk::RagdollMode::Powered : pk::RagdollMode::Falling;
   fixture.Run(5);
   CHECK_FALSE(fixture.world.GetPhysics().HasRagdoll(fixture.character));
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   CHECK(log.Count("it has no bones") == 1);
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

   // Made to fall while paused, with no blend, the bodies have not moved, so the pose written from
   // them is the pose they were following: joints with bodies from the bodies, the others (Root,
   // Chest, LeftHand) from where they were relative to their parents.
   fixture.world.SetPaused(true);
   GoLimp(fixture.GetRagdoll());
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

   // Made to fall in a frame in which it is still running.
   GoLimp(fixture.GetRagdoll());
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


TEST_CASE("A ragdoll started moving has the speed it is given, and is drawn in its pose, in a frame of any length", "[scene][ragdoll]") {
   const bool isKinematicWhenAnimated = GENERATE(true, false);
   // Frame lengths: some too short to take a physics step, some long enough to take several.
   const float startTime = GENERATE(0.002f, 1.0f / 60.0f, 0.03f, 0.05f, 0.1f);
   CAPTURE(isKinematicWhenAnimated, startTime);
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   fixture.GetRagdoll().IsKinematicWhenAnimated = isKinematicWhenAnimated;
   fixture.GetRagdoll().BlendInTime = 0.0f;
   fixture.GetRagdoll().Strength = 0.0f;
   fixture.Run(20);
   // Teleport the character in the frame it starts, which must not count as speed, and start part
   // way between two physics steps.
   fixture.Run(1, 0.007f);
   fixture.GetScene().Get<pk::Transform>(fixture.character).Translation = rtm::vector_set(5.0f, 20.0f, 0.0f);

   constexpr float speed = 7.0f;
   constexpr float elapsed = 0.01f;
   std::vector<rtm::vqvf> earlier = fixture.GetPose();
   for (rtm::vqvf& joint : earlier) {
      joint.translation = rtm::vector_sub(joint.translation, rtm::vector_set(speed * elapsed, 0.0f, 0.0f));
   }
   const float hipsX = rtm::vector_get_x(fixture.GetPose()[*MakeSkeleton().FindJoint("Hips")].translation) + 5.0f;
   REQUIRE(fixture.world.GetRagdolls().StartMoving(fixture.GetScene(), fixture.character, earlier, elapsed));
   fixture.Run(1, startTime);

   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   CHECK(fixture.GetRagdoll().Mode == pk::RagdollMode::Falling);
   for (uint32_t bone = 0; bone < MakeDefinition().bones.size(); ++bone) {
      CAPTURE(bone);
      const rtm::vector4f velocity = physics.GetRagdollLinearVelocity(fixture.character, bone);
      CHECK_THAT(rtm::vector_get_x(velocity), WithinAbs(speed, 0.05f));
      CHECK_THAT(rtm::vector_get_z(velocity), WithinAbs(0.0f, 0.05f));
   }
   // It is drawn in the pose in the first frame, and after that moves on by its speed times each
   // frame's length.
   float x = hipsX;
   CHECK_THAT(rtm::vector_get_x(fixture.GetJointPosition("Hips")), WithinAbs(x, 0.01f));
   for (const float frameTime : {0.004f, 0.03f, 0.011f, 0.05f, 0.002f}) {
      CAPTURE(frameTime);
      fixture.Run(1, frameTime);
      x += speed * frameTime;
      CHECK_THAT(rtm::vector_get_x(fixture.GetJointPosition("Hips")), WithinAbs(x, 0.015f));
   }
}


TEST_CASE("A ragdoll started turning keeps its turn, and its joints together", "[scene][ragdoll]") {
   // A long frame, so that the bodies start well before the pose they are drawn in.
   const float startTime = GENERATE(0.002f, 1.0f / 60.0f, 0.1f);
   CAPTURE(startTime);
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   fixture.GetRagdoll().BlendInTime = 0.0f;
   fixture.GetRagdoll().Strength = 0.0f;
   fixture.Run(5);
   const std::vector<rtm::vqvf> pose = fixture.GetPose();
   constexpr float turnSpeed = 4.0f;
   constexpr float elapsed = 0.01f;
   const rtm::quatf back = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), -turnSpeed * elapsed);
   std::vector<rtm::vqvf> earlier = pose;
   for (rtm::vqvf& joint : earlier) {
      joint.translation = rtm::quat_mul_vector3(joint.translation, back);
      joint.rotation = rtm::quat_mul(joint.rotation, back);
   }
   REQUIRE(fixture.world.GetRagdolls().StartMoving(fixture.GetScene(), fixture.character, earlier, elapsed));
   fixture.Run(1, startTime);
   CHECK_THAT(rtm::vector_get_y(fixture.world.GetPhysics().GetRagdollAngularVelocity(fixture.character, 0)), WithinAbs(turnSpeed, 0.5f));
   // Every joint is still as far from its parent as it was.
   const pk::Skeleton skeleton = MakeSkeleton();
   for (size_t joint = 0; joint < pose.size(); ++joint) {
      const uint16_t parent = skeleton.GetParents()[joint];
      if (parent != pk::NoParent) {
         CAPTURE(joint);
         CHECK_THAT(rtm::vector_distance3(fixture.GetPose()[joint].translation, fixture.GetPose()[parent].translation), WithinAbs(static_cast<float>(rtm::vector_distance3(pose[joint].translation, pose[parent].translation)), 0.01f));
      }
   }
}


TEST_CASE("A ragdoll is not started moving from a pose or time that makes no sense, or while it simulates", "[scene][ragdoll]") {
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   pk::RagdollSystem& ragdolls = fixture.world.GetRagdolls();
   // Before its skeleton has a pose.
   CHECK_FALSE(ragdolls.StartMoving(fixture.GetScene(), fixture.character, {}, 0.01f));
   fixture.Run(5);
   std::vector<rtm::vqvf> earlier = fixture.GetPose();
   for (const float elapsed : {0.0f, -0.01f, std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
      CHECK_FALSE(ragdolls.StartMoving(fixture.GetScene(), fixture.character, earlier, elapsed));
   }
   CHECK_FALSE(ragdolls.StartMoving(fixture.GetScene(), fixture.character, std::span(earlier).first(1), 0.01f));
   CHECK_FALSE(ragdolls.StartMoving(fixture.GetScene(), pk::Entity{}, earlier, 0.01f));
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);

   // Falling already, it goes on as it was.
   GoLimp(fixture.GetRagdoll());
   fixture.Run(5);
   for (rtm::vqvf& joint : earlier) {
      joint.translation = rtm::vector_sub(joint.translation, rtm::vector_set(1.0f, 0.0f, 0.0f));
   }
   CHECK(ragdolls.StartMoving(fixture.GetScene(), fixture.character, earlier, 0.01f));
   fixture.Run(1);
   CHECK_THAT(rtm::vector_get_x(fixture.world.GetPhysics().GetRagdollLinearVelocity(fixture.character, 0)), WithinAbs(0.0f, 0.1f));
}


TEST_CASE("A simulated ragdoll suspends the character's controller, and blending out ends exactly on the animated pose", "[scene][ragdoll]") {
   RagdollFixture fixture;
   fixture.GetScene().Add<pk::CharacterController>(fixture.character);
   fixture.Run(5);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   CHECK_FALSE(physics.IsCharacterSuspended(fixture.character));

   // It falls in a heap: the character follows the pelvis, on the ground.
   GoLimp(fixture.GetRagdoll());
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
   fixture.GetRagdoll().Mode = pk::RagdollMode::Animated;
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


TEST_CASE("A simulated ragdoll's character follows the pelvis at FollowOffset, turned with the character", "[scene][ragdoll]") {
   RagdollFixture fixture;
   GoLimp(fixture.GetRagdoll());
   fixture.Run(120);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   const auto offsetFromPelvis = [&] {
      const rtm::vector4f pelvis = physics.GetRagdollBonePose(fixture.character, s_HipsBone)->position;
      return rtm::vector_sub(fixture.GetScene().Get<pk::Transform>(fixture.character).Translation, pelvis);
   };
   CHECK_THAT(rtm::vector_get_x(offsetFromPelvis()), WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(offsetFromPelvis()), WithinAbs(0.0f, 1e-4f));

   // Turned a quarter turn left, the character's +Z is the world's +X, so a pelvis a quarter of a
   // metre behind it puts the character a quarter of a metre along +X from the pelvis. The
   // offset's height is ignored: the character stays on the ground.
   fixture.GetScene().Get<pk::Transform>(fixture.character).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.5f * std::numbers::pi_v<float>);
   fixture.GetRagdoll().FollowOffset = rtm::vector_set(0.0f, 0.3f, -0.25f);
   fixture.Run(1);
   CHECK_THAT(rtm::vector_get_x(offsetFromPelvis()), WithinAbs(0.25f, 1e-4f));
   CHECK_THAT(rtm::vector_get_z(offsetFromPelvis()), WithinAbs(0.0f, 1e-4f));
   CHECK_THAT(rtm::vector_get_y(fixture.GetScene().Get<pk::Transform>(fixture.character).Translation), WithinAbs(0.0f, 0.01f));
   CHECK(fixture.GetRagdoll().Weight == 1.0f);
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
      GoLimp(ragdoll);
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


TEST_CASE("Fitting a ragdoll again keeps its relaxed pose, within the new limits", "[scene][ragdoll]") {
   const auto toArray = [](const rtm::quatf rotation) {
      return std::array{static_cast<float>(rtm::quat_get_x(rotation)), static_cast<float>(rtm::quat_get_y(rotation)), static_cast<float>(rtm::quat_get_z(rotation)), static_cast<float>(rtm::quat_get_w(rotation))};
   };
   // The angle between two rotations, in radians.
   const auto getDifference = [](const std::array<float, 4>& a, const rtm::quatf b) {
      const float dot = rtm::quat_dot(rtm::quat_load(a.data()), b);
      return 2.0f * std::acos(std::min(std::abs(dot), 1.0f));
   };
   const rtm::vector4f side = rtm::vector_set(1.0f, 0.0f, 0.0f);

   pk::RagdollDefinition previous = MakeDefinition();
   const rtm::quatf spine = rtm::quat_from_axis_angle(side, 0.4f);
   previous.bones[s_SpineBone].relaxedRotation = toArray(spine);
   previous.bones[s_UpLegBone].relaxedRotation = toArray(rtm::quat_from_axis_angle(side, -0.9f));
   previous.bones[s_LegBone].relaxedRotation = toArray(rtm::quat_from_axis_angle(side, 2.0f));
   previous.bones[s_LegBone].muscleStrength = 0.5f;
   std::erase_if(previous.bones, [](const pk::RagdollBone& bone) {
      return bone.joint == "LeftForeArm";
   });

   // The new fit has a tighter hip and knee, and defaults of its own.
   pk::RagdollDefinition fitted = MakeDefinition();
   fitted.bones[s_UpLegBone].constraint.coneAngle = 0.5f;
   fitted.bones[s_LegBone].constraint.upperAngle = 1.5f;
   const rtm::quatf defaultElbow = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, -1.0f, 0.0f), 0.5f);
   fitted.bones[s_ForeArmBone].relaxedRotation = toArray(defaultElbow);
   const pk::RagdollDefinition fit = fitted;
   pk::KeepRelaxedPose(previous, fitted);

   // Within its limits: kept as it was. Outside: turned as far as the new limit.
   CHECK(getDifference(fitted.bones[s_SpineBone].relaxedRotation, spine) < 1e-3f);
   CHECK(getDifference(fitted.bones[s_UpLegBone].relaxedRotation, rtm::quat_from_axis_angle(side, -0.5f)) < 2e-3f);
   CHECK(getDifference(fitted.bones[s_LegBone].relaxedRotation, rtm::quat_from_axis_angle(side, 1.5f)) < 2e-3f);
   // A bone the ragdoll did not have keeps the fit's.
   CHECK(fitted.bones[s_ForeArmBone].relaxedRotation == fit.bones[s_ForeArmBone].relaxedRotation);
   // Doing it again changes nothing, to the last digit.
   pk::RagdollDefinition again = fit;
   pk::KeepRelaxedPose(fitted, again);
   CHECK(again == fitted);
   // Nothing else is carried over.
   for (size_t i = 0; i < fitted.bones.size(); ++i) {
      fitted.bones[i].relaxedRotation = fit.bones[i].relaxedRotation;
   }
   CHECK(fitted == fit);
   CHECK_NOTHROW(pk::CheckRagdollDefinition(fitted));

   // A bone kept as it was, relaxed rotation and all, is not touched.
   pk::RagdollDefinition kept = previous;
   pk::KeepRelaxedPose(previous, kept);
   CHECK(kept == previous);
}


// In free fall nothing but the springs turns the joints, as in zero gravity.
TEST_CASE("A limp body with nothing under it is drawn into its relaxed pose", "[scene][ragdoll]") {
   pk::RagdollDefinition definition = MakeDefinition();
   definition.jointFriction = 0.2f;
   definition.relaxedHertz = 1.0f;
   definition.relaxedDampingRatio = 1.0f;
   const auto setRelaxed = [&](const uint32_t bone, const rtm::vector4f axis, const float angle) {
      const rtm::quatf rotation = rtm::quat_from_axis_angle(axis, angle);
      definition.bones[bone].relaxedRotation = {rtm::quat_get_x(rotation), rtm::quat_get_y(rotation), rtm::quat_get_z(rotation), rtm::quat_get_w(rotation)};
   };

   SECTION("A straight knee is not held at its limit by the soft limit") {
      constexpr float bend = 0.9f;
      definition.limitFriction = 100.0f;
      definition.softLimitAngle = 0.5f;
      setRelaxed(s_LegBone, rtm::vector_load3(definition.bones[s_LegBone].constraint.axis.data()), bend);
      RagdollFixture fixture(definition, 0, false);
      fixture.Run(2);
      GoLimp(fixture.GetRagdoll());
      fixture.Run(120);
      CHECK(fixture.world.GetPhysics().GetRagdollJointAngles(fixture.character, s_LegBone)->hingeAngle > 0.8f * bend);
   }

   SECTION("A thigh carrying a shin gets there as fast as the frequency says") {
      constexpr float swing = 0.4f;
      setRelaxed(s_UpLegBone, rtm::vector_set(1.0f, 0.0f, 0.0f), -swing);
      RagdollFixture fixture(definition, 0, false);
      fixture.Run(2);
      GoLimp(fixture.GetRagdoll());
      const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
      const auto getSwing = [&] {
         const rtm::quatf thigh = physics.GetRagdollBonePose(fixture.character, s_UpLegBone)->rotation;
         const rtm::quatf hips = physics.GetRagdollBonePose(fixture.character, s_HipsBone)->rotation;
         const float dot = std::abs(rtm::vector_dot(rtm::quat_to_vector(thigh), rtm::quat_to_vector(hips)));
         return 2.0f * std::acos(std::min(dot, 1.0f));
      };
      // A critically damped 1 Hz spring is 82% of the way there after half a second.
      fixture.Run(30);
      CAPTURE(getSwing());
      CHECK(getSwing() > 0.6f * swing);
   }
}


TEST_CASE("Ragdolls give exactly the same results on any number of threads", "[scene][ragdoll][jobs]") {
   const auto play = [](const uint32_t threadCount) {
      RagdollFixture fixture(MakeDefinition(), threadCount);
      fixture.Run(10);
      GoLimp(fixture.GetRagdoll());
      fixture.Run(60);
      fixture.GetRagdoll().Mode = pk::RagdollMode::Animated;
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


TEST_CASE("Impulses reach a ragdoll made to fall in the same frame, and are dropped if it is animated", "[scene][ragdoll]") {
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

   SECTION("Made to fall and pushed in the same frame") {
      GoLimp(fixture.GetRagdoll());
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      // A bone it does not have is passed over.
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, 99, push);
      fixture.Run(1);
      CHECK(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HipsBone)) > 0.2f);
   }
   SECTION("Pushed while animated, then made to fall") {
      ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      ragdolls.ApplyAngularImpulse(fixture.GetScene(), fixture.character, s_HipsBone, push);
      fixture.Run(1);
      GoLimp(fixture.GetRagdoll());
      fixture.Run(1);
      CHECK_THAT(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HipsBone)), WithinAbs(0.0f, 0.01f));
      CHECK(rtm::vector_length3(physics.GetRagdollAngularVelocity(fixture.character, s_HipsBone)) < 0.01f);
   }
}


TEST_CASE("A blast throws bodies at once, and knocks down and throws the ragdolls it reaches", "[scene][ragdoll]") {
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
      CHECK(fixture.GetRagdoll().Mode == pk::RagdollMode::Falling);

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
      CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);
   }
   SECTION("A blast out of reach, or on other layers, does nothing to the ragdoll") {
      pk::RagdollBlast far = blast;
      far.center = rtm::vector_set(0.0f, 0.0f, -2.0f);
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, far);
      pk::RagdollBlast otherLayers = blast;
      otherLayers.layerMask = ~(1u << fixture.GetRagdoll().Layer);
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), physics, otherLayers);
      CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);
   }
}


TEST_CASE("A powered ragdoll simulates the bones its mask chooses, and those below them, never the root", "[scene][ragdoll][powered]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::RagdollBinding binding = pk::BindRagdoll(MakeDefinition(), skeleton);
   REQUIRE(binding.parents == std::vector<uint32_t>{pk::RagdollBinding::NoBone, 0, 1, 1, 3, 0, 5, 0, 7});
   std::vector<float> weights(skeleton.GetJointCount(), 0.0f);
   const auto weigh = [&](const std::string_view joint, const float weight) {
      weights[*skeleton.FindJoint(joint)] = weight;
   };

   SECTION("No mask simulates every bone but the root") {
      CHECK(pk::FindPoweredBones(binding, {}) == std::vector<bool>{false, true, true, true, true, true, true, true, true});
   }
   SECTION("A bone below a chosen one is simulated too, as are the joints between") {
      weigh("Spine", 0.5f);
      CHECK(pk::FindPoweredBones(binding, weights) == std::vector<bool>{false, true, true, true, true, false, false, false, false});
   }
   SECTION("A chosen bone's parent stays animated, and the root is never simulated") {
      weigh("LeftForeArm", 1.0f);
      weigh("Hips", 1.0f);
      // Chest and LeftHand have no bodies, so their weights choose nothing.
      weigh("Chest", 1.0f);
      CHECK(pk::FindPoweredBones(binding, weights) == std::vector<bool>{false, false, false, false, true, false, false, false, false});
   }
}


TEST_CASE("A powered bone's spring frequency is the ragdoll's, scaled by the bone's strength and the character's", "[scene][ragdoll][powered]") {
   pk::RagdollDefinition definition = MakeDefinition();
   definition.muscleHertz = 10.0f;
   definition.bones[s_ForeArmBone].muscleStrength = 0.5f;
   CHECK_THAT(pk::GetMuscleHertz(definition, s_SpineBone, 1.0f), WithinAbs(10.0f, 1e-5f));
   CHECK_THAT(pk::GetMuscleHertz(definition, s_SpineBone, 0.25f), WithinAbs(2.5f, 1e-5f));
   CHECK_THAT(pk::GetMuscleHertz(definition, s_ForeArmBone, 1.0f), WithinAbs(5.0f, 1e-5f));
   CHECK_THAT(pk::GetMuscleHertz(definition, s_ForeArmBone, 0.5f), WithinAbs(2.5f, 1e-5f));
   CHECK(pk::GetMuscleHertz(definition, s_SpineBone, 0.0f) == 0.0f);
   CHECK(pk::GetMuscleHertz(definition, s_SpineBone, -1.0f) == 0.0f);
}


TEST_CASE("A powered bone's spring is raised for the load it carries", "[scene][ragdoll][powered]") {
   const pk::RagdollDefinition definition = MakeDefinition();
   const pk::RagdollBinding binding = pk::BindRagdoll(definition, MakeSkeleton());
   RagdollFixture fixture;
   fixture.Run(1);
   std::vector<pk::RagdollBonePose> bones;
   for (uint32_t bone = 0; bone < definition.bones.size(); ++bone) {
      bones.push_back(*fixture.world.GetPhysics().GetRagdollBonePose(fixture.character, bone));
   }
   const std::vector<float> factors = pk::FindMuscleLoadFactors(definition, binding, bones, 1.0f);
   REQUIRE(factors.size() == definition.bones.size());
   CHECK(factors[s_HipsBone] == 1.0f);

   // A forearm carries nothing below it, but turns about its elbow, not its centre: the parallel
   // axis theorem gives sqrt(1 + d^2 / k^2), with d its centre's distance from the joint (0.13) and
   // k^2 its rough radius of gyration squared ((0.09 + 0.045)^2 / 3).
   const float gyrationSquared = 0.135f * 0.135f / 3.0f;
   CHECK_THAT(factors[s_ForeArmBone], WithinAbs(std::sqrt(1.0f + 0.13f * 0.13f / gyrationSquared), 1e-3f));
   // Further up a limb, each joint carries more.
   CHECK(factors[s_ArmBone] > factors[s_ForeArmBone]);
   CHECK(factors[s_UpLegBone] > factors[s_LegBone]);
   // The spine, carrying the head and arm, by more than it would carrying nothing: its centre 0.2
   // from its joint, with k^2 = (0.1 + 0.12)^2 / 3.
   CHECK(factors[s_SpineBone] > std::sqrt(1.0f + 0.2f * 0.2f / (0.22f * 0.22f / 3.0f)) + 1.0f);

   // Poses that do not match the bones scale nothing.
   bones.pop_back();
   CHECK(pk::FindMuscleLoadFactors(definition, binding, bones, 1.0f) == std::vector<float>(definition.bones.size(), 1.0f));
}


TEST_CASE("A powered ragdoll stays with a character that walks and turns", "[scene][ragdoll][powered]") {
   // Turning at a full turn a second while walking at 3 m/s: the kinematic hips swing the upper
   // body round, which its springs must carry, not lag behind, or it would fall over every time
   // the character turned. Springs scaled only by each bone's own inertia (no load factors) lag
   // about 0.17 m here, and fall; with them, about 0.11 m.
   RagdollFixture fixture;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.KnockdownDistance = 0.15f;
   fixture.Run(30);
   constexpr float speed = 3.0f;
   constexpr float turnRate = 2.0f * std::numbers::pi_v<float>;
   float furthest = 0.0f;
   for (int frame = 0; frame < 60; ++frame) {
      pk::Transform& transform = fixture.GetScene().Get<pk::Transform>(fixture.character);
      transform.Rotation = rtm::quat_normalize(rtm::quat_mul(transform.Rotation, rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), turnRate * FrameTime)));
      const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), transform.Rotation);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_mul(forward, speed * FrameTime));
      fixture.Run(1);
      furthest = std::max(furthest, fixture.GetRagdoll().Deviation);
   }
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);
   CHECK(furthest < 0.13f);

   // Stopping dead, the upper body swings on past the animation and back, and must settle at once,
   // not bob: within a few frames it is back with the animation and stays there.
   const auto deviationOver = [&](const int frameCount) {
      float most = 0.0f;
      for (int frame = 0; frame < frameCount; ++frame) {
         fixture.Run(1);
         most = std::max(most, fixture.GetRagdoll().Deviation);
      }
      return most;
   };
   deviationOver(15);
   const float settled = deviationOver(30);
   WARN(settled);
   CHECK(settled < 0.02f);
}


TEST_CASE("A powered ragdoll holds a still pose for as long as it is powered", "[scene][ragdoll][powered]") {
   // Springs too stiff for the solver's sub-steps set neighbouring joints overcorrecting each other,
   // which starts too small to see and takes seconds to grow into the whole upper body shaking.
   const bool isArmLowered = GENERATE(true, false);
   CAPTURE(isArmLowered);
   RagdollFixture fixture(MakeHeavyDefinition());
   if (isArmLowered) {
      fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = s_PoseClipId;
   }
   fixture.Run(5);
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   // Time to sag onto its springs.
   fixture.Run(60);
   const rtm::vector4f settledHead = fixture.GetJointPosition("Head");
   const rtm::vector4f settledHand = fixture.GetJointPosition("LeftHand");
   float headMoved = 0.0f;
   float handMoved = 0.0f;
   for (int frame = 0; frame < 600; ++frame) {
      fixture.Run(1);
      headMoved = std::max<float>(headMoved, rtm::vector_length3(rtm::vector_sub(fixture.GetJointPosition("Head"), settledHead)));
      handMoved = std::max<float>(handMoved, rtm::vector_length3(rtm::vector_sub(fixture.GetJointPosition("LeftHand"), settledHand)));
   }
   CHECK(headMoved < 0.005f);
   CHECK(handMoved < 0.005f);
}


TEST_CASE("A small jump in the animation moves a powered ragdoll no more in short frames than in long ones", "[scene][ragdoll][powered]") {
   // The arm jumps by a few centimetres from one frame to the next, as where a clip loops. Sixteen
   // frames go by for each physics step, so the jump is tried at each of the places between steps.
   constexpr int framesPerStep = 16;
   const int framesBefore = GENERATE(Catch::Generators::range(0, 16));
   CAPTURE(framesBefore);
   RagdollFixture fixture;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   fixture.Run(5);
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   fixture.Run(60);
   constexpr float frameTime = FrameTime / static_cast<float>(framesPerStep);
   fixture.Run(framesBefore, frameTime);
   fixture.GetScene().Get<pk::Transform>(fixture.character).Rotation = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), 0.05f);
   float furthest = 0.0f;
   for (int frame = 0; frame < 30 * framesPerStep; ++frame) {
      fixture.Run(1, frameTime);
      furthest = std::max(furthest, ragdoll.Deviation);
   }
   // The jump itself moves the forearm's centre about 3 cm.
   CHECK(furthest < 0.05f);
}


TEST_CASE("A character put somewhere else without its ragdoll's bodies is powered there at rest", "[scene][ragdoll][powered]") {
   // As gameplay resets a character: its bodies are let go for a frame, and it is powered in the
   // next, before physics has taken a step.
   RagdollFixture fixture;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   const bool wasFalling = GENERATE(true, false);
   CAPTURE(wasFalling);
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   ragdoll.BlendOutTime = 0.0f;
   fixture.Run(5);
   if (wasFalling) {
      GoLimp(ragdoll);
   } else {
      ragdoll.Mode = pk::RagdollMode::Powered;
   }
   fixture.Run(60);
   constexpr float frameTime = FrameTime / 16.0f;
   ragdoll.Mode = pk::RagdollMode::Animated;
   ragdoll.IsKinematicWhenAnimated = false;
   fixture.GetScene().Get<pk::Transform>(fixture.character).Translation = rtm::vector_set(3.0f, 0.0f, 0.0f);
   fixture.Run(1, frameTime);
   ragdoll.IsKinematicWhenAnimated = true;
   ragdoll.BlendInTime = 0.0f;
   ragdoll.Strength = 1.0f;
   ragdoll.Mode = pk::RagdollMode::Powered;
   float furthest = 0.0f;
   for (int frame = 0; frame < 480; ++frame) {
      fixture.Run(1, frameTime);
      furthest = std::max(furthest, ragdoll.Deviation);
   }
   CHECK(ragdoll.Weight == 1.0f);
   CHECK(furthest < 0.02f);
}


TEST_CASE("A powered ragdoll follows the animated pose with its simulated bones, and sags without strength", "[scene][ragdoll][powered]") {
   // The animation lowers the arm and bends the elbow; the arm is held against gravity by its
   // joints alone, as the spine and arm are simulated and only the hips are not.
   RagdollFixture fixture;
   fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = s_PoseClipId;
   fixture.Run(5);
   const rtm::vector4f animatedHand = fixture.GetJointPosition("LeftHand");
   const rtm::vector4f animatedHead = fixture.GetJointPosition("Head");

   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   fixture.Run(90);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   CHECK(physics.IsRagdollBoneKinematic(fixture.character, s_HipsBone));
   CHECK_FALSE(physics.IsRagdollBoneKinematic(fixture.character, s_SpineBone));
   CHECK_FALSE(physics.IsRagdollBoneKinematic(fixture.character, s_ForeArmBone));
   CHECK(physics.IsRagdollBoneKinematic(fixture.character, s_UpLegBone));
   CHECK(physics.IsRagdollBoneKinematic(fixture.character, s_LegBone));
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);
   CHECK(fixture.GetRagdoll().Weight == 1.0f);
   CHECK(fixture.GetRagdoll().Recovery == 1.0f);
   // Close to the animation: within a couple of centimetres, which a stiff spring sags under the
   // arm's weight.
   CHECK(fixture.GetRagdoll().Deviation < 0.02f);
   CHECK(rtm::vector_length3(rtm::vector_sub(fixture.GetJointPosition("LeftHand"), animatedHand)) < 0.03f);
   CHECK(rtm::vector_length3(rtm::vector_sub(fixture.GetJointPosition("Head"), animatedHead)) < 0.02f);

   // With no strength, the joints hold nothing up: the arm falls to the side, hanging from the
   // shoulder.
   ragdoll.Strength = 0.0f;
   fixture.Run(90);
   CHECK(rtm::vector_get_y(fixture.GetJointPosition("LeftHand")) < rtm::vector_get_y(animatedHand) - 0.1f);
   CHECK(fixture.GetRagdoll().Deviation > 0.1f);
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);

   // Switched off, the bones follow the animation again, and the pose blends back to it exactly.
   ragdoll.Mode = pk::RagdollMode::Animated;
   ragdoll.BlendInTime = 0.1f;
   fixture.Run(1);
   CHECK(physics.IsRagdollKinematic(fixture.character));
   CHECK(fixture.GetRagdoll().Weight > 0.0f);
   fixture.Run(10);
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   CHECK(rtm::vector_length3(rtm::vector_sub(fixture.GetJointPosition("LeftHand"), animatedHand)) < 1e-5f);
}


TEST_CASE("A hit gives way, then the powered ragdoll recovers its strength and returns to the animation", "[scene][ragdoll][powered]") {
   RagdollFixture fixture;
   fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = s_PoseClipId;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.HitStrength = 0.1f;
   ragdoll.RecoveryTime = 0.5f;
   fixture.Run(60);
   REQUIRE(fixture.GetRagdoll().Deviation < 0.02f);

   pk::RagdollSystem& ragdolls = fixture.world.GetRagdolls();
   ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_ForeArmBone, rtm::vector_set(0.0f, 0.0f, -3.0f));
   fixture.Run(1);
   CHECK_THAT(fixture.GetRagdoll().Recovery, WithinAbs(0.1f, 1e-6f));
   CHECK(rtm::vector_get_z(fixture.world.GetPhysics().GetRagdollLinearVelocity(fixture.character, s_ForeArmBone)) < -0.5f);
   // It gives under the hit, by a few centimetres, while its strength comes back.
   float furthest = 0.0f;
   for (int frame = 0; frame < 10; ++frame) {
      fixture.Run(1);
      furthest = std::max(furthest, fixture.GetRagdoll().Deviation);
   }
   CHECK(furthest > 0.03f);
   CHECK(fixture.GetRagdoll().Recovery > 0.1f);
   CHECK(fixture.GetRagdoll().Recovery < 1.0f);
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);

   // Half a second to recover, and a little more to settle.
   fixture.Run(60);
   CHECK(fixture.GetRagdoll().Recovery == 1.0f);
   CHECK(fixture.GetRagdoll().Deviation < 0.02f);

   // An impulse to a bone that follows the animation moves nothing, but is still a hit.
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   fixture.Run(1);
   ragdolls.ApplyImpulse(fixture.GetScene(), fixture.character, s_LegBone, rtm::vector_set(0.0f, 0.0f, -3.0f));
   fixture.Run(1);
   CHECK(fixture.GetRagdoll().Recovery < 0.2f);
}


TEST_CASE("A blast reaches a ragdoll powered in the same frame, as the character recoils", "[scene][ragdoll][powered]") {
   const bool isKinematicWhenAnimated = GENERATE(true, false);
   CAPTURE(isKinematicWhenAnimated);
   // Running forwards (+Z) into a wall, as a stagger begins.
   RagdollFixture fixture;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.IsKinematicWhenAnimated = isKinematicWhenAnimated;
   ragdoll.HitStrength = 0.1f;
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   const auto move = [&](const float speed) {
      pk::Transform& transform = fixture.GetScene().Get<pk::Transform>(fixture.character);
      transform.Translation = rtm::vector_add(transform.Translation, rtm::vector_set(0.0f, 0.0f, speed * FrameTime));
      fixture.Run(1);
   };
   for (int frame = 0; frame < 10; ++frame) {
      move(4.0f);
   }

   // Powered, blasted from in front and thrown back (-Z) in one frame. The upper body must not
   // carry on at the speed it ran at while it followed the animation: thrown back with the
   // character, and further by the blast, its strength given way.
   ragdoll.Mode = pk::RagdollMode::Powered;
   const rtm::vector4f head = fixture.GetJointPosition("Head");
   const pk::RagdollBlast blast{.center = rtm::vector_add(head, rtm::vector_set(0.0f, 0.0f, 1.0f)), .radius = 3.0f, .speed = 5.0f, .isSwitchingOn = false};
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), fixture.world.GetPhysics(), blast);
   move(-2.0f);
   CHECK(fixture.GetRagdoll().Recovery < 0.2f);
   CHECK(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_HeadBone)) < -3.0f);
   CHECK(rtm::vector_get_z(physics.GetRagdollLinearVelocity(fixture.character, s_ForeArmBone)) < -3.0f);
   for (int frame = 0; frame < 4; ++frame) {
      move(-2.0f);
   }
   // Behind the animated head, which recoils too.
   const rtm::vector4f animatedHead = rtm::vector_add(head, rtm::vector_set(0.0f, 0.0f, -2.0f * 5.0f * FrameTime));
   CHECK(rtm::vector_get_z(fixture.GetJointPosition("Head")) < rtm::vector_get_z(animatedHead) - 0.03f);
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);
}


TEST_CASE("A powered ragdoll knocked too far from the animation loses its balance and falls", "[scene][ragdoll][powered]") {
   RagdollFixture fixture;
   fixture.GetScene().Add<pk::CharacterController>(fixture.character);
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.KnockdownDistance = 0.3f;
   fixture.Run(30);
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   REQUIRE_FALSE(physics.IsRagdollKinematic(fixture.character));
   CHECK(fixture.GetRagdoll().Mode != pk::RagdollMode::Falling);

   // A hard shove to the head, enough to throw it past KnockdownDistance: the ragdoll goes limp, every
   // bone dynamic, the controller suspended, with its head thrown well back.
   fixture.world.GetRagdolls().ApplyImpulse(fixture.GetScene(), fixture.character, s_HeadBone, rtm::vector_set(0.0f, 0.0f, -100.0f));
   int frames = 0;
   while (fixture.GetRagdoll().Mode != pk::RagdollMode::Falling && frames < 30) {
      fixture.Run(1);
      ++frames;
   }
   CHECK(fixture.GetRagdoll().Mode == pk::RagdollMode::Falling);
   fixture.Run(1);
   CHECK(physics.IsCharacterSuspended(fixture.character));
   for (uint32_t bone = 0; bone < MakeDefinition().bones.size(); ++bone) {
      CAPTURE(bone);
      CHECK_FALSE(physics.IsRagdollBoneKinematic(fixture.character, bone));
   }
   CHECK(rtm::vector_get_z(physics.GetRagdollBonePose(fixture.character, s_HeadBone)->position) < -0.15f);

   // Got up again, it is powered again only once animation has the whole pose back.
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.BlendOutTime = 0.25f;
   fixture.Run(1);
   CHECK(physics.IsRagdollKinematic(fixture.character));
   fixture.Run(15);
   CHECK(fixture.GetRagdoll().Weight == 0.0f);
   fixture.Run(1);
   CHECK_FALSE(physics.IsRagdollBoneKinematic(fixture.character, s_SpineBone));
}


TEST_CASE("A powered ragdoll that is knocked down falls with its Knockdown Strength, and one that is made to fall with its Strength", "[scene][ragdoll][powered]") {
   RagdollFixture fixture;
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.KnockdownDistance = 0.3f;
   const float knockdownStrength = GENERATE(0.0f, 0.5f);
   CAPTURE(knockdownStrength);
   ragdoll.KnockdownStrength = knockdownStrength;
   fixture.Run(30);
   REQUIRE(ragdoll.Mode == pk::RagdollMode::Powered);
   // How stiff the falling character's elbow is: how far a flick turns it.
   const auto flick = [&] {
      pk::PhysicsWorld& physics = fixture.world.GetPhysics();
      const float before = physics.GetRagdollJointAngles(fixture.character, s_ForeArmBone)->hingeAngle;
      physics.ApplyRagdollAngularImpulse(fixture.character, s_ForeArmBone, rtm::vector_set(0.0f, -0.08f, 0.0f));
      fixture.Run(4);
      return std::abs(physics.GetRagdollJointAngles(fixture.character, s_ForeArmBone)->hingeAngle - before);
   };

   SECTION("Knocked down, it uses Knockdown Strength, and keeps its Strength") {
      fixture.world.GetRagdolls().ApplyImpulse(fixture.GetScene(), fixture.character, s_HeadBone, rtm::vector_set(0.0f, 0.0f, -100.0f));
      for (int frame = 0; frame < 30 && ragdoll.Mode != pk::RagdollMode::Falling; ++frame) {
         fixture.Run(1);
      }
      REQUIRE(ragdoll.Mode == pk::RagdollMode::Falling);
      CHECK(ragdoll.IsKnockedDown);
      CHECK_THAT(ragdoll.Tone, WithinAbs(knockdownStrength > 0.0f ? 1.0f : 0.0f, 1e-6f));
      CHECK(ragdoll.Strength == 1.0f);

      // Setting Falling again, as a script that takes the fall over might, changes nothing.
      ragdoll.Mode = pk::RagdollMode::Falling;
      fixture.Run(1);
      CHECK(ragdoll.IsKnockedDown);

      // One change of mode has it up and powered, as it was. The next fall is its own.
      ragdoll.BlendOutTime = 0.1f;
      ragdoll.Mode = pk::RagdollMode::Powered;
      fixture.Run(30);
      CHECK(ragdoll.Mode == pk::RagdollMode::Powered);
      CHECK_FALSE(ragdoll.IsKnockedDown);
      CHECK_FALSE(fixture.world.GetPhysics().IsRagdollBoneKinematic(fixture.character, s_SpineBone));
      CHECK(ragdoll.Deviation < 0.05f);
      ragdoll.Mode = pk::RagdollMode::Falling;
      fixture.Run(1);
      CHECK_FALSE(ragdoll.IsKnockedDown);
      CHECK(ragdoll.Tone == 1.0f);
   }
   SECTION("Made to fall, it uses Strength") {
      ragdoll.Mode = pk::RagdollMode::Falling;
      fixture.Run(1);
      CHECK_FALSE(ragdoll.IsKnockedDown);
      CHECK(ragdoll.Tone == 1.0f);
      const float stiff = flick();
      fixture.Run(120);
      // Its muscles spent, the same flick turns the elbow much further.
      CHECK(ragdoll.Tone == 0.0f);
      CAPTURE(stiff);
      CHECK(flick() > 3.0f * stiff);
   }
}


TEST_CASE("A blast makes a ragdoll fall with its Knockdown Strength, unless gameplay made it fall first", "[scene][ragdoll]") {
   RagdollFixture fixture(MakeDefinition(), 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Mode = GENERATE(pk::RagdollMode::Animated, pk::RagdollMode::Powered);
   fixture.Run(5);
   const pk::RagdollBlast blast{.center = rtm::vector_set(0.0f, 20.5f, -2.0f), .radius = 5.0f, .speed = 10.0f};
   const auto applyBlast = [&] {
      fixture.world.GetRagdolls().ApplyBlast(fixture.GetScene(), fixture.world.GetPhysics(), blast);
   };

   SECTION("Blasted, it is limp, though its Strength is full") {
      applyBlast();
      fixture.Run(1);
      CHECK(ragdoll.Mode == pk::RagdollMode::Falling);
      CHECK(ragdoll.IsKnockedDown);
      CHECK(ragdoll.Tone == 0.0f);
   }
   SECTION("Already falling, it keeps its Strength") {
      ragdoll.Mode = pk::RagdollMode::Falling;
      applyBlast();
      fixture.Run(1);
      CHECK_FALSE(ragdoll.IsKnockedDown);
      CHECK(ragdoll.Tone == 1.0f);
   }
   SECTION("StartMoving in the same frame takes the fall over") {
      applyBlast();
      const std::vector<rtm::vqvf> pose = fixture.GetPose();
      REQUIRE(fixture.world.GetRagdolls().StartMoving(fixture.GetScene(), fixture.character, pose, 0.01f));
      fixture.Run(1);
      CHECK(ragdoll.Mode == pk::RagdollMode::Falling);
      CHECK_FALSE(ragdoll.IsKnockedDown);
      CHECK(ragdoll.Tone == 1.0f);
   }
}


TEST_CASE("A ragdoll goes between any two of its modes, blending the pose", "[scene][ragdoll][powered]") {
   RagdollFixture fixture;
   fixture.GetScene().Add<pk::CharacterController>(fixture.character);
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.BlendInTime = 0.1f;
   ragdoll.BlendOutTime = 0.2f;
   const pk::PhysicsWorld& physics = fixture.world.GetPhysics();
   const pk::RagdollMode from = GENERATE(pk::RagdollMode::Animated, pk::RagdollMode::Powered, pk::RagdollMode::Falling);
   const pk::RagdollMode to = GENERATE(pk::RagdollMode::Animated, pk::RagdollMode::Powered, pk::RagdollMode::Falling);
   CAPTURE(static_cast<int>(from), static_cast<int>(to));
   ragdoll.Mode = from;
   fixture.Run(30);
   CHECK(ragdoll.Weight == (from == pk::RagdollMode::Animated ? 0.0f : 1.0f));

   ragdoll.Mode = to;
   fixture.Run(1);
   if (from == pk::RagdollMode::Falling && to == pk::RagdollMode::Powered) {
      // Getting up: nothing is simulated until the animation has the whole pose.
      CHECK(ragdoll.Weight > 0.0f);
      CHECK(ragdoll.Weight < 1.0f);
      CHECK(physics.IsRagdollKinematic(fixture.character));
   }
   fixture.Run(30);
   CHECK(ragdoll.Mode == to);
   CHECK(ragdoll.Weight == (to == pk::RagdollMode::Animated ? 0.0f : 1.0f));
   CHECK(physics.IsCharacterSuspended(fixture.character) == (to == pk::RagdollMode::Falling));
   CHECK(physics.IsRagdollBoneKinematic(fixture.character, s_HipsBone) == (to != pk::RagdollMode::Falling));
   CHECK(physics.IsRagdollBoneKinematic(fixture.character, s_SpineBone) == (to == pk::RagdollMode::Animated));
}


TEST_CASE("A ragdoll that falls with strength holds the animated pose at first, then goes limp", "[scene][ragdoll][powered]") {
   // In the air, the animation bending the elbow 1 rad, the forearm is flung towards its limit as
   // the character starts to fall. Limp, it carries on to the limit; with strength, its muscles pull it
   // back to the animated bend. Little friction, so that only the spring holds it.
   const auto fling = [](const float strength) {
      pk::RagdollDefinition definition = MakeDefinition();
      definition.jointFriction = 0.05f;
      RagdollFixture fixture(definition, 0, false, rtm::vector_set(0.0f, 20.0f, 0.0f));
      fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = s_PoseClipId;
      fixture.Run(5);
      pk::Ragdoll& ragdoll = fixture.GetRagdoll();
      ragdoll.Strength = strength;
      ragdoll.FadeTime = 1.0f;
      ragdoll.Mode = pk::RagdollMode::Falling;
      fixture.Run(1);
      CHECK_THAT(fixture.GetRagdoll().Tone, WithinAbs(strength > 0.0f ? 1.0f : 0.0f, 1e-6f));
      pk::PhysicsWorld& physics = fixture.world.GetPhysics();
      physics.ApplyRagdollAngularImpulse(fixture.character, s_ForeArmBone, rtm::vector_set(0.0f, -0.08f, 0.0f));
      fixture.Run(20);
      const float angle = physics.GetRagdollJointAngles(fixture.character, s_ForeArmBone)->hingeAngle;
      // The strength fades over the second, and is gone after it.
      CHECK(fixture.GetRagdoll().Tone < (strength > 0.0f ? 1.0f : 1e-6f));
      fixture.Run(45);
      CHECK(fixture.GetRagdoll().Tone == 0.0f);
      return angle;
   };
   const float limp = fling(0.0f);
   const float braced = fling(0.5f);
   CAPTURE(limp, braced);
   CHECK(std::abs(limp - 1.0f) > 0.5f);
   CHECK(std::abs(braced - 1.0f) < 0.2f);
}


TEST_CASE("Joints without a body follow the animation while a falling ragdoll has strength, then stay", "[scene][ragdoll]") {
   // LeftHand has no body. The clip that turns it starts only once the ragdoll has the pose.
   const bool isBracing = GENERATE(false, true);
   CAPTURE(isBracing);
   RagdollFixture fixture;
   constexpr pk::AssetId handClipId{.High = 7, .Low = 77};
   const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 0.0f, 1.0f), 0.8f);
   const pk::Skeleton skeleton = MakeSkeleton();
   std::vector<pk::ClipJoint> joints(skeleton.GetJointCount());
   joints[*skeleton.FindJoint("LeftHand")].rotation = {.first = 0, .count = 1};
   fixture.assets.Add(handClipId, pk::ClipAsset{.name = "Hand", .skeleton = s_SkeletonId, .clip = pk::Clip(0.0f, 1, std::move(joints), {turn}, {}, {})});
   // How far the hand is turned from the forearm.
   const auto getHandAngle = [&] {
      const rtm::quatf hand = fixture.GetPose()[*skeleton.FindJoint("LeftHand")].rotation;
      const rtm::quatf foreArm = fixture.GetPose()[*skeleton.FindJoint("LeftForeArm")].rotation;
      const float dot = std::abs(rtm::vector_dot(rtm::quat_to_vector(hand), rtm::quat_to_vector(foreArm)));
      return 2.0f * std::acos(std::min(dot, 1.0f));
   };
   fixture.Run(5);
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   ragdoll.Strength = isBracing ? 0.2f : 0.0f;
   ragdoll.FadeTime = 0.5f;
   ragdoll.Mode = pk::RagdollMode::Falling;
   fixture.Run(1);
   CHECK_THAT(getHandAngle(), WithinAbs(0.0f, 1e-2f));

   fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = handClipId;
   fixture.Run(20);
   CHECK_THAT(getHandAngle(), WithinAbs(isBracing ? 0.8f : 0.0f, 1e-2f));

   // With the strength gone, it no longer follows.
   fixture.Run(20);
   REQUIRE(fixture.GetRagdoll().Tone == 0.0f);
   fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = {};
   fixture.Run(10);
   CHECK_THAT(getHandAngle(), WithinAbs(isBracing ? 0.8f : 0.0f, 1e-2f));
}


TEST_CASE("Only the joints a powered ragdoll simulates are its own, but every joint of a limp one", "[scene][ragdoll][powered]") {
   RagdollFixture fixture;
   const pk::Id id = fixture.GetScene().Get<const pk::Id>(fixture.character);
   const auto getWeight = [&](const std::string_view joint) {
      return fixture.world.GetRagdolls().GetJointWeight(id, joint);
   };
   pk::Ragdoll& ragdoll = fixture.GetRagdoll();
   fixture.Run(5);
   CHECK(getWeight("Spine") == 0.0f);

   ragdoll.Mode = pk::RagdollMode::Powered;
   ragdoll.PoweredMask = s_UpperBodyMaskId;
   fixture.Run(30);
   CHECK(getWeight("Spine") == 1.0f);
   // Without bodies of their own, they ride on the forearm and the spine.
   CHECK(getWeight("LeftHand") == 1.0f);
   CHECK(getWeight("Chest") == 1.0f);
   CHECK(getWeight("Hips") == 0.0f);
   CHECK(getWeight("LeftLeg") == 0.0f);
   CHECK(getWeight("NoSuchJoint") == 0.0f);

   // Blending back from the reel, the legs are still not the ragdoll's.
   ragdoll.Mode = pk::RagdollMode::Animated;
   fixture.Run(2);
   CHECK(getWeight("Spine") > 0.0f);
   CHECK(getWeight("Spine") < 1.0f);
   CHECK(getWeight("LeftLeg") == 0.0f);

   // Limp, and blending out of it, every joint is, whatever was powered before.
   GoLimp(ragdoll);
   fixture.Run(30);
   CHECK(getWeight("LeftLeg") == 1.0f);
   ragdoll.Mode = pk::RagdollMode::Animated;
   ragdoll.BlendOutTime = 0.25f;
   fixture.Run(5);
   CHECK(getWeight("LeftLeg") > 0.0f);
   CHECK(getWeight("LeftLeg") < 1.0f);
   CHECK(getWeight("LeftLeg") == fixture.GetRagdoll().Weight);

   // Powered whole, the legs are the ragdoll's too.
   fixture.Run(30);
   ragdoll.PoweredMask = {};
   ragdoll.Strength = 1.0f;
   ragdoll.Mode = pk::RagdollMode::Powered;
   fixture.Run(30);
   CHECK(getWeight("LeftLeg") == 1.0f);
}


TEST_CASE("Powered ragdolls give exactly the same results on any number of threads", "[scene][ragdoll][powered][jobs]") {
   const auto play = [](const uint32_t threadCount) {
      RagdollFixture fixture(MakeDefinition(), threadCount);
      fixture.GetScene().Get<pk::Animator>(fixture.character).Clip = s_PoseClipId;
      fixture.GetRagdoll().Mode = pk::RagdollMode::Powered;
      fixture.Run(10);
      fixture.world.GetRagdolls().ApplyImpulse(fixture.GetScene(), fixture.character, s_ArmBone, rtm::vector_set(0.0f, 2.0f, -2.0f));
      fixture.Run(40);
      return fixture.GetPose();
   };
   const std::vector<rtm::vqvf> reference = play(0);
   for (const uint32_t threadCount : {1u, 3u, 8u}) {
      CAPTURE(threadCount);
      CHECK(AreIdentical(play(threadCount), reference));
   }
}
