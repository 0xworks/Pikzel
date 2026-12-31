#include "Pikzel/Animation/Skeleton.h"
#include "Pikzel/Asset/AssetTypes.h"
#include "Pikzel/Asset/RagdollFitting.h"
#include "Pikzel/Physics/RagdollDefinition.h"
#include "PikzelAssetPipeline/FbxImporter.h"
#include "PikzelAssetPipeline/ModelSplitter.h"
#include "PikzelAssetPipeline/RagdollFile.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <rtm/matrix3x4f.h>
#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

namespace {

constexpr float s_Pi = std::numbers::pi_v<float>;
constexpr float s_Degree = s_Pi / 180.0f;

// A humanoid in a T-pose, 1.7 m tall, named as Mixamo names its joints (with its prefix, which
// fitting must see past), standing at the origin facing +Z, with its left towards +X. The hips are
// turned by yaw about the vertical, turning the whole character, so that the fit can be checked to
// find the character's directions rather than assume them.
struct TestJoint {
   std::string name;
   uint16_t parent = pk::NoParent;
   // Where the joint is in the unturned character. An array rather than an rtm vector, whose
   // alignment would pad the struct.
   std::array<float, 3> position = {};
   // The cross-section of the body around the bone from this joint to its first child, across and
   // through the body, or 0 for no vertices.
   float width = 0.0f;
   float depth = 0.0f;
};

std::vector<TestJoint>
MakeJoints() {
   std::vector<TestJoint> joints = {
      {"mixamorig:Hips", pk::NoParent, std::array{0.0f, 1.0f, 0.0f}, 0.16f, 0.11f},
      {"mixamorig:Spine", 0, std::array{0.0f, 1.1f, 0.0f}, 0.15f, 0.1f},
      {"mixamorig:Spine1", 1, std::array{0.0f, 1.25f, 0.0f}, 0.16f, 0.1f},
      {"mixamorig:Spine2", 2, std::array{0.0f, 1.4f, 0.0f}, 0.18f, 0.11f},
      {"mixamorig:Neck", 3, std::array{0.0f, 1.55f, 0.0f}, 0.05f, 0.05f},
      {"mixamorig:Head", 4, std::array{0.0f, 1.62f, 0.0f}, 0.09f, 0.1f},
      {"mixamorig:HeadTop_End", 5, std::array{0.0f, 1.8f, 0.0f}},
   };
   for (const float side : {1.0f, -1.0f}) {
      const std::string prefix = side > 0.0f ? "mixamorig:Left" : "mixamorig:Right";
      const auto at = [&](const float x, const float y, const float z) {
         return std::array{side * x, y, z};
      };
      const auto first = static_cast<uint16_t>(joints.size());
      joints.push_back({prefix + "Shoulder", 3, at(0.05f, 1.48f, 0.0f), 0.05f, 0.05f});
      joints.push_back({prefix + "Arm", first, at(0.17f, 1.48f, 0.0f), 0.05f, 0.05f});
      joints.push_back({prefix + "ForeArm", static_cast<uint16_t>(first + 1), at(0.45f, 1.48f, 0.0f), 0.04f, 0.04f});
      joints.push_back({prefix + "Hand", static_cast<uint16_t>(first + 2), at(0.7f, 1.48f, 0.0f), 0.04f, 0.02f});
      joints.push_back({prefix + "HandMiddle1", static_cast<uint16_t>(first + 3), at(0.8f, 1.48f, 0.0f)});
   }
   for (const float side : {1.0f, -1.0f}) {
      const std::string prefix = side > 0.0f ? "mixamorig:Left" : "mixamorig:Right";
      const auto at = [&](const float x, const float y, const float z) {
         return std::array{side * x, y, z};
      };
      const auto first = static_cast<uint16_t>(joints.size());
      joints.push_back({prefix + "UpLeg", 0, at(0.09f, 0.95f, 0.0f), 0.07f, 0.07f});
      joints.push_back({prefix + "Leg", first, at(0.09f, 0.52f, 0.0f), 0.05f, 0.05f});
      joints.push_back({prefix + "Foot", static_cast<uint16_t>(first + 1), at(0.09f, 0.08f, 0.0f), 0.04f, 0.04f});
      joints.push_back({prefix + "ToeBase", static_cast<uint16_t>(first + 2), at(0.09f, 0.0f, 0.13f)});
   }
   return joints;
}


struct TestCharacter {
   pk::Skeleton skeleton;
   pk::MeshAsset mesh;
   // The joint each vertex is skinned to, by name.
   std::vector<std::string> vertexJoints;
};


rtm::vector4f
GetPosition(const TestJoint& joint) {
   return rtm::vector_load3(joint.position.data());
}


TestCharacter
MakeCharacter(const float yaw) {
   const std::vector<TestJoint> joints = MakeJoints();
   const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw);
   std::vector<std::string> names;
   std::vector<uint16_t> parents;
   std::vector<rtm::vqvf> restPose;
   for (const TestJoint& joint : joints) {
      names.push_back(joint.name);
      parents.push_back(joint.parent);
      if (joint.parent == pk::NoParent) {
         restPose.push_back(rtm::vqv_set(turn, GetPosition(joint), rtm::vector_set(1.0f)));
      } else {
         restPose.push_back(rtm::vqv_set(rtm::quat_identity(), rtm::vector_sub(GetPosition(joint), GetPosition(joints[joint.parent])), rtm::vector_set(1.0f)));
      }
   }
   TestCharacter character{.skeleton = pk::Skeleton(names, parents, restPose)};

