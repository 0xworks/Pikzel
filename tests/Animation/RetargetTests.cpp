#include "Pikzel/Animation/AnimationIK.h"
#include "Pikzel/Animation/Blend.h"
#include "Pikzel/Animation/BoneMask.h"
#include "Pikzel/Animation/Clip.h"
#include "Pikzel/Animation/Retarget.h"
#include "Pikzel/Animation/Skeleton.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <rtm/quatf.h>
#include <rtm/vector4f.h>
#include <rtm/vqvf.h>

#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

namespace pk = Pikzel;

using Catch::Matchers::WithinAbs;

namespace {

constexpr float s_Tolerance = 1e-4f;
constexpr float s_Pi = std::numbers::pi_v<float>;


rtm::vqvf
Translation(const float x, const float y, const float z) {
   return rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(x, y, z), rtm::vector_set(1.0f));
}


rtm::quatf
Rotation(const float x, const float y, const float z, const float angle) {
   return rtm::quat_from_axis_angle(rtm::vector_normalize3(rtm::vector_set(x, y, z)), angle);
}


// A small figure, root first: hips, spine, head, an arm and hand, a leg and foot. Its joints are
// spread over all three axes, so that which way it faces can be told.
const std::vector<std::string> s_Names = {"Hips", "Spine", "Head", "LeftArm", "LeftHand", "LeftLeg", "LeftFoot"};
const std::vector<uint16_t> s_Parents = {pk::NoParent, 0, 1, 1, 3, 0, 5};


std::vector<rtm::vqvf>
MakeRestPose(const float size = 1.0f) {
   return {
      Translation(0.0f, 1.0f * size, 0.0f),
      Translation(0.0f, 0.5f * size, 0.0f),
      Translation(0.0f, 0.3f * size, 0.0f),
      Translation(0.3f * size, 0.0f, 0.0f),
      Translation(0.4f * size, 0.0f, 0.0f),
      Translation(0.1f * size, -0.5f * size, 0.0f),
      Translation(0.0f, -0.4f * size, 0.1f * size),
   };
}


pk::Skeleton
MakeSkeleton(const std::vector<std::string>& names = s_Names, const float size = 1.0f) {
   return pk::Skeleton(names, s_Parents, MakeRestPose(size));
}


// The same figure, its joints in the same places, but with each joint's own axes turned
// differently, as another rig might have them: the same model space rest pose, from other local
// transforms.
pk::Skeleton
MakeReorientedSkeleton() {
   const pk::Skeleton original = MakeSkeleton();
   const std::span<const rtm::vqvf> originalModel = original.GetModelRestPose();
   std::vector<rtm::vqvf> model(originalModel.begin(), originalModel.end());
   for (std::size_t i = 0; i < model.size(); ++i) {
      model[i].rotation = Rotation(1.0f, static_cast<float>(i), 2.0f, 0.3f * static_cast<float>(i + 1));
   }
   std::vector<rtm::vqvf> local(model.size());
   for (std::size_t i = 0; i < model.size(); ++i) {
      local[i] = s_Parents[i] == pk::NoParent ? model[i] : rtm::vqv_mul(model[i], rtm::vqv_inverse(model[s_Parents[i]]));
   }
   return pk::Skeleton(s_Names, s_Parents, local);
}


// The figure turned a quarter turn about x in its model space, as a Z-up file's might be.
pk::Skeleton
MakeTurnedSkeleton(const rtm::quatf& turn) {
   std::vector<rtm::vqvf> rest = MakeRestPose();
   rest[0] = rtm::vqv_mul(rest[0], rtm::vqv_set(turn, rtm::vector_zero(), rtm::vector_set(1.0f)));
   return pk::Skeleton(s_Names, s_Parents, rest);
}


