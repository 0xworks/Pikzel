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


// A bone such as a designer adds for a hand: nothing in it is a default.
pk::RagdollBone
MakeHand(const std::string& joint, const std::string& parent) {
   pk::RagdollBone bone{.joint = joint, .parent = parent, .relaxedRotation = {0.0f, 0.0f, 0.6f, 0.8f}, .muscleStrength = 1.5f, .isSelfColliding = true};
   bone.shape = {.type = pk::RagdollShapeType::Box, .center = {0.05f, 0.0f, 0.0f}, .halfExtents = {0.08f, 0.02f, 0.05f}, .density = 500.0f};
   bone.constraint.coneAngle = 0.7f;
   return bone;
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


TEST_CASE("Fitting a ragdoll again keeps its self-collision flags, muscle strengths and the bones the fit does not make", "[asset][ragdoll]") {
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition first = pk::FitRagdoll(character.skeleton, meshes);
   CHECK(pk::FitRagdoll(character.skeleton, meshes, first.bones) == first);

   pk::RagdollDefinition edited = first;
   for (pk::RagdollBone& bone : edited.bones) {
      bone.isSelfColliding = bone.joint == "mixamorig:LeftForeArm";
      bone.muscleStrength = 0.5f;
   }
   const pk::RagdollBone hand = MakeHand("mixamorig:LeftHand", "mixamorig:LeftForeArm");
   edited.bones.push_back(hand);
   const pk::RagdollDefinition again = pk::FitRagdoll(character.skeleton, meshes, edited.bones);
   CHECK_NOTHROW(pk::CheckRagdollDefinition(again));
   REQUIRE(again.bones.size() == 13);

   // The hand is kept with everything the designer set.
   REQUIRE(FindBone(again, hand.joint) != nullptr);
   CHECK(*FindBone(again, hand.joint) == hand);
   // Of the bones the fit makes, only the flag and the muscle strength are kept, and only the forearm
   // that carried the hand is fitted differently.
   for (const pk::RagdollBone& bone : first.bones) {
      INFO(bone.joint);
      pk::RagdollBone expected = bone;
      expected.isSelfColliding = bone.joint == "mixamorig:LeftForeArm";
      expected.muscleStrength = 0.5f;
      if (bone.joint == "mixamorig:LeftForeArm") {
         expected.shape = FindBone(again, bone.joint)->shape;
         CHECK(expected.shape != bone.shape);
      }
      CHECK(*FindBone(again, bone.joint) == expected);
   }

   // Pressing Fit twice is the same as pressing it once.
   CHECK(pk::FitRagdoll(character.skeleton, meshes, again.bones) == again);
}


TEST_CASE("A fitted bone leaves a kept bone its part of the body, and its mass", "[asset][ragdoll]") {
   const bool hasMeshes = GENERATE(true, false);
   CAPTURE(hasMeshes);
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::MeshAsset* mesh = &character.mesh;
   const std::span<const pk::MeshAsset* const> meshes(&mesh, hasMeshes ? 1 : 0);
   const pk::RagdollDefinition first = pk::FitRagdoll(character.skeleton, meshes);
   const auto getMass = [](const pk::RagdollDefinition& ragdoll, const std::string& joint) {
      const pk::RagdollShape& shape = FindBone(ragdoll, joint)->shape;
      return shape.density * pk::GetVolume(shape);
   };
   const auto getTotal = [&](const pk::RagdollDefinition& ragdoll) {
      float total = 0.0f;
      for (const pk::RagdollBone& bone : ragdoll.bones) {
         total += getMass(ragdoll, bone.joint);
      }
      return total;
   };

   std::vector<pk::RagdollBone> existing = first.bones;
   existing.push_back(MakeHand("mixamorig:LeftHand", "mixamorig:LeftForeArm"));
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes, existing);
   REQUIRE(FindBone(ragdoll, "mixamorig:LeftHand") != nullptr);

   // The forearm is 0.25 m long. Its capsule's segment ends at the wrist, with only the round cap
   // beyond, as at every other joint.
   const pk::RagdollShape& forearm = FindBone(ragdoll, "mixamorig:LeftForeArm")->shape;
   const rtm::vector4f axis = ToModelDirection(character.skeleton, "mixamorig:LeftForeArm", forearm.axis);
   const float end = forearm.center[0] + std::abs(rtm::vector_get_x(axis)) * forearm.halfLength;
   CHECK(end < 0.26f);
   CHECK(end > 0.15f);

   // The forearm and hand together weigh what the forearm did carrying it, so the whole body
   // weighs the same.
   CHECK(std::abs(getMass(ragdoll, "mixamorig:LeftForeArm") + getMass(ragdoll, "mixamorig:LeftHand") - getMass(first, "mixamorig:LeftForeArm")) < 1e-3f);
   CHECK(std::abs(getTotal(ragdoll) - getTotal(first)) < 1e-2f);

   // A body of its own for the head shortens the neck, but not the character, whose height sets
   // the mass of everything else.
   existing = first.bones;
   pk::RagdollBone head = MakeHand("mixamorig:Head", "mixamorig:Neck");
   head.shape.density = 3000.0f;
   existing.push_back(head);
   const pk::RagdollDefinition headed = pk::FitRagdoll(character.skeleton, meshes, existing);
   REQUIRE(FindBone(headed, "mixamorig:Head") != nullptr);
   CHECK(std::abs(getMass(headed, "mixamorig:LeftUpLeg") - getMass(first, "mixamorig:LeftUpLeg")) < 1e-3f);
   CHECK(std::abs(getTotal(headed) - getTotal(first)) < 1e-2f);

   // A kept bone heavier than the whole part leaves the fitted bone some mass all the same.
   existing.back().shape.density = 100000.0f;
   const pk::RagdollDefinition heavy = pk::FitRagdoll(character.skeleton, meshes, existing);
   CHECK(getMass(heavy, "mixamorig:Neck") > 0.2f * getMass(first, "mixamorig:Neck"));
}