   // Rings of vertices around each bone, from its joint to its first child, as an elliptical
   // cylinder, each vertex skinned wholly to the joint. Vertices are made in the unturned
   // character, then turned with it about the hips.
   pk::MeshSkin skin;
   const rtm::vector4f hips = GetPosition(joints[0]);
   for (uint16_t i = 0; i < joints.size(); ++i) {
      const TestJoint& joint = joints[i];
      skin.joints.push_back(i);
      skin.inverseBindMatrices.push_back(rtm::matrix_from_vqv(character.skeleton.GetInverseModelRestPose()[i]));
      const auto child = std::ranges::find(joints, i, &TestJoint::parent);
      if (joint.width <= 0.0f || child == joints.end()) {
         continue;
      }
      const rtm::vector4f along = rtm::vector_sub(GetPosition(*child), GetPosition(joint));
      const rtm::vector4f direction = rtm::vector_normalize3(along);
      // Across the body is X for a bone up or down it, or Y for an arm along X; through it, Z.
      const rtm::vector4f across = std::abs(rtm::vector_get_x(direction)) > 0.7f ? rtm::vector_set(0.0f, 1.0f, 0.0f) : rtm::vector_set(1.0f, 0.0f, 0.0f);
      const rtm::vector4f through = rtm::vector_set(0.0f, 0.0f, 1.0f);
      for (int ring = 0; ring <= 6; ++ring) {
         const rtm::vector4f centre = rtm::vector_add(GetPosition(joint), rtm::vector_mul(along, static_cast<float>(ring) / 6.0f));
         for (int step = 0; step < 12; ++step) {
            const float angle = 2.0f * s_Pi * static_cast<float>(step) / 12.0f;
            const rtm::vector4f offset = rtm::vector_add(rtm::vector_mul(across, joint.width * std::cos(angle)), rtm::vector_mul(through, joint.depth * std::sin(angle)));
            const rtm::vector4f unturned = rtm::vector_add(centre, offset);
            const rtm::vector4f position = rtm::vector_add(hips, rtm::quat_mul_vector3(rtm::vector_sub(unturned, hips), turn));
            pk::MeshVertex vertex;
            rtm::vector_store3(position, vertex.position.data());
            character.mesh.vertices.push_back(vertex);
            skin.vertices.push_back({.joints = {i, 0, 0, 0}, .weights = {1.0f, 0.0f, 0.0f, 0.0f}});
            character.vertexJoints.push_back(joint.name);
         }
      }
   }
   character.mesh.skin = std::move(skin);
   return character;
}