// A pose of the figure: the arm raised, the spine bent, the hips moved.
std::vector<rtm::vqvf>
MakePose(const pk::Skeleton& skeleton) {
   std::vector<rtm::vqvf> pose(skeleton.GetRestPose().begin(), skeleton.GetRestPose().end());
   pose[0].translation = rtm::vector_add(pose[0].translation, rtm::vector_set(0.2f, -0.1f, 0.3f));
   pose[0].rotation = rtm::quat_mul(pose[0].rotation, Rotation(0.0f, 1.0f, 0.0f, 0.4f));
   pose[1].rotation = rtm::quat_mul(pose[1].rotation, Rotation(1.0f, 0.0f, 0.0f, 0.3f));
   pose[3].rotation = rtm::quat_mul(pose[3].rotation, Rotation(0.0f, 0.0f, 1.0f, s_Pi / 2.0f));
   pose[5].rotation = rtm::quat_mul(pose[5].rotation, Rotation(1.0f, 0.0f, 0.0f, -0.6f));
   return pose;
}


std::vector<rtm::vqvf>
ToModel(const pk::Skeleton& skeleton, const std::vector<rtm::vqvf>& local) {
   std::vector<rtm::vqvf> model(local.size());
   pk::LocalToModel(skeleton, local, model);
   return model;
}


void
CheckPoint(const rtm::vector4f& actual, const rtm::vector4f& expected) {
   CHECK_THAT(rtm::vector_get_x(actual), WithinAbs(rtm::vector_get_x(expected), s_Tolerance));
   CHECK_THAT(rtm::vector_get_y(actual), WithinAbs(rtm::vector_get_y(expected), s_Tolerance));
   CHECK_THAT(rtm::vector_get_z(actual), WithinAbs(rtm::vector_get_z(expected), s_Tolerance));
}


void
CheckRotation(const rtm::quatf& actual, const rtm::quatf& expected) {
   // q and -q are the same rotation.
   const float dot = rtm::vector_dot(rtm::quat_to_vector(actual), rtm::quat_to_vector(expected));
   CHECK_THAT(std::abs(dot), WithinAbs(1.0f, s_Tolerance));
}


void
CheckTransform(const rtm::vqvf& actual, const rtm::vqvf& expected) {
   CheckRotation(actual.rotation, expected.rotation);
   CheckPoint(actual.translation, expected.translation);
}

}


TEST_CASE("NormalizeJointName makes different rigs' names for one part of the body alike", "[animation][retarget]") {
   // Mixamo, Unreal (and Quaternius' Universal Animation Library), Quaternius' older rigs, Rigify
   // and 3ds Max's Biped.
   CHECK(pk::NormalizeJointName("mixamorig:LeftUpLeg") == "leg left");
   CHECK(pk::NormalizeJointName("thigh_l") == "leg left");
   CHECK(pk::NormalizeJointName("upperleg.l") == "leg left");
   CHECK(pk::NormalizeJointName("calf_r") == "leg right");
   CHECK(pk::NormalizeJointName("mixamorig:LeftForeArm") == "arm left");
   CHECK(pk::NormalizeJointName("lowerarm_l") == "arm left");
   CHECK(pk::NormalizeJointName("DEF-forearm.L") == "arm left");
   CHECK(pk::NormalizeJointName("mixamorig:Hips") == "hips");
   CHECK(pk::NormalizeJointName("pelvis") == "hips");
   CHECK(pk::NormalizeJointName("Spine2") == "spine");
   CHECK(pk::NormalizeJointName("spine_03") == "spine");
   CHECK(pk::NormalizeJointName("chest") == "spine");
   CHECK(pk::NormalizeJointName("clavicle_r") == "shoulder right");
   CHECK(pk::NormalizeJointName("mixamorig:RightShoulder") == "shoulder right");
   CHECK(pk::NormalizeJointName("mixamorig:LeftToeBase") == "toe left");
   CHECK(pk::NormalizeJointName("ball_l") == "toe left");
   CHECK(pk::NormalizeJointName("toes.l") == "toe left");
   CHECK(pk::NormalizeJointName("mixamorig:LeftHandIndex1") == "index left");
   CHECK(pk::NormalizeJointName("index_01_l") == "index left");
   CHECK(pk::NormalizeJointName("Bip01 L Finger1") == "index left");
   CHECK(pk::NormalizeJointName("Bip01 L Finger0") == "thumb left");
   CHECK(pk::NormalizeJointName("Bip01 L Finger01") == "thumb left");
   CHECK(pk::NormalizeJointName("lefthand") == "hand left");
   CHECK(pk::NormalizeJointName("Armature|Head") == "head");

   // Tips, and joints named after a part that are not that part.
   CHECK(pk::NormalizeJointName("index_04_leaf_l") == "index left tip");
   CHECK(pk::NormalizeJointName("mixamorig:LeftToe_End") == "toe left tip");
   CHECK(pk::NormalizeJointName("upperarm_twist_01_l") == "upperarmtwist left");
   CHECK(pk::NormalizeJointName("kneeIK.l") == "kneeik left");
   CHECK(pk::NormalizeJointName("handslot.r") == "handslot right");
   CHECK(pk::NormalizeJointName("").empty());
}