TEST_CASE("A fitted shin stops at the ankle if the ragdoll has a foot bone, on that side only", "[asset][ragdoll]") {
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   const pk::RagdollDefinition first = pk::FitRagdoll(character.skeleton, meshes);
   const auto getMass = [](const pk::RagdollBone& bone) {
      return bone.shape.density * pk::GetVolume(bone.shape);
   };
   // How far below the knee the shin's segment ends. The ankle is 0.44 m below it.
   const auto getEnd = [&](const pk::RagdollDefinition& ragdoll, const std::string& joint) {
      const pk::RagdollShape& shape = FindBone(ragdoll, joint)->shape;
      const rtm::vector4f axis = ToModelDirection(character.skeleton, joint, shape.axis);
      return -shape.center[1] + std::abs(static_cast<float>(rtm::vector_get_y(axis))) * shape.halfLength;
   };

   std::vector<pk::RagdollBone> existing = first.bones;
   existing.push_back(MakeHand("mixamorig:LeftFoot", "mixamorig:LeftLeg"));
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes, existing);
   REQUIRE(FindBone(ragdoll, "mixamorig:LeftFoot") != nullptr);
   const pk::RagdollBone& foot = *FindBone(ragdoll, "mixamorig:LeftFoot");
   const pk::RagdollBone& shin = *FindBone(ragdoll, "mixamorig:LeftLeg");
   const pk::RagdollBone& firstShin = *FindBone(first, "mixamorig:LeftLeg");
   CHECK(foot == existing.back());
   CHECK(getEnd(ragdoll, "mixamorig:LeftLeg") < 0.441f);
   CHECK(getEnd(ragdoll, "mixamorig:LeftLeg") > 0.3f);
   CHECK(shin.shape != firstShin.shape);
   CHECK(shin.constraint == firstShin.constraint);
   CHECK(std::abs(getMass(shin) + getMass(foot) - getMass(firstShin)) < 1e-3f);
   CHECK(*FindBone(ragdoll, "mixamorig:RightLeg") == *FindBone(first, "mixamorig:RightLeg"));
   CHECK(pk::FitRagdoll(character.skeleton, meshes, ragdoll.bones) == ragdoll);

   // With the toes kept as well, the foot still stops the shin, and both weigh on its share.
   existing.push_back(MakeHand("mixamorig:LeftToeBase", "mixamorig:LeftFoot"));
   const pk::RagdollDefinition toed = pk::FitRagdoll(character.skeleton, meshes, existing);
   REQUIRE(FindBone(toed, "mixamorig:LeftToeBase") != nullptr);
   const pk::RagdollBone& toedShin = *FindBone(toed, "mixamorig:LeftLeg");
   CHECK(toedShin.shape.halfLength == shin.shape.halfLength);
   CHECK(std::abs(getMass(toedShin) + 2.0f * getMass(foot) - getMass(firstShin)) < 1e-3f);

   // Taking the foot bone out again gives the shin its foot back.
   CHECK(pk::FitRagdoll(character.skeleton, meshes, first.bones) == first);
}