const pk::RagdollBone*
FindBone(const pk::RagdollDefinition& ragdoll, const std::string& joint) {
   const auto found = std::ranges::find(ragdoll.bones, joint, &pk::RagdollBone::joint);
   return found != ragdoll.bones.end() ? &*found : nullptr;
}


rtm::vector4f
ToModelDirection(const pk::Skeleton& skeleton, const std::string& joint, const std::array<float, 3>& direction) {
   const uint16_t index = *skeleton.FindJoint(joint);
   return rtm::quat_mul_vector3(rtm::vector_load3(direction.data()), skeleton.GetModelRestPose()[index].rotation);
}


// The share of points inside the bone's capsule, all in model space.
float
GetContainedShare(const pk::Skeleton& skeleton, const pk::RagdollBone& bone, const std::span<const rtm::vector4f> points) {
   const uint16_t index = *skeleton.FindJoint(bone.joint);
   const rtm::vqvf& jointPose = skeleton.GetModelRestPose()[index];
   const rtm::vector4f center = rtm::vector_add(jointPose.translation, rtm::quat_mul_vector3(rtm::vector_load3(bone.shape.center.data()), jointPose.rotation));
   const rtm::vector4f axis = ToModelDirection(skeleton, bone.joint, bone.shape.axis);
   std::size_t inside = 0;
   for (const rtm::vector4f point : points) {
      const rtm::vector4f offset = rtm::vector_sub(point, center);
      const float projection = rtm::vector_dot3(offset, axis);
      const float along = std::clamp(projection, -bone.shape.halfLength, bone.shape.halfLength);
      const float distance = rtm::vector_length3(rtm::vector_sub(offset, rtm::vector_mul(axis, along)));
      inside += distance <= bone.shape.radius * 1.001f ? 1 : 0;
   }
   return points.empty() ? 1.0f : static_cast<float>(inside) / static_cast<float>(points.size());
}


float
GetRotationAngle(const std::array<float, 4>& rotation) {
   return 2.0f * std::acos(std::clamp(std::abs(rotation[3]), 0.0f, 1.0f));
}

}


TEST_CASE("Fitting a ragdoll chooses a humanoid's dozen joints, whichever way it faces", "[asset][ragdoll]") {
   const float yaw = GENERATE(0.0f, 90.0f * s_Degree, 180.0f * s_Degree);
   const TestCharacter character = MakeCharacter(yaw);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes);
   CHECK_NOTHROW(pk::CheckRagdollDefinition(ragdoll));

   // The hips; the first and last spine joints, the one between riding with them; the neck,
   // carrying the head; and the upper and lower arms and legs. In joint order, parents first.
   std::vector<std::string> joints;
   for (const pk::RagdollBone& bone : ragdoll.bones) {
      joints.push_back(bone.joint);
   }
   CHECK(joints == std::vector<std::string>{"mixamorig:Hips", "mixamorig:Spine", "mixamorig:Spine2", "mixamorig:Neck", "mixamorig:LeftArm", "mixamorig:LeftForeArm", "mixamorig:RightArm", "mixamorig:RightForeArm", "mixamorig:LeftUpLeg", "mixamorig:LeftLeg", "mixamorig:RightUpLeg", "mixamorig:RightLeg"});

   // Each bone's parent is the nearest joint above it with a body.
   const std::map<std::string, std::string> expectedParents = {
      {"mixamorig:Spine", "mixamorig:Hips"},
      {"mixamorig:Spine2", "mixamorig:Spine"},
      {"mixamorig:Neck", "mixamorig:Spine2"},
      {"mixamorig:LeftArm", "mixamorig:Spine2"},
      {"mixamorig:LeftForeArm", "mixamorig:LeftArm"},
      {"mixamorig:RightArm", "mixamorig:Spine2"},
      {"mixamorig:LeftUpLeg", "mixamorig:Hips"},
      {"mixamorig:LeftLeg", "mixamorig:LeftUpLeg"},
      {"mixamorig:RightLeg", "mixamorig:RightUpLeg"},
   };
   for (const auto& [joint, parent] : expectedParents) {
      REQUIRE(FindBone(ragdoll, joint) != nullptr);
      CHECK(FindBone(ragdoll, joint)->parent == parent);
   }
   CHECK(ragdoll.bones[0].parent.empty());

   // The fitted ragdoll is a valid file.
   const pk::RagdollSource source{.ragdoll = ragdoll};
   CHECK(pk::ParseRagdollSource(pk::WriteRagdollSource(source)).ragdoll.bones.size() == ragdoll.bones.size());
   // And turns the relaxed spring and soft limits on.
   CHECK(ragdoll.relaxedHertz > 0.0f);
   CHECK(ragdoll.softLimitAngle > 0.0f);
   CHECK(ragdoll.limitFriction > ragdoll.jointFriction);
}