TEST_CASE("NormalizeJointNames drops a shared prefix and marks chains' tips", "[animation][retarget]") {
   const pk::Skeleton knight({"Knight_Hips", "Knight_Spine", "Knight_Neck"}, {pk::NoParent, 0, 1}, {Translation(0, 1, 0), Translation(0, 1, 0), Translation(0, 1, 0)});
   CHECK(pk::NormalizeJointNames(knight) == std::vector<std::string>{"hips", "spine", "neck"});

   // A prefix must end at a separator to be a whole word.
   const pk::Skeleton hands({"HandA", "HandB", "HandC"}, {pk::NoParent, 0, 1}, {Translation(0, 1, 0), Translation(0, 1, 0), Translation(0, 1, 0)});
   CHECK(pk::NormalizeJointNames(hands) == std::vector<std::string>{"handa", "handb", "handc"});

   // The last finger joint, with no children, is the finger's tip; a lone toe with no children is
   // not, as there is no chain of toes for it to end.
   const pk::Skeleton hand(
      {"LeftHand", "LeftHandIndex1", "LeftHandIndex2", "LeftHandIndex3", "LeftToeBase"},
      {pk::NoParent, 0, 1, 2, 0},
      {Translation(0, 1, 0), Translation(0, 1, 0), Translation(0, 1, 0), Translation(0, 1, 0), Translation(1, 0, 0)}
   );
   CHECK(pk::NormalizeJointNames(hand) == std::vector<std::string>{"hand left", "index left", "index left", "index left tip", "toe left"});
}


TEST_CASE("A retarget pairs joints by name, exact names first, then normalised names as chains", "[animation][retarget]") {
   // A Mixamo-like source and an Unreal-like target: different names, a spine of three joints
   // against two, and a root and a twist joint the source does not have.
   const pk::Skeleton source(
      {"mixamorig:Hips", "mixamorig:Spine", "mixamorig:Spine1", "mixamorig:Spine2", "mixamorig:Neck", "mixamorig:LeftArm", "mixamorig:LeftForeArm", "mixamorig:LeftHand"},
      {pk::NoParent, 0, 1, 2, 3, 3, 5, 6},
      {Translation(0, 1, 0), Translation(0, 0.1f, 0), Translation(0, 0.1f, 0), Translation(0, 0.1f, 0), Translation(0, 0.1f, 0), Translation(0.1f, 0, 0), Translation(0.3f, 0, 0), Translation(0.3f, 0, 0.01f)}
   );
   const pk::Skeleton target(
      {"root", "pelvis", "spine_01", "spine_02", "neck_01", "upperarm_l", "lowerarm_l", "hand_l", "upperarm_twist_01_l"},
      {pk::NoParent, 0, 1, 2, 3, 3, 5, 6, 5},
      {Translation(0, 0, 0), Translation(0, 1, 0), Translation(0, 0.15f, 0), Translation(0, 0.15f, 0), Translation(0, 0.1f, 0), Translation(0.1f, 0, 0), Translation(0.3f, 0, 0), Translation(0.3f, 0, 0.01f), Translation(0.1f, 0, 0)}
   );
   const pk::Retarget retarget(source, target);
   const std::span<const uint16_t> joints = retarget.GetSourceJoints();
   CHECK(joints[0] == pk::NoSourceJoint);
   CHECK(joints[1] == 0);
   // The spines pair end to end: the middle of Mixamo's three is left out.
   CHECK(joints[2] == 1);
   CHECK(joints[3] == 3);
   CHECK(joints[4] == 4);
   CHECK(joints[5] == 5);
   CHECK(joints[6] == 6);
   CHECK(joints[7] == 7);
   CHECK(joints[8] == pk::NoSourceJoint);
   CHECK(retarget.GetMappedJointCount() == 7);

   // The root is not paired, so the hips are the top of the mapped hierarchy, and translated.
   CHECK_FALSE(retarget.IsTranslated(0));
   CHECK(retarget.IsTranslated(1));
   CHECK_FALSE(retarget.IsTranslated(2));

   // An exact name wins over a normalised one: "Spine" pairs with its namesake rather than with the
   // first of the source's spine chain.
   const pk::Skeleton named({"Hips", "spine_01", "Spine"}, {pk::NoParent, 0, 1}, {Translation(0, 1, 0), Translation(0, 0.1f, 0), Translation(0, 0.1f, 0)});
   const pk::Skeleton exact({"Hips", "Spine"}, {pk::NoParent, 0}, {Translation(0, 1, 0), Translation(0, 0.1f, 0)});
   CHECK(pk::Retarget(named, exact).GetSourceJoints()[1] == 2);

   const pk::Skeleton unrelated({"Bone"}, {pk::NoParent}, {Translation(0, 0, 0)});
   CHECK_FALSE(pk::Retarget(source, unrelated).IsUsable());
}