TEST_CASE("A fitted bone stops at a kept bone partway along the limb", "[asset][ragdoll]") {
   // A twist joint in the middle of the left forearm (0.125 m along it): beside the hand, as most rigs
   // have it, or between the elbow and the hand.
   const bool isInChain = GENERATE(false, true);
   CAPTURE(isInChain);
   std::vector<TestJoint> joints = MakeJoints();
   const auto foreArm = static_cast<uint16_t>(std::ranges::find(joints, "mixamorig:LeftForeArm", &TestJoint::name) - joints.begin());
   const auto twist = static_cast<uint16_t>(foreArm + 1);
   for (TestJoint& joint : joints) {
      if (joint.parent != pk::NoParent && joint.parent > foreArm) {
         ++joint.parent;
      }
   }
   joints.insert(joints.begin() + twist, {"mixamorig:LeftTwist", foreArm, {0.575f, 1.48f, 0.0f}});
   if (isInChain) {
      joints[static_cast<std::size_t>(twist) + 1].parent = twist;
   }
   std::vector<std::string> names;
   std::vector<uint16_t> parents;
   std::vector<rtm::vqvf> restPose;
   for (const TestJoint& joint : joints) {
      const rtm::vector4f origin = joint.parent == pk::NoParent ? rtm::vector_zero() : GetPosition(joints[joint.parent]);
      names.push_back(joint.name);
      parents.push_back(joint.parent);
      restPose.push_back(rtm::vqv_set(rtm::quat_identity(), rtm::vector_sub(GetPosition(joint), origin), rtm::vector_set(1.0f)));
   }
   const pk::Skeleton skeleton(names, parents, restPose);

   const std::vector<pk::RagdollBone> existing = {
      MakeHand("mixamorig:LeftTwist", "mixamorig:LeftForeArm"),
      MakeHand("mixamorig:LeftHand", "mixamorig:LeftForeArm"),
   };
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(skeleton, {}, existing);
   REQUIRE(FindBone(ragdoll, "mixamorig:LeftTwist") != nullptr);
   CHECK(FindBone(ragdoll, "mixamorig:LeftTwist")->parent == "mixamorig:LeftForeArm");
   CHECK(FindBone(ragdoll, "mixamorig:LeftHand")->parent == (isInChain ? "mixamorig:LeftTwist" : "mixamorig:LeftForeArm"));
   const pk::RagdollShape& shape = FindBone(ragdoll, "mixamorig:LeftForeArm")->shape;
   CHECK(shape.center[0] + shape.halfLength + shape.radius < 0.126f);
   CHECK(pk::FitRagdoll(skeleton, {}, ragdoll.bones) == ragdoll);
}


TEST_CASE("Bones kept by a fit hang from the nearest bone above, and those with nowhere to hang are left out", "[asset][ragdoll]") {
   const TestCharacter character = MakeCharacter(0.0f);
   const pk::MeshAsset* meshes[] = {&character.mesh};
   // The finger's parent has gone since it was made, and the hand's was never the nearest. The
   // shoulder is between two bones the fit makes. The last two have no place in this skeleton. They
   // are out of order, too.
   const std::vector<pk::RagdollBone> existing = {
      MakeHand("mixamorig:LeftHandMiddle1", "mixamorig:LeftPalm"),
      MakeHand("mixamorig:LeftHand", "mixamorig:LeftArm"),
      MakeHand("mixamorig:LeftShoulder", "mixamorig:Spine2"),
      MakeHand("mixamorig:Tail", "mixamorig:Hips"),
      MakeHand("", ""),
   };
   const pk::RagdollDefinition ragdoll = pk::FitRagdoll(character.skeleton, meshes, existing);
   CHECK_NOTHROW(pk::CheckRagdollDefinition(ragdoll));
   CHECK(ragdoll.bones.size() == 15);
   const std::map<std::string, std::string> expectedParents = {
      {"mixamorig:LeftHandMiddle1", "mixamorig:LeftHand"},
      {"mixamorig:LeftHand", "mixamorig:LeftForeArm"},
      {"mixamorig:LeftShoulder", "mixamorig:Spine2"},
      {"mixamorig:LeftArm", "mixamorig:LeftShoulder"},
      {"mixamorig:RightArm", "mixamorig:Spine2"},
   };
   for (const auto& [joint, parent] : expectedParents) {
      INFO(joint);
      REQUIRE(FindBone(ragdoll, joint) != nullptr);
      CHECK(FindBone(ragdoll, joint)->parent == parent);
   }
   CHECK(FindBone(ragdoll, "mixamorig:Tail") == nullptr);

   // A body on a joint above the hips, the fitted root.
   const pk::Skeleton rooted({"Root", "Hips", "Spine"}, {pk::NoParent, 0, 1}, {rtm::vqv_identity(), rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(1.0f)), rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.3f, 0.0f), rtm::vector_set(1.0f))});
   const std::vector<pk::RagdollBone> above = {MakeHand("Root", "")};
   CHECK(pk::FitRagdoll(rooted, {}, above) == pk::FitRagdoll(rooted, {}));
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