TEST_CASE("Fitted capsules take in most of the vertices their joints, and the joints riding with them, move", "[asset][ragdoll]") {
   const float yaw = GENERATE(0.0f, 180.0f * s_Degree);
   const TestCharacter character = MakeCharacter(yaw);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes);

   // The body each joint rides with, as the fit should choose it.
   const auto bodyOf = [](const std::string& joint) -> std::string {
      for (const auto& [rider, body] : std::map<std::string, std::string>{
              {"Spine1", "Spine"},
              {"Head", "Neck"},
              {"LeftShoulder", "Spine2"},
              {"RightShoulder", "Spine2"},
              {"LeftHand", "LeftForeArm"},
              {"RightHand", "RightForeArm"},
              {"LeftFoot", "LeftLeg"},
              {"RightFoot", "RightLeg"},
           }) {
         if (joint == "mixamorig:" + rider) {
            return "mixamorig:" + body;
         }
      }
      return joint;
   };
   for (const pk::RagdollBone& bone : ragdoll.bones) {
      std::vector<rtm::vector4f> points;
      for (std::size_t i = 0; i < character.mesh.vertices.size(); ++i) {
         if (bodyOf(character.vertexJoints[i]) == bone.joint) {
            points.push_back(rtm::vector_load3(character.mesh.vertices[i].position.data()));
         }
      }
      INFO(bone.joint);
      REQUIRE(!points.empty());
      CHECK(GetContainedShare(character.skeleton, bone, points) >= 0.85f);
      // Snug, not a bubble: no limb or neck capsule is fatter than a torso.
      CHECK(bone.shape.radius < 0.2f);
   }

   // The torso's capsules lie across the body, left to right.
   const rtm::vector4f left = rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f), rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw));
   for (const std::string joint : {"mixamorig:Hips", "mixamorig:Spine", "mixamorig:Spine2"}) {
      INFO(joint);
      CHECK(std::abs(rtm::vector_dot3(ToModelDirection(character.skeleton, joint, FindBone(ragdoll, joint)->shape.axis), left)) > 0.99f);
   }
}