TEST_CASE("A skeleton retargeted onto itself is unchanged", "[animation][retarget]") {
   const pk::Skeleton skeleton = MakeSkeleton();
   const pk::Retarget retarget(skeleton, skeleton);
   CheckRotation(retarget.GetOrientation(), rtm::quat_identity());
   CHECK_THAT(retarget.GetScale(), WithinAbs(1.0f, s_Tolerance));

   const std::vector<rtm::vqvf> pose = MakePose(skeleton);
   std::vector<rtm::vqvf> result(pose.size());
   std::vector<rtm::vqvf> scratch;
   pk::RetargetPose(retarget, skeleton, skeleton, pose, result, scratch);
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CheckTransform(result[i], pose[i]);
   }
}


TEST_CASE("Retargeting is not affected by how each joint's own axes point", "[animation][retarget]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeReorientedSkeleton();
   const pk::Retarget retarget(source, target);
   CheckRotation(retarget.GetOrientation(), rtm::quat_identity());

   // The joints are in the same places, so the posed joints should be too, though no joint-local
   // rotation is the same.
   const std::vector<rtm::vqvf> pose = MakePose(source);
   std::vector<rtm::vqvf> result(pose.size());
   std::vector<rtm::vqvf> scratch;
   pk::RetargetPose(retarget, source, target, pose, result, scratch);
   const std::vector<rtm::vqvf> sourceModel = ToModel(source, pose);
   const std::vector<rtm::vqvf> targetModel = ToModel(target, result);
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CheckPoint(targetModel[i].translation, sourceModel[i].translation);
   }
}


TEST_CASE("Retargeting keeps the target's proportions, and scales the hips' movement by their height", "[animation][retarget]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeSkeleton(s_Names, 2.0f);
   const pk::Retarget retarget(source, target);
   CHECK_THAT(retarget.GetScale(), WithinAbs(2.0f, s_Tolerance));

   // Twice the size, so every joint is twice as far from the origin, the hips' movement included.
   const std::vector<rtm::vqvf> pose = MakePose(source);
   std::vector<rtm::vqvf> result(pose.size());
   std::vector<rtm::vqvf> scratch;
   pk::RetargetPose(retarget, source, target, pose, result, scratch);
   const std::vector<rtm::vqvf> sourceModel = ToModel(source, pose);
   const std::vector<rtm::vqvf> targetModel = ToModel(target, result);
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CheckPoint(targetModel[i].translation, rtm::vector_mul(sourceModel[i].translation, 2.0f));
      CheckRotation(targetModel[i].rotation, sourceModel[i].rotation);
   }

   const rtm::vqvf motion = pk::RetargetRootMotion(retarget, rtm::vqv_set(Rotation(0, 1, 0, 0.5f), rtm::vector_set(1.0f, 0.0f, 2.0f), rtm::vector_set(1.0f)));
   CheckPoint(motion.translation, rtm::vector_set(2.0f, 0.0f, 4.0f));
   CheckRotation(motion.rotation, Rotation(0, 1, 0, 0.5f));
}