TEST_CASE("Fitted knees and elbows are hinges that bend the natural way and relax a little bent", "[asset][ragdoll]") {
   const float yaw = GENERATE(0.0f, 90.0f * s_Degree, 180.0f * s_Degree);
   const TestCharacter character = MakeCharacter(yaw);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes);
   const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw);
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), turn);

   // Turning a limb by a positive angle about its axle moves its far end forwards for an elbow,
   // backwards for a knee.
   const auto bendsTowards = [&](const std::string& joint, const rtm::vector4f limb) {
      const pk::RagdollBone& bone = *FindBone(ragdoll, joint);
      const rtm::vector4f axle = ToModelDirection(character.skeleton, joint, bone.constraint.axis);
      const rtm::vector4f bent = rtm::quat_mul_vector3(rtm::quat_mul_vector3(limb, turn), rtm::quat_from_axis_angle(axle, 0.5f));
      return rtm::vector_dot3(bent, forward);
   };
   for (const std::string side : {"Left", "Right"}) {
      INFO(side);
      const pk::RagdollBone& elbow = *FindBone(ragdoll, "mixamorig:" + side + "ForeArm");
      const pk::RagdollBone& knee = *FindBone(ragdoll, "mixamorig:" + side + "Leg");
      REQUIRE(elbow.constraint.type == pk::RagdollJointType::Hinge);
      REQUIRE(knee.constraint.type == pk::RagdollJointType::Hinge);
      CHECK(bendsTowards("mixamorig:" + side + "ForeArm", rtm::vector_set(side == "Left" ? 1.0f : -1.0f, 0.0f, 0.0f)) > 0.4f);
      CHECK(bendsTowards("mixamorig:" + side + "Leg", rtm::vector_set(0.0f, -1.0f, 0.0f)) < -0.4f);

      // Straight in the bind pose, so the range runs from 0 to fully bent.
      CHECK(knee.constraint.lowerAngle == 0.0f);
      CHECK(knee.constraint.upperAngle > 2.0f);
      CHECK(elbow.constraint.upperAngle > 2.0f);

      // Relaxed a little bent, in the direction they bend.
      CHECK(std::abs(GetRotationAngle(knee.relaxedRotation) - 50.0f * s_Degree) < 0.01f);
      CHECK(std::abs(GetRotationAngle(elbow.relaxedRotation) - 30.0f * s_Degree) < 0.01f);
      const auto relaxedAxis = [](const pk::RagdollBone& bone) {
         return bone.relaxedRotation[0] * bone.constraint.axis[0] + bone.relaxedRotation[1] * bone.constraint.axis[1] + bone.relaxedRotation[2] * bone.constraint.axis[2];
      };
      CHECK(relaxedAxis(knee) > 0.0f);
      CHECK(relaxedAxis(elbow) > 0.0f);
   }

   // Everything else is a ball joint, relaxed in its bind pose.
   for (const pk::RagdollBone& bone : ragdoll.bones) {
      if (bone.parent.empty() || bone.joint.ends_with("ForeArm") || (bone.joint.ends_with("Leg") && !bone.joint.ends_with("UpLeg"))) {
         continue;
      }
      INFO(bone.joint);
      CHECK(bone.constraint.type == pk::RagdollJointType::Ball);
      CHECK(bone.relaxedRotation == std::array{0.0f, 0.0f, 0.0f, 1.0f});
   }
}


TEST_CASE("Fitted shoulder and hip cones are aimed between the limb's extremes", "[asset][ragdoll]") {
   const float yaw = GENERATE(0.0f, 180.0f * s_Degree);
   const TestCharacter character = MakeCharacter(yaw);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes);
   const rtm::quatf turn = rtm::quat_from_axis_angle(rtm::vector_set(0.0f, 1.0f, 0.0f), yaw);
   const rtm::vector4f forward = rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), turn);
   const rtm::vector4f left = rtm::quat_mul_vector3(rtm::vector_set(1.0f, 0.0f, 0.0f), turn);
   const rtm::vector4f up = rtm::vector_set(0.0f, 1.0f, 0.0f);

   for (const auto& [side, sign] : {std::pair{std::string("Left"), 1.0f}, std::pair{std::string("Right"), -1.0f}}) {
      INFO(side);
      const pk::RagdollBone& shoulder = *FindBone(ragdoll, "mixamorig:" + side + "Arm");
      REQUIRE(shoulder.constraint.coneAxis.has_value());
      const rtm::vector4f shoulderCenter = ToModelDirection(character.skeleton, shoulder.joint, *shoulder.constraint.coneAxis);
      CHECK(rtm::vector_dot3(shoulderCenter, forward) > 0.3f);
      CHECK(rtm::vector_dot3(shoulderCenter, left) * sign > 0.3f);
      // A cone that lets the arm hang straight down.
      CHECK(std::acos(rtm::vector_dot3(shoulderCenter, rtm::vector_neg(up))) < shoulder.constraint.coneAngle);

      const pk::RagdollBone& hip = *FindBone(ragdoll, "mixamorig:" + side + "UpLeg");
      REQUIRE(hip.constraint.coneAxis.has_value());
      const rtm::vector4f hipCenter = ToModelDirection(character.skeleton, hip.joint, *hip.constraint.coneAxis);
      CHECK(rtm::vector_dot3(hipCenter, forward) > 0.3f);
      CHECK(rtm::vector_dot3(hipCenter, up) < -0.3f);
   }
}


TEST_CASE("A fitted ragdoll weighs what a person of its height does, shared out as a person's mass is", "[asset][ragdoll]") {
   // With meshes, whose shins are fattened by the feet, and without, when every capsule is thin.
   const bool hasMeshes = GENERATE(true, false);
   CAPTURE(hasMeshes);
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, hasMeshes ? std::span<const pk::MeshAsset* const>(meshes) : std::span<const pk::MeshAsset* const>());

   const auto getMass = [&](const std::string& joint) {
      const pk::RagdollShape& shape = FindBone(ragdoll, "mixamorig:" + joint)->shape;
      return shape.density * s_Pi * shape.radius * shape.radius * (4.0f / 3.0f * shape.radius + 2.0f * shape.halfLength);
   };
   const float torso = getMass("Hips") + getMass("Spine") + getMass("Spine2");
   const float arms = getMass("LeftArm") + getMass("LeftForeArm") + getMass("RightArm") + getMass("RightForeArm");
   const float legs = getMass("LeftUpLeg") + getMass("LeftLeg") + getMass("RightUpLeg") + getMass("RightLeg");
   const float total = torso + arms + legs + getMass("Neck");
   // About 1.8 m tall.
   CAPTURE(total);
   CHECK(total > 55.0f);
   CHECK(total < 95.0f);
   CHECK(std::abs(torso / total - 0.497f) < 0.001f);
   CHECK(std::abs(arms / total - 0.1f) < 0.001f);
   CHECK(std::abs(legs / total - 0.322f) < 0.001f);

   // The heavier part of a limb is nearer the body, and both sides weigh the same.
   CHECK(getMass("LeftUpLeg") > getMass("LeftLeg"));
   CHECK(getMass("LeftArm") > getMass("LeftForeArm"));
   CHECK(std::abs(getMass("LeftLeg") - getMass("RightLeg")) < 0.01f);
}


TEST_CASE("A ragdoll fitted to a rig without the usual bodies keeps the density of water", "[asset][ragdoll]") {
   const pk::Skeleton skeleton({"Hips", "Spine"}, {pk::NoParent, 0}, {rtm::vqv_identity(), rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.3f, 0.0f), rtm::vector_set(1.0f))});
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(skeleton, {});
   REQUIRE(ragdoll.bones.size() == 2);
   for (const pk::RagdollBone& bone : ragdoll.bones) {
      CHECK(bone.shape.density == 1000.0f);
   }
}


TEST_CASE("Fitting a ragdoll with no meshes gives capsules along the bones, and needs hips", "[asset][ragdoll]") {
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, {});
   CHECK(ragdoll.bones.size() == 12);
   CHECK_NOTHROW(pk::CheckRagdollDefinition(ragdoll));

   const pk::Skeleton noHips({"Root", "Body"}, {pk::NoParent, 0}, {rtm::vqv_identity(), rtm::vqv_identity()});
   CHECK_THROWS_AS(pk::FitRagdoll(noHips, {}), std::runtime_error);
}