TEST_CASE("A root joint at the feet is passed over in finding the hips' height", "[animation][retarget]") {
   const auto make = [](const float size) {
      return pk::Skeleton({"Root", "Hips", "Head", "Hand"}, {pk::NoParent, 0, 1, 1}, {Translation(0, 0, 0), Translation(0, size, 0), Translation(0, size, 0), Translation(size, 0, 0.1f)});
   };
   CHECK_THAT(pk::Retarget(make(1.0f), make(3.0f)).GetScale(), WithinAbs(3.0f, s_Tolerance));
}


TEST_CASE("Retargeting turns movement from the source's model space to the target's", "[animation][retarget]") {
   const rtm::quatf turn = Rotation(1.0f, 0.0f, 0.0f, s_Pi / 2.0f);
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeTurnedSkeleton(turn);
   const pk::Retarget retarget(source, target);
   CheckRotation(retarget.GetOrientation(), turn);
   CHECK_THAT(retarget.GetScale(), WithinAbs(1.0f, s_Tolerance));

   // Every posed joint is where the source's is, turned.
   const std::vector<rtm::vqvf> pose = MakePose(source);
   std::vector<rtm::vqvf> result(pose.size());
   std::vector<rtm::vqvf> scratch;
   pk::RetargetPose(retarget, source, target, pose, result, scratch);
   const std::vector<rtm::vqvf> sourceModel = ToModel(source, pose);
   const std::vector<rtm::vqvf> targetModel = ToModel(target, result);
   for (std::size_t i = 0; i < pose.size(); ++i) {
      CheckPoint(targetModel[i].translation, rtm::quat_mul_vector3(sourceModel[i].translation, turn));
   }

   const rtm::vqvf motion = pk::RetargetRootMotion(retarget, rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(1.0f)));
   CheckPoint(motion.translation, rtm::quat_mul_vector3(rtm::vector_set(0.0f, 0.0f, 1.0f), turn));
}


TEST_CASE("Unmapped target joints follow their parents at rest", "[animation][retarget]") {
   std::vector<std::string> names = s_Names;
   names[4] = "Sword";
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeSkeleton(names);
   const pk::Retarget retarget(source, target);
   REQUIRE(retarget.GetSourceJoints()[4] == pk::NoSourceJoint);

   const std::vector<rtm::vqvf> pose = MakePose(source);
   std::vector<rtm::vqvf> result(pose.size());
   std::vector<rtm::vqvf> scratch;
   pk::RetargetPose(retarget, source, target, pose, result, scratch);
   CheckTransform(result[4], target.GetRestPose()[4]);
}


TEST_CASE("RetargetClip retargets every frame, the root track and keeps events and curves", "[animation][retarget]") {
   const pk::Skeleton source = MakeSkeleton();
   std::vector<std::string> names = s_Names;
   names[4] = "Sword";
   const pk::Skeleton target = MakeSkeleton(names, 2.0f);
   const pk::Retarget retarget(source, target);

   // Two frames over a second: the arm turns, the hips move; the head is held still.
   std::vector<pk::ClipJoint> joints(source.GetJointCount());
   joints[0].translation = {.first = 0, .count = 2};
   joints[3].rotation = {.first = 0, .count = 2};
   const pk::Clip clip(
      1.0f,
      2,
      std::move(joints),
      {rtm::quat_identity(), Rotation(0, 0, 1, s_Pi / 2.0f)},
      {rtm::vector_set(0.0f, 1.0f, 0.0f), rtm::vector_set(0.5f, 0.8f, 0.0f)},
      {},
      {rtm::vqv_identity(), rtm::vqv_set(rtm::quat_identity(), rtm::vector_set(0.0f, 0.0f, 1.0f), rtm::vector_set(1.0f))},
      {{.name = "Step", .time = 0.5f}},
      false,
      {},
      {{.name = "LeftFootPlant", .values = {1.0f, 0.0f}}}
   );
   const pk::Clip retargeted = pk::RetargetClip(clip, retarget, source, target);

   REQUIRE(retargeted.GetJointCount() == target.GetJointCount());
   CHECK(retargeted.GetFrameCount() == 2);
   CHECK(retargeted.GetDuration() == 1.0f);
   REQUIRE(retargeted.GetEvents().size() == 1);
   CHECK(retargeted.GetEvents()[0].name == "Step");
   REQUIRE(retargeted.GetCurves().size() == 1);
   CHECK(retargeted.GetCurves()[0] == clip.GetCurves()[0]);
   // Unmapped: no tracks. The head does not move relative to its parent, but its parent does, so it
   // has a rotation, which does not change, and is stored once.
   CHECK(retargeted.GetJoints()[4] == pk::ClipJoint{});
   CHECK(retargeted.GetJoints()[2].rotation.count == 1);
   CHECK(retargeted.GetJoints()[0].translation.count == 2);
   CHECK(retargeted.GetJoints()[3].translation.count == 0);

   std::vector<rtm::vqvf> sourcePose(source.GetJointCount());
   std::vector<rtm::vqvf> expected(target.GetJointCount());
   std::vector<rtm::vqvf> actual(target.GetJointCount());
   std::vector<rtm::vqvf> scratch;
   for (const float time : {0.0f, 1.0f}) {
      pk::SampleClip(clip, source, time, sourcePose);
      pk::RetargetPose(retarget, source, target, sourcePose, expected, scratch);
      pk::SampleClip(retargeted, target, time, actual);
      for (std::size_t i = 0; i < expected.size(); ++i) {
         CheckTransform(actual[i], expected[i]);
      }
   }
   REQUIRE(retargeted.HasRootMotion());
   CheckPoint(retargeted.GetRootMotion()[1].translation, rtm::vector_set(0.0f, 0.0f, 2.0f));
}


TEST_CASE("RetargetClip keeps an additive clip additive", "[animation][retarget]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeReorientedSkeleton();
   const pk::Retarget retarget(source, target);

   // A lean of the spine, as a difference from the rest pose.
   std::vector<pk::ClipJoint> joints(source.GetJointCount());
   joints[1].rotation = {.first = 0, .count = 1};
   const pk::Clip lean(0.0f, 1, std::move(joints), {Rotation(1, 0, 0, 0.4f)}, {}, {}, {}, {}, true);
   const pk::Clip retargeted = pk::RetargetClip(lean, retarget, source, target);
   REQUIRE(retargeted.IsAdditive());

   // Added to each skeleton's rest pose, the lean puts the joints in the same places.
   std::vector<rtm::vqvf> sourcePose(source.GetJointCount());
   pk::SampleClip(lean, source, 0.0f, sourcePose);
   pk::ApplyAdditive(source.GetRestPose(), sourcePose, 1.0f, {}, sourcePose);
   std::vector<rtm::vqvf> targetPose(target.GetJointCount());
   pk::SampleClip(retargeted, target, 0.0f, targetPose);
   pk::ApplyAdditive(target.GetRestPose(), targetPose, 1.0f, {}, targetPose);
   const std::vector<rtm::vqvf> sourceModel = ToModel(source, sourcePose);
   const std::vector<rtm::vqvf> targetModel = ToModel(target, targetPose);
   for (std::size_t i = 0; i < sourceModel.size(); ++i) {
      CheckPoint(targetModel[i].translation, sourceModel[i].translation);
   }
}


TEST_CASE("RetargetClip refuses a clip of another skeleton", "[animation][retarget]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Retarget retarget(source, source);
   const pk::Clip clip(0.0f, 1, std::vector<pk::ClipJoint>(2), {}, {}, {});
   CHECK_THROWS_AS(pk::RetargetClip(clip, retarget, source, source), std::invalid_argument);
}


namespace {

// A Mixamo-like reference skeleton and an Unreal-like character, whose arm has a twist joint the
// reference lacks.
pk::Skeleton
MakeMixamoArm() {
   return pk::Skeleton(
      {"mixamorig:Hips", "mixamorig:Spine", "mixamorig:LeftArm", "mixamorig:LeftForeArm", "mixamorig:LeftHand"},
      {pk::NoParent, 0, 1, 2, 3},
      {Translation(0, 1, 0), Translation(0, 0.3f, 0), Translation(0.2f, 0, 0), Translation(0.3f, 0, 0), Translation(0.3f, 0, 0.01f)}
   );
}


pk::Skeleton
MakeUnrealArm() {
   return pk::Skeleton(
      {"root", "pelvis", "spine_01", "upperarm_l", "upperarm_twist_01_l", "lowerarm_l", "hand_l"},
      {pk::NoParent, 0, 1, 2, 3, 3, 5},
      {Translation(0, 0, 0), Translation(0, 1, 0), Translation(0, 0.3f, 0), Translation(0.2f, 0, 0), Translation(0.1f, 0, 0), Translation(0.3f, 0, 0), Translation(0.3f, 0, 0.01f)}
   );
}

}