TEST_CASE("A ragdoll fitted to a Sandbox character chooses its limbs and takes in its mesh", "[asset][ragdoll]") {
   const std::filesystem::path path = "X:/PikzelProjects/Sandbox/Assets/Arissa.fbx";
   if (!std::filesystem::exists(path)) {
      SKIP("The Sandbox project is not on this machine.");
   }
   const pk::ImportedModel model = pk::SplitModel(pk::ImportFbx(path), {.High = 1, .Low = 1}, "Arissa", {});
   REQUIRE(!model.skeletons.empty());
   const pk::Skeleton& skeleton = model.skeletons[0].asset.skeleton;
   // Arissa wears a cloak skinned to her chest and hanging to the floor, and carries weapons; the
   // fit leaves out what hangs far from the bones, but is best given the body alone.
   std::vector<const pk::MeshAsset*> allMeshes;
   std::vector<const pk::MeshAsset*> meshes;
   for (const auto& mesh : model.meshes) {
      if (mesh.asset.skin && mesh.asset.skin->skeleton == model.skeletons[0].id) {
         allMeshes.push_back(&mesh.asset);
         if (mesh.asset.name.find("Body") != std::string::npos) {
            meshes.push_back(&mesh.asset);
         }
      }
   }
   REQUIRE(meshes.size() == 1);
   const pk::RagdollDefinition dressed = pk::FitRagdoll(skeleton, allMeshes);
   CHECK(dressed.bones.size() == 12);

   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(skeleton, meshes);
   CHECK(ragdoll.bones.size() == 12);
   for (const std::string joint : {"mixamorig:LeftForeArm", "mixamorig:RightForeArm", "mixamorig:LeftLeg", "mixamorig:RightLeg"}) {
      INFO(joint);
      REQUIRE(FindBone(ragdoll, joint) != nullptr);
      CHECK(FindBone(ragdoll, joint)->constraint.type == pk::RagdollJointType::Hinge);
   }
   // Each vertex, in model space, under the bone whose body moves it most: its heaviest joint's,
   // or the nearest above that has a body.
   std::map<uint16_t, std::vector<rtm::vector4f>> points;
   for (const pk::MeshAsset* mesh : meshes) {
      const pk::MeshSkin& skin = *mesh->skin;
      for (std::size_t i = 0; i < mesh->vertices.size(); ++i) {
         const pk::SkinVertex& vertex = skin.vertices[i];
         const auto heaviest = static_cast<std::size_t>(std::ranges::max_element(vertex.weights) - vertex.weights.begin());
         const uint16_t meshJoint = vertex.joints[heaviest];
         uint16_t joint = skin.joints[meshJoint];
         const rtm::vector4f inJoint = rtm::matrix_mul_point3(rtm::vector_load3(mesh->vertices[i].position.data()), skin.inverseBindMatrices[meshJoint]);
         const rtm::vector4f position = rtm::vqv_mul_point3(inJoint, skeleton.GetModelRestPose()[joint]);
         while (joint != pk::NoParent && FindBone(ragdoll, skeleton.GetJointNames()[joint]) == nullptr) {
            joint = skeleton.GetParents()[joint];
         }
         if (joint != pk::NoParent) {
            points[joint].push_back(position);
         }
      }
   }
   for (const pk::RagdollBone& bone : ragdoll.bones) {
      INFO(bone.joint);
      CAPTURE(bone.shape.radius, bone.shape.halfLength, points[*skeleton.FindJoint(bone.joint)].size());
      CHECK(bone.shape.radius > 0.02f);
      CHECK(bone.shape.radius < 0.25f);
      CHECK(GetContainedShare(skeleton, bone, points[*skeleton.FindJoint(bone.joint)]) >= 0.8f);
   }
}