TEST_CASE("FindRetargetedJoint finds a joint by its own name, or through the joint map from a reference", "[animation][retarget]") {
   const pk::Skeleton reference = MakeMixamoArm();
   const pk::Skeleton target = MakeUnrealArm();
   const pk::Retarget retarget(reference, target);
   const pk::ReferenceSkeleton through{.skeleton = &reference, .retarget = &retarget};

   CHECK(pk::FindRetargetedJoint("hand_l", target, through) == 6);
   // Both arm joints normalise to "arm left"; the joint map tells the forearm from the upper arm.
   CHECK(pk::FindRetargetedJoint("mixamorig:LeftForeArm", target, through) == 5);
   CHECK(pk::FindRetargetedJoint("mixamorig:LeftArm", target, through) == 3);
   CHECK(pk::FindRetargetedJoint("mixamorig:LeftHand", target, through) == 6);
   CHECK_FALSE(pk::FindRetargetedJoint("mixamorig:Head", target, through));
   CHECK_FALSE(pk::FindRetargetedJoint("mixamorig:LeftForeArm", target, {}));
}


TEST_CASE("IK nodes find their joints on another rig through the graph's skeleton", "[animation][retarget][ik]") {
   const pk::Skeleton reference = MakeMixamoArm();
   const pk::Skeleton target = MakeUnrealArm();
   const pk::Retarget retarget(reference, target);
   const pk::AnimationIK twoBone{.solver = pk::IKSolverKind::TwoBone, .joints = {"mixamorig:LeftHand", "mixamorig:LeftForeArm"}};
   const pk::AnimationIK fabrik{.solver = pk::IKSolverKind::Fabrik, .joints = {"mixamorig:LeftArm", "mixamorig:LeftHand"}};
   const std::vector<pk::AnimationIK> iks = {twoBone, fabrik};

   const std::vector<pk::ResolvedIKChain> chains = pk::ResolveIKChains(iks, target, {.skeleton = &reference, .retarget = &retarget});
   REQUIRE(chains.size() == 2);
   CHECK(chains[0].problem.empty());
   CHECK(chains[0].joints == std::vector<uint16_t>{3, 5, 6});
   CHECK(chains[1].problem.empty());
   CHECK(chains[1].joints == std::vector<uint16_t>{3, 5, 6});

   // Without the graph's skeleton, the names are not found.
   const std::vector<pk::ResolvedIKChain> unresolved = pk::ResolveIKChains(iks, target);
   CHECK(unresolved[0].joints.empty());
   CHECK_FALSE(unresolved[0].problem.empty());
}


TEST_CASE("Bone masks find their joints on another rig through the mask's skeleton", "[animation][retarget][mask]") {
   const pk::Skeleton reference = MakeMixamoArm();
   const pk::Skeleton target = MakeUnrealArm();
   const pk::Retarget retarget(reference, target);
   const pk::BoneMask mask{.weights = {{"mixamorig:LeftArm", 1.0f}, {"mixamorig:LeftForeArm", 0.5f}, {"mixamorig:Head", 1.0f}}};

   std::vector<float> weights(target.GetJointCount());
   const std::vector<std::string> missing = pk::ResolveBoneMask(mask, target, weights, {.skeleton = &reference, .retarget = &retarget});
   CHECK(missing == std::vector<std::string>{"mixamorig:Head"});
   // The twist joint has no counterpart, and takes the upper arm's weight; the root has no
   // parent, and keeps 0, as do the mapped joints the mask does not name.
   CHECK(weights == std::vector<float>{0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 0.5f, 0.0f});
}


namespace {

// Where something attached to a joint at an offset is, in the skeleton's model space, at rest.
rtm::vqvf
AttachedAtRest(const pk::Skeleton& skeleton, const uint16_t joint, const rtm::vqvf& offset) {
   return rtm::vqv_mul(offset, skeleton.GetModelRestPose()[joint]);
}

const rtm::vqvf s_Sword = rtm::vqv_set(Rotation(1.0f, 2.0f, 0.5f, 0.7f), rtm::vector_set(0.1f, 0.02f, -0.03f), rtm::vector_set(1.5f));

}


TEST_CASE("An attachment keeps its place on the character, however the joint's own axes point", "[animation][retarget][socket]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeReorientedSkeleton();
   const pk::Retarget retarget(source, target);

   const std::optional<pk::RetargetedAttachment> attachment = pk::RetargetAttachment(retarget, source, target, 4, s_Sword);
   REQUIRE(attachment);
   CHECK(attachment->joint == 4);
   // The offset differs, as the hand's axes do, but the sword is where it was.
   CheckTransform(AttachedAtRest(target, attachment->joint, attachment->offset), AttachedAtRest(source, 4, s_Sword));
   CheckPoint(attachment->offset.scale, s_Sword.scale);
}


TEST_CASE("An attachment's distance from its joint scales with the character, but not its size", "[animation][retarget][socket]") {
   const pk::Skeleton source = MakeSkeleton();
   const pk::Skeleton target = MakeSkeleton(s_Names, 2.0f);
   const pk::Retarget retarget(source, target);

   const std::optional<pk::RetargetedAttachment> attachment = pk::RetargetAttachment(retarget, source, target, 4, s_Sword);
   REQUIRE(attachment);
   CHECK(attachment->joint == 4);
   CheckTransform(attachment->offset, rtm::vqv_set(s_Sword.rotation, rtm::vector_mul(s_Sword.translation, 2.0f), s_Sword.scale));
   CheckPoint(attachment->offset.scale, s_Sword.scale);
}


TEST_CASE("An attachment swings with its bone between rest poses that differ", "[animation][retarget][socket]") {
   // The source's arm points out sideways, as in a T-pose; the target's hangs down.
   const pk::Skeleton source = MakeSkeleton();
   std::vector<rtm::vqvf> rest = MakeRestPose();
   const rtm::quatf down = Rotation(0.0f, 0.0f, 1.0f, -s_Pi / 2.0f);
   rest[3].rotation = down;
   const pk::Skeleton target(s_Names, s_Parents, rest);
   const pk::Retarget retarget(source, target);
   CheckRotation(retarget.GetOrientation(), rtm::quat_identity());

   // Held beyond the hand, along the arm.
   const rtm::vqvf offset = rtm::vqv_set(Rotation(0.0f, 1.0f, 0.0f, 0.4f), rtm::vector_set(0.2f, 0.0f, 0.0f), rtm::vector_set(1.0f));
   const std::optional<pk::RetargetedAttachment> attachment = pk::RetargetAttachment(retarget, source, target, 4, offset);
   REQUIRE(attachment);
   const rtm::vqvf sourceSword = AttachedAtRest(source, 4, offset);
   const rtm::vqvf targetSword = AttachedAtRest(target, attachment->joint, attachment->offset);
   CheckPoint(targetSword.translation, rtm::vector_add(target.GetModelRestPose()[4].translation, rtm::vector_set(0.0f, -0.2f, 0.0f)));
   CheckRotation(targetSword.rotation, rtm::quat_mul(sourceSword.rotation, down));
}


TEST_CASE("An attachment to an unmapped joint moves to the joint its nearest mapped ancestor maps to", "[animation][retarget][socket]") {
   const pk::Skeleton source = MakeUnrealArm();
   const pk::Skeleton target = MakeMixamoArm();
   const pk::Retarget retarget(source, target);
   REQUIRE(retarget.GetSourceJoints()[2] == 3);

   const std::optional<pk::RetargetedAttachment> attachment = pk::RetargetAttachment(retarget, source, target, 4, s_Sword);
   REQUIRE(attachment);
   CHECK(attachment->joint == 2);
   CheckTransform(AttachedAtRest(target, attachment->joint, attachment->offset), AttachedAtRest(source, 4, s_Sword));

   // A root joint the target has no counterpart for, and no ancestor to fall back on.
   CHECK_FALSE(pk::RetargetAttachment(retarget, source, target, 0, s_Sword));
}
